/*
 * main_linux.c - Quiddre Officer Linux 外壳（X11 + cairo）
 *
 *   和 Windows 版共用同一套模型层（qdoc.c）与排版层（layout.c），
 *   界面自己画：工具条按钮、页面、光标、选区、模态输入框都不依赖 GTK/Qt。
 *   中文输入走 XIM，Xutf8LookupString 取 UTF-8 再转宽字符。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/select.h>

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/Xatom.h>
#include <X11/keysym.h>
#include <cairo/cairo.h>
#include <cairo/cairo-xlib.h>
#include <pango/pangocairo.h>

#include "qdoc.h"
#include "layout.h"
#include "render.h"

#define APP_NAME "Quiddre Officer"
#define APP_VER  "0.9.0"

enum {
    B_NEW = 1, B_OPEN, B_SAVE, B_TXT, B_IMG,
    B_BOLD, B_UNDER, B_SZDN, B_SZUP,
    B_LEFT, B_CENTER, B_RIGHT, B_LINE, B_INDENT,
    B_TBL, B_HDR, B_FTR, B_UNDO, B_REDO,
    B_ZOUT, B_ZIN, B_Z100,
    B_PAGE, B_LIST, B_NUM, B_SPACE,       /* 页面设置、项目符号、编号、段距 */
    B_FIND, B_REPL,                       /* 查找、替换 */
    B_COPY, B_CUT, B_PASTE,               /* 剪贴板 */
    B_PDF, B_PRINT,                       /* 导出 PDF、打印 */
    B_MERGE, B_MERGV, B_BORDER, B_THEAD  /* 合并右、合并下、边框、表头 */
};

static struct Btn { int id, x, y, w, h; } g_btn[40];
static int g_nbtn;

#define TOOL_H   120
#define STATUS_H 26

static Display *g_dpy;
static Window   g_win;
static int      g_w = 1120, g_h = 840;
static cairo_surface_t *g_surf;
static cairo_t *g_cr;

static QDoc    g_doc;
static QLayout g_L;
static int     g_layOk;
static double  g_scale = 1.0;
static int     g_scroll;

static QDoc *g_undo[64]; static int g_nundo;
static QDoc *g_redo[64]; static int g_nredo;

static int  g_caretOn = 1;
static int  g_drag;
static char g_path[512];
static char g_msg[220];
static long g_msgTick;

static XIM g_im;
static XIC g_ic;

/* 模态输入框 */
static int  g_promptId;
static const char *g_promptTitle;
static const char *g_promptHint;
static char g_promptBuf[512];
static int  g_promptLen;

/* ---------------- 编码小工具 ---------------- */

static int W2U(const wchar_t *s, char *out, int cap)
{
    int o = 0;
    for (int i = 0; s[i] && o < cap - 5; i++)
    {
        unsigned v = (unsigned)s[i];
        if (v < 0x80) out[o++] = (char)v;
        else if (v < 0x800) { out[o++] = (char)(0xC0 | (v >> 6)); out[o++] = (char)(0x80 | (v & 0x3F)); }
        else if (v < 0x10000)
        {
            out[o++] = (char)(0xE0 | (v >> 12));
            out[o++] = (char)(0x80 | ((v >> 6) & 0x3F));
            out[o++] = (char)(0x80 | (v & 0x3F));
        }
        else
        {
            out[o++] = (char)(0xF0 | (v >> 18));
            out[o++] = (char)(0x80 | ((v >> 12) & 0x3F));
            out[o++] = (char)(0x80 | ((v >> 6) & 0x3F));
            out[o++] = (char)(0x80 | (v & 0x3F));
        }
    }
    out[o] = 0;
    return o;
}

static int U2W(const char *s, wchar_t *out, int cap)
{
    int n = MultiByteToWideChar(0, 0, s, -1, NULL, 0);
    if (n <= 0) { if (cap > 0) out[0] = 0; return 0; }
    if (n > cap) n = cap;
    MultiByteToWideChar(0, 0, s, -1, out, n);
    out[cap - 1] = 0;
    return (int)wcslen(out);
}

/* 通用文字绘制（界面文字用无衬线） */
static PangoLayout *g_uiLay;

/* 界面文字一律先过一遍：路径被 snprintf 截断时可能留下半个汉字 */
static const char *San(const char *in, char *out, int cap)
{
    int o = 0;
    const unsigned char *s = (const unsigned char *)in;
    while (*s && o < cap - 4)
    {
        int n = 0;
        if (*s < 0x80) n = 1;
        else if ((*s & 0xE0) == 0xC0) n = 2;
        else if ((*s & 0xF0) == 0xE0) n = 3;
        else if ((*s & 0xF8) == 0xF0) n = 4;
        else { s++; continue; }
        int ok = 1;
        for (int i = 1; i < n; i++)
            if ((s[i] & 0xC0) != 0x80) { ok = 0; break; }
        if (!ok) { s++; continue; }
        for (int i = 0; i < n; i++) out[o++] = (char)s[i];
        s += n;
    }
    out[o] = 0;
    return out;
}

static void UiText(cairo_t *cr, double x, double y, int px, int bold, const char *s)
{
    if (!g_uiLay) g_uiLay = pango_cairo_create_layout(cr);
    PangoFontDescription *d = pango_font_description_new();
    pango_font_description_set_family(d, "Noto Sans CJK SC");
    pango_font_description_set_size(d, px * PANGO_SCALE);
    pango_font_description_set_weight(d, bold ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL);
    pango_layout_set_font_description(g_uiLay, d);
    char clean[1024];
    pango_layout_set_text(g_uiLay, San(s, clean, sizeof(clean)), -1);
    cairo_move_to(cr, x, y);
    pango_cairo_show_layout(cr, g_uiLay);
    pango_font_description_free(d);
}

static int UiTextW(cairo_t *cr, int px, int bold, const char *s)
{
    if (!g_uiLay) g_uiLay = pango_cairo_create_layout(cr);
    PangoFontDescription *d = pango_font_description_new();
    pango_font_description_set_family(d, "Noto Sans CJK SC");
    pango_font_description_set_size(d, px * PANGO_SCALE);
    pango_font_description_set_weight(d, bold ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL);
    pango_layout_set_font_description(g_uiLay, d);
    char clean[1024];
    pango_layout_set_text(g_uiLay, San(s, clean, sizeof(clean)), -1);
    int w = 0, h = 0;
    pango_layout_get_pixel_size(g_uiLay, &w, &h);
    pango_font_description_free(d);
    return w;
}

/* ---------------- 视图几何 ---------------- */

static int DocPW(void) { return g_doc.pw > 0 ? g_doc.pw : PAGE_W; }
static int DocPH(void) { return g_doc.ph > 0 ? g_doc.ph : PAGE_H; }

static double PageOx(void)
{
    double ox = (g_w - DocPW() * g_scale) / 2;
    return ox < 8 ? 8 : ox;
}

static double PageOy(int page)
{
    return TOOL_H + page * (DocPH() * g_scale + QPAGE_GAP) - g_scroll;
}

static void Relayout(void)
{
    if (g_layOk) LayoutFree(&g_L);
    memset(&g_L, 0, sizeof(g_L));
    LayoutBuild(&g_L, &g_doc);
    g_layOk = 1;
    double docH = RenderDocHeight(&g_L, g_scale);
    int viewH = g_h - TOOL_H - STATUS_H;
    int maxScroll = (int)docH - viewH + 40;
    if (maxScroll < 0) maxScroll = 0;
    if (g_scroll > maxScroll) g_scroll = maxScroll;
    if (g_scroll < 0) g_scroll = 0;
}

static void ScrollToCaret(void)
{
    int page, x, y, h;
    if (!LayoutCaretRect(&g_L, &g_doc, g_doc.pos, &page, &x, &y, &h)) return;
    double top = page * (DocPH() * g_scale + QPAGE_GAP) + y * g_scale;
    double bot = top + h * g_scale;
    int viewH = g_h - TOOL_H - STATUS_H;
    if (top - 40 < g_scroll) g_scroll = (int)(top - 40);
    if (bot + 40 > g_scroll + viewH) g_scroll = (int)(bot + 40 - viewH);
    if (g_scroll < 0) g_scroll = 0;
}

static void Say(const char *m)
{
    snprintf(g_msg, sizeof(g_msg), "%s", m);
    g_msgTick = 0;
}

/* ---------------- 撤销 ---------------- */

static void ClearUndo(void)
{
    for (int i = 0; i < g_nundo; i++) { QDocFree(g_undo[i]); free(g_undo[i]); }
    for (int i = 0; i < g_nredo; i++) { QDocFree(g_redo[i]); free(g_redo[i]); }
    g_nundo = g_nredo = 0;
}

static void UndoPush(void)
{
    if (g_nundo == 64)
    {
        QDocFree(g_undo[0]);
        free(g_undo[0]);
        memmove(&g_undo[0], &g_undo[1], sizeof(QDoc *) * 63);
        g_nundo--;
    }
    g_undo[g_nundo++] = QDocClone(&g_doc);
    for (int i = 0; i < g_nredo; i++) { QDocFree(g_redo[i]); free(g_redo[i]); }
    g_nredo = 0;
}

static void UndoPop(void)
{
    if (g_nundo == 0) { Say("没有可撤销的操作"); return; }
    if (g_nredo < 64) g_redo[g_nredo++] = QDocClone(&g_doc);
    QDoc *d = g_undo[--g_nundo];
    QDocCopy(&g_doc, d);
    QDocFree(d);
    free(d);
    QDocSyncCaretFmt(&g_doc);
    g_caretOn = 1;
}

static void RedoPop(void)
{
    if (g_nredo == 0) { Say("没有可重做的操作"); return; }
    if (g_nundo < 64) g_undo[g_nundo++] = QDocClone(&g_doc);
    QDoc *d = g_redo[--g_nredo];
    QDocCopy(&g_doc, d);
    QDocFree(d);
    free(d);
    QDocSyncCaretFmt(&g_doc);
    g_caretOn = 1;
}

/* ---------------- 编辑动作 ---------------- */

static wchar_t CharAtPos(int pos)
{
    int par, off;
    QDocLocate(&g_doc, pos, &par, &off);
    if (par < 0 || par >= g_doc.npar) return 0;
    QPara *p = &g_doc.paras[par];
    if (off < 0 || off >= p->len) return 0;
    int acc = 0;
    for (int r = 0; r < p->nrun; r++)
    {
        if (off < acc + p->runs[r].len) return p->runs[r].text[off - acc];
        acc += p->runs[r].len;
    }
    return 0;
}

static int TableStopBack(void)
{
    int par, off;
    QDocLocate(&g_doc, g_doc.pos, &par, &off);
    if (par < 0 || par >= g_doc.npar) return 0;
    if (!g_doc.paras[par].inTable) return 0;
    return (off == 0 || CharAtPos(g_doc.pos - 1) == QCELL_CH);
}

static int TableStopFwd(void)
{
    int par, off;
    QDocLocate(&g_doc, g_doc.pos, &par, &off);
    if (par < 0 || par >= g_doc.npar) return 0;
    QPara *p = &g_doc.paras[par];
    if (!p->inTable) return 0;
    if (off >= p->len) return 1;
    return (off == p->len - 1 || CharAtPos(g_doc.pos) == QCELL_CH);
}

static void InsertText(const wchar_t *s, int n)
{
    if (n <= 0) return;
    UndoPush();
    QDocInsert(&g_doc, s, n, g_doc.curSize, g_doc.curBold, g_doc.curUnder);
    g_scroll = g_scroll;
    Relayout();
    ScrollToCaret();
    g_caretOn = 1;
}

static void Backspace(void)
{
    if (g_doc.pos != g_doc.anchor) { UndoPush(); QDocDeleteSel(&g_doc); Relayout(); ScrollToCaret(); g_caretOn = 1; return; }
    if (g_doc.pos <= 0) return;
    if (TableStopBack()) return;
    UndoPush();
    QDocDeleteRange(&g_doc, g_doc.pos - 1, g_doc.pos);
    Relayout();
    ScrollToCaret();
    g_caretOn = 1;
}

static void DeleteForward(void)
{
    if (g_doc.pos != g_doc.anchor) { UndoPush(); QDocDeleteSel(&g_doc); Relayout(); ScrollToCaret(); g_caretOn = 1; return; }
    if (g_doc.pos >= QDocTotal(&g_doc)) return;
    if (TableStopFwd()) return;
    UndoPush();
    QDocDeleteRange(&g_doc, g_doc.pos, g_doc.pos + 1);
    Relayout();
    ScrollToCaret();
    g_caretOn = 1;
}

static void MoveCaret(int delta, int extend)
{
    int total = QDocTotal(&g_doc);
    int p = g_doc.pos + delta;
    if (p < 0) p = 0;
    if (p > total) p = total;
    if (!extend && g_doc.pos != g_doc.anchor)
    {
        if (delta < 0) p = g_doc.pos < g_doc.anchor ? g_doc.pos : g_doc.anchor;
        else           p = g_doc.pos > g_doc.anchor ? g_doc.pos : g_doc.anchor;
        g_doc.anchor = p;
    }
    else if (!extend) g_doc.anchor = p;
    g_doc.pos = p;
    QDocSyncCaretFmt(&g_doc);
    ScrollToCaret();
    g_caretOn = 1;
}

static void MoveVertical(int dir, int extend)
{
    int page, x, y, h;
    if (!LayoutCaretRect(&g_L, &g_doc, g_doc.pos, &page, &x, &y, &h)) return;
    int ty = (dir < 0) ? y - h : y + h;
    int tpage = page;
    if (ty < 0)
    {
        if (page == 0) return;
        tpage = page - 1;
        ty = CONTENT_H - 2;
    }
    else if (ty >= CONTENT_H)
    {
        if (page + 1 >= g_L.n) return;
        tpage = page + 1;
        ty = 1;
    }
    int pos = LayoutHitTest(&g_L, &g_doc, tpage, x, ty);
    g_doc.pos = pos;
    if (!extend) g_doc.anchor = pos;
    QDocSyncCaretFmt(&g_doc);
    ScrollToCaret();
    g_caretOn = 1;
}

static void HomeEnd(int end, int docLevel, int extend)
{
    int pos;
    if (docLevel) pos = end ? QDocTotal(&g_doc) : 0;
    else
    {
        int par, off;
        QDocLocate(&g_doc, g_doc.pos, &par, &off);
        QPara *p = &g_doc.paras[par];
        if (p->inTable)
        {
            int cell = 0, s = 0, e = 0;
            QDocCellAt(p, off, &cell);
            QDocCellSpan(p, cell, &s, &e);
            if (!end) off = (off > s) ? s : 0;
            else      off = (off < e) ? e : p->len;
            pos = QDocOffset(&g_doc, par, off);
        }
        else
            pos = end ? QDocOffset(&g_doc, par, QDocParaLen(&g_doc, par))
                      : QDocOffset(&g_doc, par, 0);
    }
    g_doc.pos = pos;
    if (!extend) g_doc.anchor = pos;
    QDocSyncCaretFmt(&g_doc);
    ScrollToCaret();
    g_caretOn = 1;
}

static void TableCellJump(int back)
{
    int par, off;
    QDocLocate(&g_doc, g_doc.pos, &par, &off);
    if (par < 0 || par >= g_doc.npar) return;
    if (!g_doc.paras[par].inTable) return;

    int tbl = QDocTableOf(&g_doc, par);
    int nc = QDocCellCount(&g_doc.paras[par]);
    int cell = 0, s = 0, e = 0;
    QDocCellAt(&g_doc.paras[par], off, &cell);

    if (!back)
    {
        if (cell < nc - 1)
        {
            QDocCellSpan(&g_doc.paras[par], cell + 1, &s, &e);
            g_doc.pos = g_doc.anchor = QDocOffset(&g_doc, par, s);
        }
        else if (par + 1 < g_doc.npar && g_doc.paras[par + 1].inTable && g_doc.paras[par + 1].tbl == tbl)
            g_doc.pos = g_doc.anchor = QDocOffset(&g_doc, par + 1, 0);
        else
        {
            UndoPush();
            int nr = QDocTableAddRow(&g_doc, par);
            if (nr >= 0) g_doc.pos = g_doc.anchor = QDocOffset(&g_doc, nr, 0);
            Relayout();
        }
    }
    else
    {
        if (cell > 0)
        {
            QDocCellSpan(&g_doc.paras[par], cell - 1, &s, &e);
            g_doc.pos = g_doc.anchor = QDocOffset(&g_doc, par, s);
        }
        else if (par > 0 && g_doc.paras[par - 1].inTable && g_doc.paras[par - 1].tbl == tbl)
        {
            int pn = QDocCellCount(&g_doc.paras[par - 1]) - 1;
            QDocCellSpan(&g_doc.paras[par - 1], pn, &s, &e);
            g_doc.pos = g_doc.anchor = QDocOffset(&g_doc, par - 1, s);
        }
    }
    QDocSyncCaretFmt(&g_doc);
    ScrollToCaret();
    g_caretOn = 1;
}

/* 格式：0 字号 1 粗体 2 下划线 3 对齐 4 行距 5 缩进（与模型层口径一致） */
static int g_lineRule;      /* 行距档 0/1/2，循环切换 */
static int g_indentOn;      /* 首行缩进开关 */

static void ApplyCharSel(int what, int val)
{
    int a = g_doc.pos < g_doc.anchor ? g_doc.pos : g_doc.anchor;
    int b = g_doc.pos < g_doc.anchor ? g_doc.anchor : g_doc.pos;
    UndoPush();
    if (a == b) QDocSetCharAttr(&g_doc, a, a, what, val);
    else QDocSetCharAttr(&g_doc, a, b, what, val);
    QDocSyncCaretFmt(&g_doc);
    /* 落一次光标格式，保证接着打字沿用刚才的格式 */
    QDocSetCharAttr(&g_doc, g_doc.pos, g_doc.pos, what, val);
}

static void ApplyParaSel(int what, int val)
{
    int a = g_doc.pos < g_doc.anchor ? g_doc.pos : g_doc.anchor;
    int b = g_doc.pos < g_doc.anchor ? g_doc.anchor : g_doc.pos;
    UndoPush();
    if (a == b)
    {
        int par, off;
        QDocLocate(&g_doc, a, &par, &off);
        int s = QDocOffset(&g_doc, par, 0);
        int e = QDocOffset(&g_doc, par, QDocParaLen(&g_doc, par));
        if (e > s) QDocSetParaAttr(&g_doc, s, e, what, val);
        else QDocSetParaAttr(&g_doc, s, s, what, val);
    }
    else QDocSetParaAttr(&g_doc, a, b, what, val);
}

static void FmtToggleBold(void)
{
    int s, b, u;
    QDocCharFmtAt(&g_doc, g_doc.pos, &s, &b, &u);
    ApplyCharSel(1, b ? 0 : 1);
}

static void FmtToggleUnder(void)
{
    int s, b, u;
    QDocCharFmtAt(&g_doc, g_doc.pos, &s, &b, &u);
    ApplyCharSel(2, u ? 0 : 1);
}

static void FmtSize(int delta)
{
    int s, b, u;
    QDocCharFmtAt(&g_doc, g_doc.pos, &s, &b, &u);
    int next = s + delta;
    if (next < 6) next = 6;
    if (next > 72) next = 72;
    ApplyCharSel(0, next);
}

static void FmtAlign(int val) { ApplyParaSel(3, val); }

static void FmtLine(void)
{
    int s, b, u;
    QDocCharFmtAt(&g_doc, g_doc.pos, &s, &b, &u);
    g_lineRule = (g_lineRule + 1) % 3;
    ApplyParaSel(4, g_lineRule);
    char m[64];
    const char *nm[3] = { "单倍行距", "1.5 倍行距", "双倍行距" };
    snprintf(m, sizeof(m), "行距：%s", nm[g_lineRule]);
    Say(m);
}

static void FmtIndent(void)
{
    g_indentOn = !g_indentOn;
    ApplyParaSel(5, g_indentOn ? 1 : 0);
    Say(g_indentOn ? "首行缩进两字" : "取消首行缩进");
}

/* ---------------- 打开 / 保存 ---------------- */

static void EnsureHome(void)
{
    const char *h = getenv("HOME");
    if (!h) h = ".";
    char dir[512];
    snprintf(dir, sizeof(dir), "%s/文档", h);
    mkdir(dir, 0755);   /* 已存在也不算错 */
}

static void DefaultPath(char *out, int cap)
{
    const char *h = getenv("HOME");
    if (!h) h = ".";
    snprintf(out, cap, "%s/文档/未命名.qrof", h);
}

static void DoNew(void)
{
    ClearUndo();
    QDocClear(&g_doc);
    g_doc.pos = g_doc.anchor = 0;
    g_path[0] = 0;
    Relayout();
    g_scroll = 0;
    Say("新建了空文档");
}

static void DoOpenPath(const char *path)
{
    wchar_t wp[1024];
    U2W(path, wp, 1024);
    QDoc nd;
    QDocInit(&nd);

    /* 按扩展名分派：.docx 走 DOCX 导入（只读进来，存还是存 QROF） */
    int isDocx = 0;
    {
        int L = (int)strlen(path);
        if (L > 5 && path[L - 5] == '.' &&
            (path[L - 4] == 'd' || path[L - 4] == 'D') &&
            (path[L - 3] == 'o' || path[L - 3] == 'O') &&
            (path[L - 2] == 'c' || path[L - 2] == 'C') &&
            (path[L - 1] == 'x' || path[L - 1] == 'X'))
            isDocx = 1;
    }
    int ok = isDocx ? QDocxLoad(&nd, wp) : QrofLoad(&nd, wp);
    if (!ok)
    {
        QDocFree(&nd);
        Say(isDocx ? "DOCX 读不出来（只支持 .docx，老 .doc 不支持）" : "打不开这个文件（只认 QROF 3 / QROF 4）");
        return;
    }
    ClearUndo();                 /* 换了文档，旧的撤销栈作废，否则一按撤销就把刚打开的文件撤成空白 */
    QDocCopy(&g_doc, &nd);
    QDocFree(&nd);
    snprintf(g_path, sizeof(g_path), "%s", path);
    g_doc.pos = g_doc.anchor = 0;
    QDocSyncCaretFmt(&g_doc);
    Relayout();
    g_scroll = 0;
    Say(isDocx ? "已导入 DOCX，保存时会存成 QROF" : "已打开");
}

static void DoSavePath(const char *path0)
{
    char path[1200];
    snprintf(path, sizeof(path), "%s", path0);
    if (!strstr(path, ".qrof") && !strstr(path, ".QROF")) strncat(path, ".qrof", sizeof(path) - strlen(path) - 1);
    wchar_t wp[1024];
    U2W(path, wp, 1024);
    if (!QrofSave(&g_doc, wp)) { Say("保存失败，看看路径"); return; }
    snprintf(g_path, sizeof(g_path), "%s", path);
    char m[200];
    snprintf(m, sizeof(m), "已保存：%s", path);
    Say(m);
}

static void DoExportTxt(const char *path0)
{
    char path[1200];
    snprintf(path, sizeof(path), "%s", path0);
    if (!strstr(path, ".txt")) strncat(path, ".txt", sizeof(path) - strlen(path) - 1);
    wchar_t wp[1024];
    U2W(path, wp, 1024);
    if (!TxtSave(&g_doc, wp)) { Say("导出失败"); return; }
    char m[200];
    snprintf(m, sizeof(m), "已导出 TXT：%s", path);
    Say(m);
}

static void DoInsertTable(int rows, int cols)
{
    if (rows < 1) rows = 1;
    if (rows > 64) rows = 64;
    if (cols < 1) cols = 1;
    if (cols > QTBL_MAXCOL) cols = QTBL_MAXCOL;
    UndoPush();
    if (QDocInsertTable(&g_doc, rows, cols) < 0) { Say("表格建不出来"); return; }
    QDocSyncCaretFmt(&g_doc);
    Relayout();
    ScrollToCaret();
}

static void DoHeaderFooter(int isHeader)
{
    const wchar_t *cur = isHeader ? g_doc.header : g_doc.footer;
    char init[300] = "";
    W2U(cur, init, sizeof(init));
    if (!init[0]) snprintf(init, sizeof(init), isHeader ? "Quiddre Officer · 第 {P} 页" : "第 {P} 页 / 共 {N} 页");
    g_promptId = isHeader ? B_HDR : B_FTR;
    g_promptTitle = isHeader ? "页眉" : "页脚";
    g_promptHint = "可用 {P} 当前页、{N} 总页数；留空则清除";
    snprintf(g_promptBuf, sizeof(g_promptBuf), "%s", init);
    g_promptLen = (int)strlen(g_promptBuf);
}

/* ---------------- 绘制 ---------------- */

static void PushBtn(int id, const char *label, int *x, int y, int h)
{
    int w = UiTextW(g_cr, 13, 0, label) + 18;
    if (w < 40) w = 40;
    if (g_nbtn < 40)
    {
        g_btn[g_nbtn].id = id;
        g_btn[g_nbtn].x = *x;
        g_btn[g_nbtn].y = y;
        g_btn[g_nbtn].w = w;
        g_btn[g_nbtn].h = h;
        g_nbtn++;
    }
    *x += w + 6;
}

static void DrawToolbar(void)
{
    cairo_t *cr = g_cr;
    cairo_set_source_rgb(cr, 0.965, 0.968, 0.976);
    cairo_rectangle(cr, 0, 0, g_w, TOOL_H);
    cairo_fill(cr);
    cairo_set_source_rgb(cr, 0.86, 0.87, 0.89);
    cairo_set_line_width(cr, 1);
    cairo_move_to(cr, 0, TOOL_H - 0.5);
    cairo_line_to(cr, g_w, TOOL_H - 0.5);
    cairo_stroke(cr);

    /* 标题行 */
    char title[600];
    if (g_path[0]) snprintf(title, sizeof(title), "Quiddre Officer %s   ·   %s", APP_VER, g_path);
    else snprintf(title, sizeof(title), "Quiddre Officer %s   ·   未命名.qrof", APP_VER);
    cairo_set_source_rgb(cr, 0.15, 0.20, 0.35);
    UiText(cr, 14, 6, 15, 1, title);

    g_nbtn = 0;
    int x = 14, y1 = 34, y2 = 62, y3 = 90, bh = 24;

    PushBtn(B_NEW, "新建", &x, y1, bh);
    PushBtn(B_OPEN, "打开", &x, y1, bh);
    PushBtn(B_SAVE, "保存", &x, y1, bh);
    PushBtn(B_TXT, "导出TXT", &x, y1, bh);
    x += 8;
    PushBtn(B_IMG, "插图", &x, y1, bh);
    PushBtn(B_TBL, "表格", &x, y1, bh);
    PushBtn(B_HDR, "页眉", &x, y1, bh);
    PushBtn(B_FTR, "页脚", &x, y1, bh);
    x += 8;
    PushBtn(B_UNDO, "撤销", &x, y1, bh);
    PushBtn(B_REDO, "重做", &x, y1, bh);
    x += 8;
    PushBtn(B_PAGE, "页面", &x, y1, bh);
    PushBtn(B_PDF, "导出PDF", &x, y1, bh);
    PushBtn(B_PRINT, "打印", &x, y1, bh);

    x = 14;
    PushBtn(B_BOLD, "B 粗", &x, y2, bh);
    PushBtn(B_UNDER, "U 线", &x, y2, bh);
    PushBtn(B_SZDN, "字-", &x, y2, bh);
    PushBtn(B_SZUP, "字+", &x, y2, bh);
    x += 8;
    PushBtn(B_LEFT, "左", &x, y2, bh);
    PushBtn(B_CENTER, "中", &x, y2, bh);
    PushBtn(B_RIGHT, "右", &x, y2, bh);
    x += 8;
    PushBtn(B_LINE, "行距", &x, y2, bh);
    PushBtn(B_INDENT, "缩进", &x, y2, bh);
    PushBtn(B_LIST, "列表", &x, y2, bh);
    PushBtn(B_NUM, "编号", &x, y2, bh);
    PushBtn(B_SPACE, "段距", &x, y2, bh);
    x += 8;
    PushBtn(B_ZOUT, "缩小", &x, y2, bh);
    PushBtn(B_ZIN, "放大", &x, y2, bh);
    PushBtn(B_Z100, "100%", &x, y2, bh);
    x += 8;
    PushBtn(B_FIND, "查找", &x, y2, bh);
    PushBtn(B_REPL, "替换", &x, y2, bh);

    x = 14;
    PushBtn(B_COPY, "复制", &x, y3, bh);
    PushBtn(B_CUT, "剪切", &x, y3, bh);
    PushBtn(B_PASTE, "粘贴", &x, y3, bh);
    x += 8;
    PushBtn(B_MERGE, "合并右", &x, y3, bh);
    PushBtn(B_MERGV, "合并下", &x, y3, bh);
    PushBtn(B_BORDER, "边框", &x, y3, bh);
    PushBtn(B_THEAD, "表头", &x, y3, bh);

    static int dumped;
    if (getenv("QDBG") && !dumped)
    {
        dumped = 1;
        for (int i = 0; i < g_nbtn; i++)
            fprintf(stderr, "rect id=%d x=%d y=%d w=%d h=%d\n",
                    g_btn[i].id, g_btn[i].x, g_btn[i].y, g_btn[i].w, g_btn[i].h);
    }

    for (int i = 0; i < g_nbtn; i++)
    {
        struct Btn *b = &g_btn[i];
        int on = 0;
        if (b->id == B_BOLD && g_doc.curBold) on = 1;
        if (b->id == B_UNDER && g_doc.curUnder) on = 1;
        if (b->id == B_LIST || b->id == B_NUM)
        {
            int par, off;
            QDocLocate(&g_doc, g_doc.pos, &par, &off);
            if (par >= 0 && par < g_doc.npar)
            {
                if (b->id == B_LIST && g_doc.paras[par].list == 1) on = 1;
                if (b->id == B_NUM && g_doc.paras[par].list == 2) on = 1;
            }
        }
        cairo_set_source_rgb(cr, on ? 0.83 : 0.99, on ? 0.89 : 0.99, on ? 0.98 : 1.0);
        cairo_rectangle(cr, b->x, b->y, b->w, b->h);
        cairo_fill_preserve(cr);
        cairo_set_source_rgb(cr, 0.78, 0.80, 0.84);
        cairo_set_line_width(cr, 1);
        cairo_stroke(cr);

        /* 取回标签 */
        const char *lab = "";
        switch (b->id)
        {
        case B_NEW: lab = "新建"; break;      case B_OPEN: lab = "打开"; break;
        case B_SAVE: lab = "保存"; break;     case B_TXT: lab = "导出TXT"; break;
        case B_IMG: lab = "插图"; break;      case B_TBL: lab = "表格"; break;
        case B_HDR: lab = "页眉"; break;      case B_FTR: lab = "页脚"; break;
        case B_UNDO: lab = "撤销"; break;     case B_REDO: lab = "重做"; break;
        case B_BOLD: lab = "B 粗"; break;     case B_UNDER: lab = "U 线"; break;
        case B_SZDN: lab = "字-"; break;      case B_SZUP: lab = "字+"; break;
        case B_LEFT: lab = "左"; break;       case B_CENTER: lab = "中"; break;
        case B_RIGHT: lab = "右"; break;      case B_LINE: lab = "行距"; break;
        case B_INDENT: lab = "缩进"; break;   case B_ZOUT: lab = "缩小"; break;
        case B_ZIN: lab = "放大"; break;      case B_Z100: lab = "100%"; break;
        case B_PAGE: lab = "页面"; break;      case B_LIST: lab = "列表"; break;
        case B_NUM: lab = "编号"; break;       case B_SPACE: lab = "段距"; break;
        case B_FIND: lab = "查找"; break;      case B_REPL: lab = "替换"; break;
        case B_COPY: lab = "复制"; break;      case B_CUT: lab = "剪切"; break;
        case B_PASTE: lab = "粘贴"; break;     case B_PDF: lab = "导出PDF"; break;
        case B_PRINT: lab = "打印"; break;     case B_MERGE: lab = "合并右"; break;
        case B_MERGV: lab = "合并下"; break;   case B_BORDER: lab = "边框"; break;
        case B_THEAD: lab = "表头"; break;
        }
        cairo_set_source_rgb(cr, 0.13, 0.14, 0.16);
        int tw = UiTextW(cr, 13, 0, lab);
        UiText(cr, b->x + (b->w - tw) / 2, b->y + 4, 13, 0, lab);
    }
}

static void DrawSelection(void)
{
    int a = g_doc.pos, b = g_doc.anchor;
    if (a == b) return;
    if (a > b) { int t = a; a = b; b = t; }

    cairo_t *cr = g_cr;
    double ox = PageOx();
    for (int pi = 0; pi < g_L.n; pi++)
    {
        double oy = PageOy(pi);
        if (oy > g_h || oy + PAGE_H * g_scale < TOOL_H) continue;
        QPage *pg = &g_L.pages[pi];
        for (int li = 0; li < pg->n; li++)
        {
            QLine *ln = &pg->lines[li];
            int lineStart = QDocOffset(&g_doc, ln->par, ln->s);
            int lineEnd = QDocOffset(&g_doc, ln->par, ln->e);
            if (lineEnd <= a || lineStart >= b) continue;

            QPara *p = &g_doc.paras[ln->par];
            int x = ln->x0, acc = 0;
            double yy = oy + ln->y * g_scale;
            double hh = ln->h * g_scale;
            for (int r = 0; r < p->nrun; r++)
            {
                QRun *rn = &p->runs[r];
                for (int k = 0; k < rn->len; k++)
                {
                    int idx = acc + k;
                    if (idx < ln->s) continue;
                    if (idx >= ln->e) break;
                    int w = (rn->kind == 1) ? rn->imgW : LayoutCharW(rn->size, rn->bold, rn->text[k]);
                    int gp = lineStart + (idx - ln->s);
                    if (gp >= a && gp < b)
                    {
                        cairo_set_source_rgba(cr, 0.30, 0.52, 0.92, 0.30);
                        cairo_rectangle(cr, ox + x * g_scale, yy, w * g_scale, hh);
                        cairo_fill(cr);
                    }
                    x += w;
                }
                acc += rn->len;
            }
        }
    }
}

static void DrawCaret(void)
{
    int a = g_doc.pos, b = g_doc.anchor;
    if (a != b) return;
    int page, x, y, h;
    if (!LayoutCaretRect(&g_L, &g_doc, g_doc.pos, &page, &x, &y, &h)) return;
    double ox = PageOx(), oy = PageOy(page);
    if (oy + PAGE_H * g_scale < TOOL_H || oy > g_h) return;
    cairo_set_source_rgb(g_cr, 0.10, 0.12, 0.18);
    cairo_rectangle(g_cr, ox + x * g_scale, oy + y * g_scale, 1.6, h * g_scale);
    cairo_fill(g_cr);
}

static void DrawStatus(void)
{
    cairo_t *cr = g_cr;
    int y = g_h - STATUS_H;
    cairo_set_source_rgb(cr, 0.965, 0.968, 0.976);
    cairo_rectangle(cr, 0, y, g_w, STATUS_H);
    cairo_fill(cr);
    cairo_set_source_rgb(cr, 0.86, 0.87, 0.89);
    cairo_move_to(cr, 0, y + 0.5);
    cairo_line_to(cr, g_w, y + 0.5);
    cairo_stroke(cr);

    int page = 1, x = 0, cy = 0, chh = 0;
    LayoutCaretRect(&g_L, &g_doc, g_doc.pos, &page, &x, &cy, &chh);

    page += 1;   /* LayoutCaretRect 给的是 0 基页号 */
    char s[400];
    if (g_path[0])
    {
        const char *base = strrchr(g_path, '/');
        snprintf(s, sizeof(s), "第 %d / %d 页   ·   %d 字   ·   %s   ·   %d%%", page, g_L.n,
                 QDocTextLen(&g_doc), base ? base + 1 : g_path, (int)(g_scale * 100));
    }
    else
        snprintf(s, sizeof(s), "第 %d / %d 页   ·   %d 字   ·   未命名.qrof   ·   %d%%", page, g_L.n,
                 QDocTextLen(&g_doc), (int)(g_scale * 100));
    cairo_set_source_rgb(cr, 0.30, 0.32, 0.36);
    UiText(cr, 10, y + 5, 12, 0, s);

    if (g_msg[0])
    {
        int w = UiTextW(cr, 12, 0, g_msg);
        cairo_set_source_rgb(cr, 0.16, 0.36, 0.60);
        UiText(cr, g_w - w - 12, y + 5, 12, 0, g_msg);
    }
}

static void DrawPrompt(void)
{
    cairo_t *cr = g_cr;
    cairo_set_source_rgba(cr, 0, 0, 0, 0.35);
    cairo_rectangle(cr, 0, 0, g_w, g_h);
    cairo_fill(cr);

    int w = 560, h = 156;
    int x = (g_w - w) / 2, y = (g_h - h) / 2;
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_rectangle(cr, x, y, w, h);
    cairo_fill_preserve(cr);
    cairo_set_source_rgb(cr, 0.55, 0.58, 0.64);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);

    cairo_set_source_rgb(cr, 0.13, 0.16, 0.24);
    UiText(cr, x + 20, y + 14, 15, 1, g_promptTitle);
    cairo_set_source_rgb(cr, 0.42, 0.45, 0.50);
    UiText(cr, x + 20, y + 40, 12, 0, g_promptHint);

    cairo_set_source_rgb(cr, 0.98, 0.98, 0.99);
    cairo_rectangle(cr, x + 20, y + 64, w - 40, 30);
    cairo_fill_preserve(cr);
    cairo_set_source_rgb(cr, 0.70, 0.74, 0.82);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);

    /* 光标前的内容与光标 */
    char left[512];
    snprintf(left, sizeof(left), "%.*s", g_promptLen, g_promptBuf);
    cairo_set_source_rgb(cr, 0.10, 0.11, 0.13);
    UiText(cr, x + 26, y + 69, 13, 0, left);
    int tw = UiTextW(cr, 13, 0, left);
    cairo_rectangle(cr, x + 26 + tw + 1, y + 68, 1.4, 20);
    cairo_fill(cr);

    cairo_set_source_rgb(cr, 0.42, 0.45, 0.50);
    UiText(cr, x + 20, y + 108, 12, 0, "回车 确定   ·   Esc 取消");

    char ok[32];
    snprintf(ok, sizeof(ok), "确定");
    int bw = 74, bh = 26;
    cairo_set_source_rgb(cr, 0.16, 0.38, 0.72);
    cairo_rectangle(cr, x + w - 20 - bw, y + 106, bw, bh);
    cairo_fill(cr);
    cairo_set_source_rgb(cr, 1, 1, 1);
    UiText(cr, x + w - 20 - bw + 22, y + 111, 13, 0, ok);
}

static void DrawAll(void)
{
    if (!g_cr) return;
    cairo_t *cr = g_cr;

    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_rectangle(cr, 0, 0, g_w, g_h);
    cairo_fill(cr);

    /* 页面区：先裁到页面区域，再画 */
    cairo_save(cr);
    cairo_rectangle(cr, 0, TOOL_H, g_w, g_h - TOOL_H - STATUS_H);
    cairo_clip(cr);
    int viewH = g_h - TOOL_H - STATUS_H;
    RenderView(cr, &g_doc, &g_L, g_scale, g_scroll - TOOL_H, g_w, viewH + TOOL_H);
    DrawSelection();
    DrawCaret();
    cairo_restore(cr);

    DrawToolbar();
    DrawStatus();
    if (g_promptId) DrawPrompt();

    cairo_surface_flush(g_surf);
    XFlush(g_dpy);
}

/* ---------------- 命中测试 ---------------- */

static void HitAt(int vx, int vy, int resetAnchor)
{
    if (vy < TOOL_H || vy > g_h - STATUS_H) return;
    double docY = vy - TOOL_H + g_scroll;
    double step = DocPH() * g_scale + QPAGE_GAP;
    int page = (int)(docY / step);
    if (page < 0) page = 0;
    if (page >= g_L.n) page = g_L.n - 1;
    double oy = page * step;
    int px = (int)((vx - PageOx()) / g_scale);
    int py = (int)((docY - oy) / g_scale);
    int pos = LayoutHitTest(&g_L, &g_doc, page, px, py);
    g_doc.pos = pos;
    if (resetAnchor) g_doc.anchor = pos;
    QDocSyncCaretFmt(&g_doc);
    g_caretOn = 1;
}

/* ---------------- 0.9.0 新增：剪贴板 / 查找替换 / 页面 / 列表 / 合并 ---------------- */

static Atom A_CLIP, A_TGT, A_UTF8, A_TXT, A_PROP;
static char g_clip[65536];
static int g_clipLen, g_clipOwn;
static wchar_t g_find[128]; static int g_findLen;
static wchar_t g_replNew[128]; static int g_replNewLen;
static int g_findLast;
static int g_replStage;
static int g_dragPar = -1, g_dragCell, g_dragBase, g_dragBase2, g_dragX0;

static int WcToU8(wchar_t c, char *b)
{
    if (c < 0x80) { b[0] = (char)c; return 1; }
    if (c < 0x800) { b[0] = (char)(0xC0 | (c >> 6)); b[1] = (char)(0x80 | (c & 0x3F)); return 2; }
    b[0] = (char)(0xE0 | (c >> 12));
    b[1] = (char)(0x80 | ((c >> 6) & 0x3F));
    b[2] = (char)(0x80 | (c & 0x3F));
    return 3;
}

/* 把选区导成 UTF-8 纯文本：段落之间换行，单元格之间制表符 */
static int SelText(char *out, int cap)
{
    int a = g_doc.pos, b = g_doc.anchor;
    if (a > b) { int t = a; a = b; b = t; }
    if (a == b) return 0;
    int o = 0;
    for (int q = a; q < b && o < cap - 8; q++)
    {
        int par, off;
        QDocLocate(&g_doc, q, &par, &off);
        if (par < 0 || par >= g_doc.npar) break;
        if (off == 0 && q > 0) out[o++] = '\n';
        wchar_t c = CharAtPos(q);
        if (c == QCELL_CH) { out[o++] = '\t'; continue; }
        if (c == QIMG_CH || c == 0) continue;
        o += WcToU8(c, out + o);
    }
    out[o] = 0;
    return o;
}

static void ClipSet(void)
{
    int n = SelText(g_clip, (int)sizeof(g_clip));
    if (n <= 0) { Say("先选中一段文字再复制"); return; }
    g_clipLen = n;
    g_clipOwn = 1;
    XSetSelectionOwner(g_dpy, A_CLIP, g_win, CurrentTime);
    Say("已复制到剪贴板");
}

static void ClipPaste(void)
{
    XConvertSelection(g_dpy, A_CLIP, A_UTF8, A_PROP, g_win, CurrentTime);
}

/* 收到 CLIPBOARD 内容后插入：\n 断行；在表格里 \t 分格（可直接把表格粘成表格） */
static void PasteUtf8(const char *buf, int n)
{
    if (n <= 0) { Say("剪贴板是空的"); return; }
    wchar_t *wb = (wchar_t *)malloc(sizeof(wchar_t) * (size_t)(n + 2));
    if (!wb) return;
    int wn = MultiByteToWideChar(0, 0, buf, n, wb, n + 1);
    if (wn <= 0) { free(wb); Say("剪贴板内容无法识别"); return; }

    UndoPush();
    QDocDeleteSel(&g_doc);

    int par, off;
    QDocLocate(&g_doc, g_doc.pos, &par, &off);
    int tbl = QDocTableOf(&g_doc, par);

    if (tbl < 0)
    {
        for (int i = 0; i < wn; i++)
        {
            if (wb[i] == L'\r') continue;
            if (wb[i] == L'\n') { QDocSplitPara(&g_doc); continue; }
            if (wb[i] == L'\t') { QDocAppendChar(&g_doc, L' '); QDocAppendChar(&g_doc, L' '); continue; }
            QDocAppendChar(&g_doc, wb[i]);
        }
    }
    else
    {
        int cols = g_doc.tbls[tbl].cols;
        int hasT = 0, hasN = 0;
        for (int i = 0; i < wn; i++)
        {
            if (wb[i] == L'\t') hasT = 1;
            if (wb[i] == L'\n') hasN = 1;
        }

        if (hasT || hasN)
        {
            /* 块粘贴：在光标行下面一行行加，一行一条，\t 一格 */
            int i = 0;
            while (i <= wn)
            {
                int np = QDocTableAddRow(&g_doc, par);
                if (np < 0) break;
                par = np;
                int cell = 0;
                while (i < wn && wb[i] != L'\n')
                {
                    if (wb[i] == L'\r') { i++; continue; }
                    if (wb[i] == L'\t')
                    {
                        if (cell + 1 < cols) { QDocAppendChar(&g_doc, QCELL_CH); cell++; }
                        i++;
                        continue;
                    }
                    QDocAppendChar(&g_doc, wb[i]);
                    i++;
                }
                if (i < wn && wb[i] == L'\n') i++;
                if (i >= wn) break;
            }
        }
        else
        {
            for (int i = 0; i < wn; i++)
            {
                if (wb[i] == L'\r') continue;
                if (wb[i] == L'\n') { QDocSplitPara(&g_doc); continue; }
                QDocAppendChar(&g_doc, wb[i]);
            }
        }
    }

    free(wb);
    Relayout();
    ScrollToCaret();
    Say("已粘贴");
}

/* 在 [from,to) 范围内找 pat，返回起点，找不到 -1 */
static int FindIn(int from, int to, const wchar_t *pat, int n)
{
    if (n <= 0) return -1;
    for (int i = from; i + n <= to; i++)
    {
        int k = 0;
        for (; k < n; k++)
            if (CharAtPos(i + k) != pat[k]) break;
        if (k == n) return i;
    }
    return -1;
}

static void FindNext(void)
{
    if (g_findLen <= 0) { Say("先按「查找」输入要找的字"); return; }
    int total = QDocTotal(&g_doc);
    int from = g_doc.pos + (g_doc.pos != g_doc.anchor ? 1 : 0);
    if (from >= total) from = 0;
    int p = FindIn(from, total, g_find, g_findLen);
    if (p < 0 && from > 0) p = FindIn(0, total, g_find, g_findLen);
    if (p < 0) { Say("没找到"); return; }
    g_doc.pos = p;
    g_doc.anchor = p + g_findLen;
    g_findLast = p;
    Relayout();
    ScrollToCaret();
    Say("找到一处");
}

static void ReplaceOne(void)
{
    if (g_findLen <= 0) { Say("先按「查找」输入要找的字"); return; }
    int a = g_doc.pos, b = g_doc.anchor;
    if (a > b) { int t = a; a = b; b = t; }
    int hit = -1;
    if (b - a == g_findLen) hit = FindIn(a, a + g_findLen + 1, g_find, g_findLen);
    if (hit != a) hit = FindIn(a, QDocTotal(&g_doc), g_find, g_findLen);

    if (hit < 0) { Say("没找到可替换的字"); return; }
    g_doc.pos = hit;
    g_doc.anchor = hit + g_findLen;
    UndoPush();
    QDocDeleteSel(&g_doc);
    for (int i = 0; i < g_replNewLen; i++)
        QDocAppendChar(&g_doc, g_replNew[i]);
    Relayout();
    ScrollToCaret();
    Say("已替换一处");
}

/* "A4 96 96 96 96" 或 "Letter 96 96 96 96"：纸型 + 上下左右边距 */
static void ApplyPageSetup(const char *buf)
{
    int paper = 0, m[4] = { 96, 96, 96, 96 };
    const char *p = buf;
    while (*p == ' ') p++;
    if (*p == 'L' || *p == 'l') paper = 1;
    while (*p && *p != ' ') p++;
    for (int i = 0; i < 4; i++)
    {
        while (*p == ' ') p++;
        if (*p < '0' || *p > '9') break;
        m[i] = atoi(p);
        if (m[i] < 0) m[i] = 0;
        if (m[i] > 400) m[i] = 400;
        while (*p >= '0' && *p <= '9') p++;
    }
    QDocPageSetup(&g_doc, paper, m[0], m[1], m[2], m[3]);
    g_scroll = 0;
    Relayout();
    Say(paper ? "纸型 Letter，页边距已应用" : "纸型 A4，页边距已应用");
}

/* "6 12"：段前、段后（磅） */
static void ApplySpacing(const char *buf)
{
    int sb = 0, sa = 0;
    if (sscanf(buf, "%d %d", &sb, &sa) != 2) { Say("格式：段前 段后，例如 6 12"); return; }
    if (sb < 0) sb = 0; if (sb > 200) sb = 200;
    if (sa < 0) sa = 0; if (sa > 200) sa = 200;
    QDocSetSpacing(&g_doc, 0, QDocTotal(&g_doc), sb, sa);
    Relayout();
    Say("段前段后距已应用");
}

/* 当前光标是否在表格里；返回表段落下标与格号 */
static int CurCell(int *cellOut)
{
    int par, off;
    QDocLocate(&g_doc, g_doc.pos, &par, &off);
    if (par < 0 || par >= g_doc.npar) return -1;
    if (QDocTableOf(&g_doc, par) < 0) return -1;
    int ci = 0;
    QDocCellAt(&g_doc.paras[par], off, &ci);
    if (cellOut) *cellOut = ci;
    return par;
}

static void DoMerge(int dc, int dr)
{
    int cell;
    int par = CurCell(&cell);
    if (par < 0) { Say("光标不在表格里"); return; }
    if (!QDocTableMerge(&g_doc, par, cell, dc, dr)) { Say("这一格没法再合并了"); return; }
    Relayout();
    Say("已合并单元格");
}

static void DoBorder(void)
{
    int cell;
    int par = CurCell(&cell);
    if (par < 0) { Say("光标不在表格里"); return; }
    QPara *p = &g_doc.paras[par];
    int on = ((p->cborder[cell] & 15) == 15) ? 0 : 1;
    QDocTableBorder(&g_doc, par, cell, 15, on);
    Relayout();
    Say(on ? "这一格四边有线" : "这一格四边无线");
}

static void DoTableHeader(void)
{
    int par, off;
    QDocLocate(&g_doc, g_doc.pos, &par, &off);
    if (par < 0 || par >= g_doc.npar || QDocTableOf(&g_doc, par) < 0) { Say("光标不在表格里"); return; }
    int ti = QDocTableOf(&g_doc, par);
    if (ti < 0) { Say("光标不在表格里"); return; }
    QTable *t = &g_doc.tbls[ti];
    int on = t->hdr ? 0 : 1;
    QDocTableHeader(&g_doc, par, on);
    Relayout();
    Say(on ? "表头行会在每页顶部重复" : "已取消表头重复");
}

/* 导出 PDF：cairo 的 PDF 后端直接出矢量页 */
static void DoExportPdf(void)
{
    char path[512];
    if (g_path[0])
    {
        snprintf(path, sizeof(path), "%s", g_path);
        char *dot = strrchr(path, '.');
        if (dot) *dot = 0;
        strncat(path, ".pdf", sizeof(path) - strlen(path) - 1);
    }
    else snprintf(path, sizeof(path), "untitled.pdf");

    if (RenderExportPdf(&g_doc, &g_L, path))
    {
        snprintf(g_msg, sizeof(g_msg), "已导出 PDF：%s", path);
        g_msgTick = 0;
    }
    else Say("导出 PDF 失败");
}

static void DoPrint(void)
{
    char path[512];
    snprintf(path, sizeof(path), "/tmp/qo-print-%d.pdf", (int)getpid());
    if (!RenderExportPdf(&g_doc, &g_L, path)) { Say("生成打印文件失败"); return; }
    char cmd[640];
    snprintf(cmd, sizeof(cmd), "lp '%s' >/dev/null 2>&1 || xdg-open '%s' >/dev/null 2>&1 &", path, path);
    if (system(cmd) == 0) Say("已交给系统打印（没装打印机时会打开 PDF）");
    else Say("调用系统打印失败");
}

/* ---------------- 按钮动作 ---------------- */

/* 命中表格竖线（列边界）就进入拖列宽状态：用排版出来的格盒右边缘判，
 * 因为列宽进排版时会按版心宽归一化，直接用 colw 累加会差几像素 */
static int ColEdgeAt(int sx, int sy)
{
    for (int i = 0; i < g_L.nfrag; i++)
    {
        QTableFrag *f = &g_L.frags[i];
        if (f->cont) continue;
        int top = (int)(PageOy(f->page) + f->y * g_scale);
        int bot = (int)(PageOy(f->page) + (f->y + f->h) * g_scale);
        if (sy < top - 6 || sy > bot + 6) continue;
        int ti = QDocTableOf(&g_doc, f->par);
        if (ti < 0) continue;
        QTable *t = &g_doc.tbls[ti];
        if (t->cols < 2) continue;

        for (int b = 0; b < f->nbox; b++)
        {
            int ex = (int)(PageOx() + (f->box[b].x + f->box[b].w) * g_scale);
            if (sx < ex - 4 || sx > ex + 4) continue;
            /* 这条边是第几列右边：数一下有几个格盒的左边在它左面 */
            int col = 0;
            for (int k = 0; k < f->nbox; k++)
                if (f->box[k].x < f->box[b].x + f->box[b].w - 1) col++;
            if (col < 1 || col > t->cols - 1) continue;
            g_dragPar = f->par;
            g_dragCell = col;
            g_dragX0 = sx;
            g_dragBase = t->colw[col - 1];
            g_dragBase2 = t->colw[col];
            return 1;
        }
    }
    return 0;
}

static void DragCol(int sx)
{
    int ti = QDocTableOf(&g_doc, g_dragPar);
    if (ti < 0) { g_dragPar = -1; return; }
    QTable *t = &g_doc.tbls[ti];
    int d = (int)((sx - g_dragX0) / g_scale);
    int a = g_dragBase + d;
    int b = g_dragBase2 - d;
    if (a < 24) { b -= (24 - a); a = 24; }
    if (b < 24) { a -= (24 - b); b = 24; }
    if (a < 24 || b < 24) return;
    if (t->colw[g_dragCell - 1] == a && t->colw[g_dragCell] == b) return;
    t->colw[g_dragCell - 1] = a;
    t->colw[g_dragCell] = b;
    Relayout();
}

static void RunButton(int id)
{
    switch (id)
    {
    case B_NEW: DoNew(); break;
    case B_OPEN:
        g_promptId = B_OPEN;
        g_promptTitle = "打开 QROF";
        g_promptHint = "输入路径：.qrof 打开，.docx 导入（默认目录 ~/文档）";
        if (g_path[0]) snprintf(g_promptBuf, sizeof(g_promptBuf), "%s", g_path);
        else DefaultPath(g_promptBuf, sizeof(g_promptBuf));
        g_promptLen = (int)strlen(g_promptBuf);
        break;
    case B_SAVE:
        g_promptId = B_SAVE;
        g_promptTitle = "保存为 QROF";
        g_promptHint = "输入保存路径，没写扩展名会自动补 .qrof";
        if (g_path[0]) snprintf(g_promptBuf, sizeof(g_promptBuf), "%s", g_path);
        else DefaultPath(g_promptBuf, sizeof(g_promptBuf));
        g_promptLen = (int)strlen(g_promptBuf);
        break;
    case B_TXT:
        g_promptId = B_TXT;
        g_promptTitle = "导出纯文本";
        g_promptHint = "输入 .txt 路径，表格按制表符分列";
        {
            char d[512];
            DefaultPath(d, sizeof(d));
            char *dot = strrchr(d, '.');
            if (dot) *dot = 0;
            snprintf(g_promptBuf, sizeof(g_promptBuf), "%s.txt", d);
        }
        g_promptLen = (int)strlen(g_promptBuf);
        break;
    case B_IMG:
        g_promptId = B_IMG;
        g_promptTitle = "插入图片";
        g_promptHint = "输入图片路径，支持 PNG / JPEG / BMP";
        snprintf(g_promptBuf, sizeof(g_promptBuf), "%s", "");
        g_promptLen = 0;
        break;
    case B_TBL:
        g_promptId = B_TBL;
        g_promptTitle = "插入表格";
        g_promptHint = "行数 × 列数，例如 3x4（列最多 16）";
        snprintf(g_promptBuf, sizeof(g_promptBuf), "3x3");
        g_promptLen = 3;
        break;
    case B_HDR: DoHeaderFooter(1); break;
    case B_FTR: DoHeaderFooter(0); break;
    case B_UNDO: UndoPop(); Relayout(); break;
    case B_REDO: RedoPop(); Relayout(); break;
    case B_BOLD: FmtToggleBold(); Relayout(); break;
    case B_UNDER: FmtToggleUnder(); Relayout(); break;
    case B_SZDN: FmtSize(-1); Relayout(); break;
    case B_SZUP: FmtSize(1); Relayout(); break;
    case B_LEFT: FmtAlign(0); Relayout(); break;
    case B_CENTER: FmtAlign(1); Relayout(); break;
    case B_RIGHT: FmtAlign(2); Relayout(); break;
    case B_LINE: FmtLine(); Relayout(); break;
    case B_INDENT: FmtIndent(); Relayout(); break;
    case B_ZOUT: if (g_scale > 0.5) g_scale -= 0.1; Relayout(); break;
    case B_ZIN: if (g_scale < 3.0) g_scale += 0.1; Relayout(); break;
    case B_Z100: g_scale = 1.0; Relayout(); break;

    case B_PAGE:
        g_promptId = B_PAGE;
        g_promptTitle = "页面设置";
        g_promptHint = "纸型 + 上下左右边距：A4 96 96 96 96，或 Letter 96 96 96 96";
        snprintf(g_promptBuf, sizeof(g_promptBuf), "%s %d %d %d %d",
                 g_doc.pw == 816 ? "Letter" : "A4", g_doc.mt, g_doc.mr, g_doc.mb, g_doc.ml);
        g_promptLen = (int)strlen(g_promptBuf);
        break;
    case B_SPACE:
        g_promptId = B_SPACE;
        g_promptTitle = "段前段后距";
        g_promptHint = "两个数字（磅）：段前 段后，例如 6 12";
        {
            QPara *p0 = &g_doc.paras[0];
            int sb = g_doc.npar ? p0->sb : 0, sa = g_doc.npar ? p0->sa : 0;
            snprintf(g_promptBuf, sizeof(g_promptBuf), "%d %d", sb, sa);
        }
        g_promptLen = (int)strlen(g_promptBuf);
        break;
    case B_LIST:
    case B_NUM:
    {
        int par, off;
        QDocLocate(&g_doc, g_doc.pos, &par, &off);
        int kind = id == B_LIST ? 1 : 2;
        int a = g_doc.pos, b = g_doc.anchor;
        if (a > b) { int t = a; a = b; b = t; }
        if (a == b)
        {
            if (par < 0 || par >= g_doc.npar) break;
            if (g_doc.paras[par].list == kind) kind = 0;   /* 再按一次取消 */
            a = QDocOffset(&g_doc, par, 0);
            b = a + g_doc.paras[par].len;
        }
        QDocSetList(&g_doc, a, b, kind);
        Relayout();
        Say(id == B_LIST ? "已设为项目符号（再按一次取消）" : "已设为编号（再按一次取消）");
        break;
    }
    case B_FIND:
        g_promptId = B_FIND;
        g_promptTitle = "查找";
        g_promptHint = "输入要找的文字；再按「查找」就是找下一处";
        g_promptLen = W2U(g_find, g_promptBuf, (int)sizeof(g_promptBuf));
        break;
    case B_REPL:
        g_promptId = B_REPL;
        if (g_findLen > 0)
        {
            g_replStage = 1;
            g_promptTitle = "替换为";
            g_promptHint = "输入替换成的文字，回车替换当前一处";
            g_promptLen = W2U(g_replNew, g_promptBuf, (int)sizeof(g_promptBuf));
        }
        else
        {
            g_replStage = 0;
            g_promptTitle = "替换：先输入要找的文字";
            g_promptHint = "回车下一步再输入替换成的文字";
            g_promptLen = 0;
            g_promptBuf[0] = 0;
        }
        break;
    case B_COPY: ClipSet(); break;
    case B_CUT:
        ClipSet();
        if (g_doc.pos != g_doc.anchor)
        {
            UndoPush();
            QDocDeleteSel(&g_doc);
            Relayout();
            ScrollToCaret();
            Say("已剪切");
        }
        break;
    case B_PASTE: ClipPaste(); break;
    case B_PDF: DoExportPdf(); break;
    case B_PRINT: DoPrint(); break;
    case B_MERGE: DoMerge(2, 1); break;
    case B_MERGV: DoMerge(1, 2); break;
    case B_BORDER: DoBorder(); break;
    case B_THEAD: DoTableHeader(); break;
    }
}

/* 提示框确认 */
static void PromptOk(void)
{
    char buf[512];
    snprintf(buf, sizeof(buf), "%s", g_promptBuf);
    int id = g_promptId;
    g_promptId = 0;

    switch (id)
    {
    case B_OPEN: DoOpenPath(buf); break;
    case B_SAVE: DoSavePath(buf); break;
    case B_TXT: DoExportTxt(buf); break;
    case B_IMG:
    {
        wchar_t wp[1024];
        U2W(buf, wp, 1024);
        int w = 0, h = 0;
        if (!QDocImgProbe(wp, &w, &h)) { Say("读不出这张图（PNG 才行）"); break; }
        UndoPush();
        if (QDocInsertImage(&g_doc, wp, w, h) < 0) { Say("图片插不进去"); break; }
        Relayout();
        ScrollToCaret();
        break;
    }
    case B_TBL:
    {
        char *s = buf;
        int rows = (int)strtol(s, &s, 10);
        while (*s && (*s < '0' || *s > '9')) s++;
        int cols = (int)strtol(s, NULL, 10);
        if (rows < 1 || cols < 1) { Say("格式是「行 x 列」，例如 3x4"); break; }
        DoInsertTable(rows, cols);
        break;
    }
    case B_HDR:
    case B_FTR:
    {
        wchar_t wb[256];
        U2W(buf, wb, 256);
        if (id == B_HDR) wcscpy(g_doc.header, wb);
        else wcscpy(g_doc.footer, wb);
        Relayout();
        break;
    }
    case B_PAGE: ApplyPageSetup(buf); break;
    case B_SPACE: ApplySpacing(buf); break;
    case B_FIND:
        g_findLen = U2W(buf, g_find, 128);
        if (g_findLen <= 0) { Say("没输入要找的字"); break; }
        g_doc.pos = 0; g_doc.anchor = 0;
        FindNext();
        break;
    case B_REPL:
        if (g_replStage == 0)
        {
            g_findLen = U2W(buf, g_find, 128);
            if (g_findLen <= 0) { Say("没输入要找的字"); break; }
            g_replStage = 1;
            g_promptId = B_REPL;
            g_promptTitle = "替换为";
            g_promptHint = "输入替换成的文字，回车替换当前一处";
            g_promptBuf[0] = 0;
            g_promptLen = 0;
        }
        else
        {
            g_replNewLen = U2W(buf, g_replNew, 128);
            ReplaceOne();
        }
        break;
    }
}

/* ---------------- 键盘 ---------------- */

static void OnKey(XKeyEvent *ke)
{
    KeySym ks = XLookupKeysym(ke, 0);
    int shift = (ke->state & ShiftMask) != 0;
    int ctrl = (ke->state & ControlMask) != 0;

    if (g_promptId)
    {
        if (ks == XK_Escape) { g_promptId = 0; return; }
        if (ks == XK_Return || ks == XK_KP_Enter) { PromptOk(); return; }
        if (ks == XK_BackSpace)
        {
            if (g_promptLen > 0) g_promptBuf[--g_promptLen] = 0;
            return;
        }
    }

    if (ctrl)
    {
        switch (ks)
        {
        case XK_s: case XK_S:
            g_promptId = B_SAVE;
            g_promptTitle = "保存为 QROF";
            g_promptHint = "输入保存路径，没写扩展名会自动补 .qrof";
            if (g_path[0]) snprintf(g_promptBuf, sizeof(g_promptBuf), "%s", g_path);
            else DefaultPath(g_promptBuf, sizeof(g_promptBuf));
            g_promptLen = (int)strlen(g_promptBuf);
            return;
        case XK_o: case XK_O:
            g_promptId = B_OPEN;
            g_promptTitle = "打开 QROF";
            g_promptHint = "输入文件路径";
            DefaultPath(g_promptBuf, sizeof(g_promptBuf));
            g_promptLen = (int)strlen(g_promptBuf);
            return;
        case XK_n: case XK_N: DoNew(); return;
        case XK_c: case XK_C: ClipSet(); return;
        case XK_x: case XK_X:
            ClipSet();
            if (g_doc.pos != g_doc.anchor)
            {
                UndoPush();
                QDocDeleteSel(&g_doc);
                Relayout();
                ScrollToCaret();
                Say("已剪切");
            }
            return;
        case XK_v: case XK_V: ClipPaste(); return;
        case XK_f: case XK_F:
            g_promptId = B_FIND;
            g_promptTitle = "查找";
            g_promptHint = "输入要找的文字；再按「查找」就是找下一处";
            g_promptLen = W2U(g_find, g_promptBuf, (int)sizeof(g_promptBuf));
            return;
        case XK_h: case XK_H:
            g_promptId = B_REPL;
            if (g_findLen > 0)
            {
                g_replStage = 1;
                g_promptTitle = "替换为";
                g_promptHint = "输入替换成的文字，回车替换当前一处";
                g_promptLen = W2U(g_replNew, g_promptBuf, (int)sizeof(g_promptBuf));
            }
            else
            {
                g_replStage = 0;
                g_promptTitle = "替换：先输入要找的文字";
                g_promptHint = "回车下一步再输入替换成的文字";
                g_promptBuf[0] = 0;
                g_promptLen = 0;
            }
            return;
        case XK_p: case XK_P:
            DoExportPdf();
            return;
        case XK_b: case XK_B: FmtToggleBold(); Relayout(); return;
        case XK_u: case XK_U: FmtToggleUnder(); Relayout(); return;
        case XK_z: case XK_Z: UndoPop(); Relayout(); return;
        case XK_y: case XK_Y: RedoPop(); Relayout(); return;
        case XK_equal: case XK_plus: if (g_scale < 3.0) g_scale += 0.1; Relayout(); return;
        case XK_minus: if (g_scale > 0.5) g_scale -= 0.1; Relayout(); return;
        case XK_0: g_scale = 1.0; Relayout(); return;
        }
    }

    switch (ks)
    {
    case XK_Left:  MoveCaret(-1, shift); return;
    case XK_Right: MoveCaret(1, shift); return;
    case XK_Up:    MoveVertical(-1, shift); return;
    case XK_Down:  MoveVertical(1, shift); return;
    case XK_Home:  HomeEnd(0, ctrl, shift); return;
    case XK_End:   HomeEnd(1, ctrl, shift); return;
    case XK_BackSpace: Backspace(); return;
    case XK_Delete:    DeleteForward(); return;
    case XK_Return: case XK_KP_Enter:
        if (g_doc.pos != g_doc.anchor)
        {
            UndoPush();
            QDocDeleteSel(&g_doc);
        }
        else
        {
            if (CharAtPos(g_doc.pos) == QCELL_CH || (g_doc.pos > 0 && CharAtPos(g_doc.pos - 1) == QCELL_CH))
            {
                /* 格内回车：换到下一格 */
                int par, off;
                QDocLocate(&g_doc, g_doc.pos, &par, &off);
                if (g_doc.paras[par].inTable) { TableCellJump(0); return; }
            }
            UndoPush();
            QDocSplitPara(&g_doc);
        }
        Relayout();
        ScrollToCaret();
        return;
    case XK_Tab:
    {
        int par, off;
        QDocLocate(&g_doc, g_doc.pos, &par, &off);
        if (par >= 0 && par < g_doc.npar && g_doc.paras[par].inTable)
        {
            TableCellJump(shift ? 1 : 0);
            return;
        }
        break;
    }
    case XK_Prior: g_scroll -= g_h - TOOL_H - STATUS_H - 60; if (g_scroll < 0) g_scroll = 0; return;
    case XK_Next:
    {
        g_scroll += g_h - TOOL_H - STATUS_H - 60;
        double docH = RenderDocHeight(&g_L, g_scale);
        int viewH = g_h - TOOL_H - STATUS_H;
        int mx = (int)docH - viewH + 40;
        if (mx < 0) mx = 0;
        if (g_scroll > mx) g_scroll = mx;
        return;
    }
    }

    /* 文字输入 */
    char buf[256];
    KeySym dummy;
    Status st;
    int n = 0;
    if (g_ic) n = Xutf8LookupString(g_ic, ke, buf, sizeof(buf) - 1, &dummy, &st);
    else n = XLookupString(ke, buf, sizeof(buf) - 1, &dummy, NULL);
    if (n <= 0) return;
    buf[n] = 0;
    if (getenv("QDBG"))
    {
        fprintf(stderr, "key ks=%lx n=%d bytes=", (unsigned long)ks, n);
        for (int i = 0; i < n; i++) fprintf(stderr, "%02x ", (unsigned char)buf[i]);
        fprintf(stderr, "\n");
    }

    if (g_promptId)
    {
        for (int i = 0; i < n && g_promptLen < 500; i++)
            if (buf[i] >= 32 || (unsigned char)buf[i] >= 0x80) g_promptBuf[g_promptLen++] = buf[i];
        g_promptBuf[g_promptLen] = 0;
        return;
    }

    wchar_t wbuf[256];
    int wn = MultiByteToWideChar(0, 0, buf, n, NULL, 0);
    if (wn <= 0) return;
    if (wn > 255) wn = 255;
    MultiByteToWideChar(0, 0, buf, n, wbuf, wn);
    for (int i = 0; i < wn; i++)
        if (wbuf[i] < 32) wbuf[i] = L' ';
    InsertText(wbuf, wn);
}

/* ---------------- 主循环 ---------------- */

static void SetupCairo(void)
{
    if (g_surf) { cairo_surface_destroy(g_surf); g_surf = NULL; }
    if (g_cr) { cairo_destroy(g_cr); g_cr = NULL; }
    g_surf = cairo_xlib_surface_create(g_dpy, g_win, DefaultVisual(g_dpy, 0), g_w, g_h);
    g_cr = cairo_create(g_surf);
}

int main(int argc, char **argv)
{
    EnsureHome();
    QDocInit(&g_doc);
    DefaultPath(g_path, sizeof(g_path));
    {
        /* 默认路径给个空名，标题显示"未命名" */
        char *base = strrchr(g_path, '/');
        if (base) { *base = 0; }
        g_doc.pos = g_doc.anchor = 0;
        g_path[0] = 0;
    }

    g_dpy = XOpenDisplay(NULL);
    if (!g_dpy)
    {
        fprintf(stderr, "打不开显示（DISPLAY 没设？）\n");
        return 1;
    }
    int scr = DefaultScreen(g_dpy);
    g_win = XCreateSimpleWindow(g_dpy, RootWindow(g_dpy, scr), 0, 0, g_w, g_h, 0,
                                BlackPixel(g_dpy, scr), WhitePixel(g_dpy, scr));
    XSelectInput(g_dpy, g_win, ExposureMask | KeyPressMask | ButtonPressMask |
                 ButtonReleaseMask | PointerMotionMask | StructureNotifyMask | FocusChangeMask);
    XStoreName(g_dpy, g_win, APP_NAME " " APP_VER);
    XMapWindow(g_dpy, g_win);
    XSetInputFocus(g_dpy, g_win, RevertToParent, CurrentTime);

    /* 中文输入法 */
    XSetLocaleModifiers("");
    g_im = XOpenIM(g_dpy, NULL, NULL, NULL);
    if (g_im)
    {
        g_ic = XCreateIC(g_im, XNInputStyle, XIMPreeditNothing | XIMStatusNothing,
                         XNClientWindow, g_win, XNFocusWindow, g_win, NULL);
    }

    SetupCairo();
    Relayout();

    if (argc > 1) DoOpenPath(argv[1]);

    Atom wmDelete = XInternAtom(g_dpy, "WM_DELETE_WINDOW", False);
    XSetWMProtocols(g_dpy, g_win, &wmDelete, 1);

    A_CLIP = XInternAtom(g_dpy, "CLIPBOARD", False);
    A_TGT  = XInternAtom(g_dpy, "TARGETS", False);
    A_UTF8 = XInternAtom(g_dpy, "UTF8_STRING", False);
    A_TXT  = XInternAtom(g_dpy, "TEXT", False);
    A_PROP = XInternAtom(g_dpy, "QO_CLIP", False);

    int running = 1;
    while (running)
    {
        while (XPending(g_dpy))
        {
            XEvent ev;
            XNextEvent(g_dpy, &ev);
            if (XFilterEvent(&ev, None)) continue;

            switch (ev.type)
            {
            case Expose:
                break;
            case ConfigureNotify:
                g_w = ev.xconfigure.width;
                g_h = ev.xconfigure.height;
                if (g_w < 400) g_w = 400;
                if (g_h < 300) g_h = 300;
                SetupCairo();
                Relayout();
                break;
            case ButtonPress:
                XSetInputFocus(g_dpy, g_win, RevertToParent, CurrentTime);
                if (g_promptId)
                {
                    int bx = (g_w - 560) / 2, by = (g_h - 156) / 2;
                    int bw = 74;
                    if (ev.xbutton.x >= bx + 560 - 20 - bw && ev.xbutton.x <= bx + 560 - 20 &&
                        ev.xbutton.y >= by + 106 && ev.xbutton.y <= by + 106 + 26)
                        PromptOk();
                    else if (ev.xbutton.x < bx || ev.xbutton.x > bx + 560 ||
                             ev.xbutton.y < by || ev.xbutton.y > by + 156)
                        g_promptId = 0;          /* 点框外 = 取消 */
                    continue;
                }
                if (ev.xbutton.y < TOOL_H)
                {
                    for (int i = 0; i < g_nbtn; i++)
                        if (ev.xbutton.x >= g_btn[i].x && ev.xbutton.x < g_btn[i].x + g_btn[i].w &&
                            ev.xbutton.y >= g_btn[i].y && ev.xbutton.y < g_btn[i].y + g_btn[i].h)
                        {
                            if (getenv("QDBG")) fprintf(stderr, "btn id=%d at %d,%d (%d,%d %dx%d)\n", g_btn[i].id, ev.xbutton.x, ev.xbutton.y, g_btn[i].x, g_btn[i].y, g_btn[i].w, g_btn[i].h);
                            RunButton(g_btn[i].id);
                            break;
                        }
                }
                else
                {
                    if (ev.xbutton.button == 4) { g_scroll -= 60; if (g_scroll < 0) g_scroll = 0; }
                    else if (ev.xbutton.button == 5) { g_scroll += 60; Relayout(); }
                    else
                    {
                        if (ColEdgeAt(ev.xbutton.x, ev.xbutton.y)) break;
                        g_drag = 1;
                        HitAt(ev.xbutton.x, ev.xbutton.y, 1);
                    }
                }
                break;
            case MotionNotify:
                if (g_dragPar >= 0) DragCol(ev.xmotion.x);
                else if (g_drag) HitAt(ev.xmotion.x, ev.xmotion.y, 0);
                break;
            case ButtonRelease:
                if (g_dragPar >= 0) { g_dragPar = -1; Say("列宽已调整"); }
                g_drag = 0;
                break;
            case KeyPress:
                OnKey(&ev.xkey);
                break;
            case SelectionRequest:
            {
                XSelectionRequestEvent *rq = &ev.xselectionrequest;
                XSelectionEvent se;
                memset(&se, 0, sizeof(se));
                se.type = SelectionNotify; se.display = rq->display;
                se.requestor = rq->requestor; se.selection = rq->selection;
                se.target = rq->target; se.time = rq->time; se.property = None;
                if (rq->target == A_TGT)
                {
                    Atom list[3];
                    list[0] = A_UTF8; list[1] = A_TXT; list[2] = XA_STRING;
                    XChangeProperty(rq->display, rq->requestor, rq->property, XA_ATOM, 32,
                                    PropModeReplace, (unsigned char *)list, 3);
                    se.property = rq->property;
                }
                else if (rq->target == A_UTF8 || rq->target == A_TXT || rq->target == XA_STRING)
                {
                    XChangeProperty(rq->display, rq->requestor, rq->property, rq->target, 8,
                                    PropModeReplace, (unsigned char *)g_clip, g_clipLen);
                    se.property = rq->property;
                }
                XSendEvent(rq->display, rq->requestor, False, 0, (XEvent *)&se);
                break;
            }
            case SelectionNotify:
                if (ev.xselection.property != None)
                {
                    Atom ty; int fmt; unsigned long ni = 0, af = 0;
                    unsigned char *data = NULL;
                    if (XGetWindowProperty(g_dpy, g_win, A_PROP, 0, 65536, False, AnyPropertyType,
                                           &ty, &fmt, &ni, &af, &data) == Success && data)
                    {
                        PasteUtf8((const char *)data, (int)ni);
                        XFree(data);
                    }
                    XDeleteProperty(g_dpy, g_win, A_PROP);
                }
                else Say("剪贴板里没有文本");
                break;
            case ClientMessage:
                if ((Atom)ev.xclient.data.l[0] == wmDelete) running = 0;
                break;
            }
        }

        DrawAll();

        /* 光标闪烁：500ms 一跳 */
        fd_set fs;
        FD_ZERO(&fs);
        FD_SET(ConnectionNumber(g_dpy), &fs);
        struct timeval tv;
        tv.tv_sec = 0;
        tv.tv_usec = 500000;
        select(ConnectionNumber(g_dpy) + 1, &fs, NULL, NULL, &tv);
        g_caretOn = !g_caretOn;
    }

    LayoutFree(&g_L);
    QDocFree(&g_doc);
    for (int i = 0; i < g_nundo; i++) { QDocFree(g_undo[i]); free(g_undo[i]); }
    for (int i = 0; i < g_nredo; i++) { QDocFree(g_redo[i]); free(g_redo[i]); }
    if (g_ic) XDestroyIC(g_ic);
    if (g_im) XCloseIM(g_im);
    XCloseDisplay(g_dpy);
    return 0;
}
