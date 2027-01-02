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

static void DoSavePath(const char *path0);
#include <sys/select.h>

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/Xatom.h>
#include <X11/keysym.h>
#include <cairo/cairo.h>
#include <cairo/cairo-xlib.h>
#include <cairo/cairo-pdf.h>
#include <pango/pangocairo.h>

/* 4.7：中文字体兜底链。发行版不带 Noto CJK 时不至于整屏方块 */
#define UI_FONT "Noto Sans CJK SC, Source Han Sans SC, Noto Sans SC, WenQuanYi Micro Hei, WenQuanYi Zen Hei, Microsoft YaHei, DejaVu Sans"

#include "qdoc.h"
#include "qstyle.h"
#include "layout.h"
#include "render.h"
#include "qref.h"
#include "oldbin.h"
#include "more.h"
#include "xlsb.h"
#include "qsl.h"
#include "oofile.h"
#include "more27.h"
#include "wps.h"
#include "ofd.h"
#include "md.h"
#include "csv.h"
#include "rtf.h"
#include "pdf.h"
#include "html.h"
#include "json.h"
#include "txt.h"
#include "wpl.h"
#include "cfbw.h"
#include "xlsw.h"
#include "xlsbw.h"
#include "docw.h"
#include "pptw.h"
#include "pptp.h"
#include "pnm.h"
#include "pngenc.h"
#include "ext22.h"

#define APP_NAME "Quiddre Officer"
#define APP_VER  "4.8"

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
    B_MERGE, B_MERGV, B_BORDER, B_THEAD,  /* 合并右、合并下、边框、表头 */
    B_IMGSL, B_IMGSH,                     /* 插图：幻灯片 / 表格格内 */
    B_ITAL, B_SUP, B_SUB, B_COLOR, B_FACE, /* 1.2 字符格式 */
    B_SHEETADD, B_SHEETNEXT, B_NUMFMT,     /* 1.2 表格：新表/切表/数字格式 */
    B_DIANEW, B_DIAOPEN                    /* 2.3 图表：新建 / 打开 */
};

#define TITLE_H   34
#define TABS_H    37
#define RIBBON_H  108
#define TOP_H     (TITLE_H + TABS_H + RIBBON_H)
#define TOOL_H    TOP_H
#define LEFT_W    186
#define RIGHT_W   238
#define STATUS_H  26

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static int CurCell(int *cellOut);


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
static char g_trackLbl[32] = "修订：关";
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
    pango_font_description_set_family(d, UI_FONT);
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
    pango_font_description_set_family(d, UI_FONT);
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

static int CurPt(void) { return g_doc.curSize > 0 ? g_doc.curSize : 12; }
static int CurAlign(void)
{
    int par, off;
    QDocLocate(&g_doc, g_doc.pos, &par, &off);
    if (par >= 0 && par < g_doc.npar) return g_doc.paras[par].align;
    return 0;
}

static int DocPW(void) { return g_doc.pw > 0 ? g_doc.pw : PAGE_W; }
static int DocPH(void) { return g_doc.ph > 0 ? g_doc.ph : PAGE_H; }

static double PageOx(void)
{
    double avail = g_w - LEFT_W - RIGHT_W;
    double ox = LEFT_W + (avail - DocPW() * g_scale) / 2;
    if (ox < LEFT_W + 12) ox = LEFT_W + 12;
    return ox;
}

static double PageOy(int page)
{
    return TOP_H + 22 + page * (DocPH() * g_scale + QPAGE_GAP) - g_scroll;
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

/* 1.2：取光标处扩展格式（斜体/上下标/字体族/颜色） */
static void FmtGetExt(int *ital, int *vert, int *face, unsigned int *color)
{
    int sz, b, u;
    *ital = 0; *vert = 0; *face = 0; *color = 0;
    QDocCharFmtEx(&g_doc, g_doc.pos, &sz, &b, &u, ital, vert, face, color);
}

static void FmtToggleItalic(void)
{
    int it, v, f;
    unsigned int c;
    FmtGetExt(&it, &v, &f, &c);
    ApplyCharSel(3, it ? 0 : 1);
}

static void FmtToggleSup(void)
{
    int it, v, f;
    unsigned int c;
    FmtGetExt(&it, &v, &f, &c);
    ApplyCharSel(4, v == 1 ? 0 : 1);
}

static void FmtToggleSub(void)
{
    int it, v, f;
    unsigned int c;
    FmtGetExt(&it, &v, &f, &c);
    ApplyCharSel(4, v == -1 ? 0 : -1);
}

static void FmtColor(void)
{
    static const unsigned int pal[5] = { 0x000000, 0xC00000, 0x0000C0, 0x007A33, 0xB8860B };
    int it, v, f;
    unsigned int c;
    FmtGetExt(&it, &v, &f, &c);
    int k = 0;
    for (int i = 0; i < 5; i++) if (pal[i] == c) { k = i; break; }
    unsigned int next = pal[(k + 1) % 5];
    int a = g_doc.pos < g_doc.anchor ? g_doc.pos : g_doc.anchor;
    int b = g_doc.pos < g_doc.anchor ? g_doc.anchor : g_doc.pos;
    UndoPush();
    QDocSetCharColor(&g_doc, a, b, next);
    QDocSetCurExt(&g_doc, it, v, f, next);
    char m[64];
    snprintf(m, sizeof(m), "字色：%06X", next);
    Say(m);
}

static void FmtFace(void)
{
    int it, v, f;
    unsigned int c;
    FmtGetExt(&it, &v, &f, &c);
    int next = (f + 1) % 8;
    ApplyCharSel(5, next);
    char m[96];
    snprintf(m, sizeof(m), "字体：%s", QDocFaceName(next));
    Say(m);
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

static int g_pageTab;
static int  FileIsZip(const char *path);
static int  ExtIs(const char *path, const char *ext);
static void SwapExt(char *path, const char *newext);
static int  QrefIsPath(const char *path);
static int  QslIsPath(const char *path);
static void QslOpenPath(const char *path);
static void SlideMode(int on);
static void RunButton(int id);
static void QrefOpenPath(const char *path);
static void SheetMode(int on);
static void ShColName(int c, char *out);
/* 2.3：图表窗口（QRDM），实现在文件末尾的 dia_linux.h 里 */
static int  DiaIsPath(const char *path);
static void DiaOpenPath(const char *path);
static int  DiaWinEvent(XEvent *ev);

static void DoNew(void)
{
    ClearUndo();
    WpsForgetDoc();     /* 2.9.5：新建后另存为 .wpt/.ett/.dpt 按 Word/Excel/PPT 97 写 */
    WpsForgetSheet();
    WpsForgetDeck();
    QDocClear(&g_doc);
    g_doc.pos = g_doc.anchor = 0;
    g_path[0] = 0;
    if (g_pageTab == 1) SheetMode(0);
    else if (g_pageTab == 2) SlideMode(0);
    Relayout();
    g_scroll = 0;
    Say("新建了空文档");
}

static void DoOpenPath(const char *path)
{
    /* 2.9.5：每开一份文件先清掉 WPS 容器记忆，只有真认出 WPS 壳时才重新记住 */
    WpsForgetDoc();
    WpsForgetSheet();
    WpsForgetDeck();

    /* 2.3：QRDM 图表（思维导图 / 流程图）走独立图表窗口，不进文档流 */
    if (DiaIsPath(path)) { DiaOpenPath(path); return; }

    /* .xml 两种都可能：先探内容，Excel 2003 走表格，Word 2003 交给下面的文档分支 */
    if (ExtIs(path, ".xml"))
    {
        wchar_t wx[1024];
        U2W(path, wx, 1024);
        if (XmlProbe(wx) == 2) { QrefOpenPath(path); return; }
    }
    else if (QrefIsPath(path)) { QrefOpenPath(path); return; }
    if (QslIsPath(path)) { QslOpenPath(path); return; }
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
    int isMd = ExtIs(path, ".md") || ExtIs(path, ".markdown");
    int isRtf = ExtIs(path, ".rtf");
    int isPdf = ExtIs(path, ".pdf");
    int isHtml = ExtIs(path, ".html") || ExtIs(path, ".htm");
    int isTxt = ExtIs(path, ".txt");
    int isWpl = ExtIs(path, ".wpl");
    int isOfdFmt = ExtIs(path, ".ofd");
    int isDocBin = ExtIs(path, ".doc");
    int isEml = ExtIs(path, ".eml");      /* 2.2：邮件 */
    int isMsg = ExtIs(path, ".msg");      /* 2.7：Outlook 只读 */
    int isIcs = ExtIs(path, ".ics");      /* 2.7：日历 */
    int isVcf = ExtIs(path, ".vcf") || ExtIs(path, ".vcard");
    int isXps = ExtIs(path, ".xps") || ExtIs(path, ".oxps");
    int isUof = ExtIs(path, ".uof") || ExtIs(path, ".uot") || ExtIs(path, ".uof3") ||
                ExtIs(path, ".uot3") || ExtIs(path, ".uott3") ||
                ExtIs(path, ".uos") || ExtIs(path, ".uos3") ||
                ExtIs(path, ".uop") || ExtIs(path, ".uop3");   /* 2.8：国产 UOF */
    int isSxw = ExtIs(path, ".sxw");      /* 2.2：StarOffice 1.x 文档 */
    int isOoxDoc = isDocx || ExtIs(path, ".docm") || ExtIs(path, ".dotx") || ExtIs(path, ".dotm");
    int isOfdDoc = ExtIs(path, ".odt") || ExtIs(path, ".epub") ||
                   ExtIs(path, ".prc") || ExtIs(path, ".pdb") || ExtIs(path, ".wri") ||
                   ExtIs(path, ".fodt") || ExtIs(path, ".mht") || ExtIs(path, ".mhtml");
    /* 2.0：.xml 要看内容才知道是 Word 2003 还是 Excel 2003 */
    int isXmlDoc = ExtIs(path, ".xml") && XmlProbe(wp) == 1;
    int ok;
    if (isMd) ok = MdLoad(&nd, wp);
    else if (isOoxDoc) ok = QDocxLoad(&nd, wp);
    else if (isRtf) ok = RtfLoad(&nd, wp);
    else if (isPdf) ok = PdfLoad(&nd, wp);
    else if (isHtml) ok = HtmlLoad(&nd, wp);
    else if (isTxt) ok = TxtLoad(&nd, wp);
    else if (isWpl) ok = WplLoad(&nd, wp);
    else if (isEml) ok = EmlLoad2(&nd, wp) ? 1 : EmlLoad(&nd, wp);
    else if (isMsg) ok = MsgLoad(&nd, wp);
    else if (isIcs) ok = IcsLoad(&nd, wp);
    else if (isVcf) ok = VcfLoad(&nd, wp);
    else if (isXps) ok = XpsLoad(&nd, wp);
    else if (isSxw) ok = SxwLoad(&nd, wp);
    else if (isUof) ok = UofLoad(&nd, wp);
    else if (WpsIsDocExt(wp)) ok = WpsDocLoad(&nd, wp);   /* 2.9：WPS 文字，按容器认 */
    else if (isDocBin)
    {
        ok = OldBinLoadDoc(&nd, path);
        if (!ok && FileIsZip(path)) ok = QDocxLoad(&nd, wp);
    }
    else if (isOfdFmt) ok = OfdLoad(&nd, wp);
    else if (isOfdDoc || isXmlDoc) ok = OFDocOpen(&nd, wp);
    else ok = QrofLoad(&nd, wp);
    if (!ok)
    {
        QDocFree(&nd);
        Say(isMd ? "这个 Markdown 读不出来（文件可能是空的）"
                  : (isDocBin ? "这个 .doc 读不出来（只支持 Word 97-2003）"
                  : (isDocx ? "DOCX 读不出来（只支持 .docx）"
                            : (isRtf ? "RTF 读不出来（试过新解析器和旧通道都不行）"
                                     : (isPdf ? "PDF 读不出来（可能是加密 PDF 或扫描件）"
                                              : (isHtml ? "HTML 读不出来（文件可能是空的）"
                                                        : (isTxt ? "文本读不出来（文件可能是空的）"
                                                                 : (isWpl ? "播放列表读不出来（不是 .wpl）"
                                                                          : "打不开这个文件（只认 QROF 3 / QROF 4）"))))))));
        return;
    }
    if (g_pageTab == 1) SheetMode(0);
    else if (g_pageTab == 2) SlideMode(0);
    ClearUndo();                 /* 换了文档，旧的撤销栈作废，否则一按撤销就把刚打开的文件撤成空白 */
    QDocCopy(&g_doc, &nd);
    QDocFree(&nd);
    snprintf(g_path, sizeof(g_path), "%s", path);
    g_doc.pos = g_doc.anchor = 0;
    QDocSyncCaretFmt(&g_doc);
    Relayout();
    g_scroll = 0;
    Say(isDocBin ? "已导入 Word 97-2003（只读，Ctrl+S 另存为 QROF / DOCX）"
              : isOfdFmt ? "已打开 OFD 版式文件，Ctrl+S 另存"
              : isMd ? "已打开 Markdown，Ctrl+S 存回 .md"
              : (isDocx ? "已导入 DOCX，保存时会存成 QROF"
                        : (isRtf ? "已打开 RTF，Ctrl+S 存回 .rtf"
                                 : (isPdf ? "已导入 PDF（重排成可编辑文字），保存时选格式"
                                          : (isHtml ? "已打开 HTML，Ctrl+S 存回 .html"
                                                    : (isTxt ? "已打开纯文本，Ctrl+S 存回 .txt"
                                                             : (isWpl ? "已打开播放列表，Ctrl+S 存回 .wpl"
                                                                      : "已打开")))))));
}

/* 存回原格式前把老文件留一份 .bak，写坏了还能捞回来 */
static void BakUp(const char *path)
{
    char bak[1300];
    snprintf(bak, sizeof(bak), "%s.bak", path);
    FILE *fi = fopen(path, "rb");
    if (!fi) return;
    FILE *fo = fopen(bak, "wb");
    if (!fo) { fclose(fi); return; }
    char buf[8192];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), fi)) > 0) fwrite(buf, 1, n, fo);
    fclose(fi);
    fclose(fo);
}

/* 2.9.5：路径自带扩展名就原样保留，只有完全没扩展名时才补默认后缀 */
static int PathHasDotExt(const char *p)
{
    const char *b = p, *q;
    for (q = p; *q; q++) if (*q == '/' || *q == '\\' || *q == ':') b = q + 1;
    for (q = b; *q; q++) if (*q == '.') return 1;
    return 0;
}

static void DoSavePath2(const char *path0)
{
    char path[1200];
    snprintf(path, sizeof(path), "%s", path0);
    wchar_t wp[1024];
    {
        wchar_t wq[1024];
        U2W(path, wq, 1024);
        if (WpsIsDocExt(wq))   /* 2.9：WPS 文字，容器不变 */
        {
            BakUp(path);
            if (!WpsDocSave(&g_doc, wq))
            {
                Say("这个 .wps 写不回去（私有二进制只读），请另存为 .docx / .qrof");
                return;
            }
            snprintf(g_path, sizeof(g_path), "%s", path);
            Say("已存回 WPS 文字（.wps，容器不变）");
            return;
        }
    }
    if (ExtIs(path, ".sxw"))
    {
        Say("StarOffice 1.x 是只读导入，请另存为 .docx / .qrof");
        return;
    }
    if (ExtIs(path, ".eml"))
    {
        U2W(path, wp, 1024);
        BakUp(path);
        if (!EmlSave2(&g_doc, wp)) { Say("邮件写不进去，看看路径"); return; }
        snprintf(g_path, sizeof(g_path), "%s", path);
        Say("已存回邮件（.eml，RFC 822）");
        return;
    }
    if (ExtIs(path, ".ics"))
    {
        U2W(path, wp, 1024);
        BakUp(path);
        if (!IcsSave(&g_doc, wp)) { Say("日历写不进去（没有日程段落？）"); return; }
        snprintf(g_path, sizeof(g_path), "%s", path);
        Say("已存回日历（.ics，iCalendar 2.0）");
        return;
    }
    if (ExtIs(path, ".vcf") || ExtIs(path, ".vcard"))
    {
        U2W(path, wp, 1024);
        BakUp(path);
        if (!VcfSave(&g_doc, wp)) { Say("名片写不进去（没有姓名段落？）"); return; }
        snprintf(g_path, sizeof(g_path), "%s", path);
        Say("已存回名片（.vcf，vCard 3.0）");
        return;
    }
    if (ExtIs(path, ".msg") || ExtIs(path, ".xps") || ExtIs(path, ".oxps"))
    {
        Say("这个格式是只读的，请另存为 .qrof / .docx / .pdf");
        return;
    }
    if (ExtIs(path, ".doc"))
    {
        BakUp(path);
        if (!DocWrite(&g_doc, path)) { Say("Word 97 写不进去，看看路径"); return; }
        snprintf(g_path, sizeof(g_path), "%s", path);
        Say("已存回 Word 97-2003（.doc）");
        return;
    }
    if (ExtIs(path, ".wri"))
    {
        U2W(path, wp, 1024);
        BakUp(path);
        if (!WriSave(&g_doc, wp)) { Say("Write 写不进去，看看路径"); return; }
        snprintf(g_path, sizeof(g_path), "%s", path);
        Say("已存回 Windows Write（.wri）");
        return;
    }
    if (ExtIs(path, ".prc") || ExtIs(path, ".pdb"))
    {
        U2W(path, wp, 1024);
        BakUp(path);
        if (!PrcSave(&g_doc, wp)) { Say("PalmDoc 写不进去，看看路径"); return; }
        snprintf(g_path, sizeof(g_path), "%s", path);
        Say("已存回 PalmDoc（.prc / .pdb）");
        return;
    }
    if (ExtIs(path, ".pdf"))
    {
        BakUp(path);
        if (!RenderExportPdf(&g_doc, &g_L, path)) { Say("PDF 导出失败，看看路径"); return; }
        snprintf(g_path, sizeof(g_path), "%s", path);
        Say("已按当前版式重新排出 PDF（原文件已备份为 .bak）");
        return;
    }
    if (ExtIs(path, ".md") || ExtIs(path, ".markdown"))
    {
        U2W(path, wp, 1024);
        if (!MdSave(&g_doc, wp)) { Say("Markdown 写不进去，看看路径"); return; }
        snprintf(g_path, sizeof(g_path), "%s", path);
        Say("已存回 Markdown（.md）");
        return;
    }
    if (ExtIs(path, ".rtf"))
    {
        U2W(path, wp, 1024);
        if (!RtfSave(&g_doc, wp)) { Say("RTF 写不进去，看看路径"); return; }
        snprintf(g_path, sizeof(g_path), "%s", path);
        Say("已存回 RTF（.rtf）");
        return;
    }
    if (ExtIs(path, ".html") || ExtIs(path, ".htm"))
    {
        U2W(path, wp, 1024);
        if (!HtmlSave(&g_doc, wp)) { Say("HTML 写不进去，看看路径"); return; }
        snprintf(g_path, sizeof(g_path), "%s", path);
        Say("已存成 HTML（图片与样式都在文件里）");
        return;
    }
    if (ExtIs(path, ".txt"))
    {
        U2W(path, wp, 1024);
        if (!TxtSaveEnc(&g_doc, wp, TXT_UTF8)) { Say("文本写不进去，看看路径"); return; }
        snprintf(g_path, sizeof(g_path), "%s", path);
        Say("已存成纯文本（UTF-8）");
        return;
    }
    if (ExtIs(path, ".ofd"))
    {
        U2W(path, wp, 1024);
        if (!OfdSave(&g_doc, wp)) { Say("OFD 写不进去，看看路径"); return; }
        snprintf(g_path, sizeof(g_path), "%s", path);
        Say("已存成 OFD 版式文件");
        return;
    }
    if (ExtIs(path, ".uof") || ExtIs(path, ".uot") || ExtIs(path, ".uof3") ||
        ExtIs(path, ".uot3") || ExtIs(path, ".uott3"))
    {
        U2W(path, wp, 1024);
        if (!OFDocSave(&g_doc, wp)) { Say("UOF 写不进去，看看文件是不是被占用"); return; }
        snprintf(g_path, sizeof(g_path), "%s", path);
        Say("已存成 UOF 流式文档（原文件已备份为 .bak）");
        return;
    }
    if (ExtIs(path, ".odt") || ExtIs(path, ".epub") || ExtIs(path, ".docx"))
    {
        U2W(path, wp, 1024);
        if (!OFDocSave(&g_doc, wp)) { Say("写入失败，看看文件是不是被占用"); return; }
        snprintf(g_path, sizeof(g_path), "%s", path);
        Say(ExtIs(path, ".odt") ? "已存成 ODT（原文件已备份为 .bak）"
            : (ExtIs(path, ".epub") ? "已存成 EPUB（原文件已备份为 .bak）"
                                    : "已回写 DOCX（原文件已备份为 .bak）"));
        return;
    }
    if (ExtIs(path, ".wpl"))
    {
        U2W(path, wp, 1024);
        if (!WplSave(&g_doc, wp)) { Say("播放列表写不进去，看看路径"); return; }
        snprintf(g_path, sizeof(g_path), "%s", path);
        Say("已存成播放列表（.wpl）");
        return;
    }
    if (!PathHasDotExt(path)) strncat(path, ".qrof", sizeof(path) - strlen(path) - 1);   /* 2.9.5：.wps/.wpt 等已带后缀的不再叠 .qrof */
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

/* ---------- 1.0 外壳：标题条 / 选项卡 / 功能区 / 左栏缩略图 / 右栏属性 ---------- */

enum { TAB_FILE, TAB_HOME, TAB_INS, TAB_TBL, TAB_PAGE, TAB_VIEW, TAB_REVIEW, TAB_N };
static const char *TAB_LABEL[TAB_N] = { "文件", "开始", "插入", "表格", "页面", "视图", "审阅" };
static int g_tab = TAB_HOME;

/* 新按钮 id（和老的 B_* 并存） */
enum {
    X_DOCX = 101, X_SAVEDOC, X_QROF, X_RTF, X_PA4, X_PLT,
    X_MC, X_MW, X_MN, X_BON, X_BOFF, X_BT, X_BR, X_BB, X_BL,
    X_QREF, X_ABOUT,
    X_SH_NEW, X_SH_ADDR, X_SH_ADDC, X_SH_DELR, X_SH_DELC, X_SH_CLR, X_SH_TXT, X_SH_BACK,
    X_SH_SADD, X_SH_SNEXT, X_SH_FMT,      /* 1.2 */
    X_SL_NEW, X_SL_ADD, X_SL_DEL, X_SL_UP, X_SL_DOWN, X_SL_BOX, X_SL_DELBOX, X_SL_BACK,
    X_SL_SZUP, X_SL_SZDN, X_SL_BOLD, X_SL_AL, X_SL_AC, X_SL_AR,
    X_SL_IMG, X_SL_DELIMG, X_SL_FIT, X_SL_BIG, X_SL_SMALL,
    X_SL_RECT, X_SL_ARROW, X_SL_ELLIPSE, X_SL_COLOR,
    X_SH_IMG, X_SH_DELIMG,
    X_SH_SORTA, X_SH_SORTD, X_SH_FILTER, X_SH_FREEZE, X_SH_CHART,  /* 2.4 */
    X_SH_MERGER, X_SH_MERGED, X_SH_UNMERGE,
    X_STY_B, X_STY_H1, X_STY_H2, X_STY_H3, X_TOC_INS, X_TOC_UPD,   /* 3.1 样式与目录 */
    X_CMT_ADD, X_CMT_LST, X_CMT_DEL, X_TRACK, X_REV_ACC, X_REV_REJ   /* 3.2 批注与修订 */
};

struct Rib { int id, tab, x, y, w, h, kind, icon; const char *label; };
static struct Rib g_rib[64]; static int g_nrib;
struct Hot { int id, x, y, w, h; };
static struct Hot g_tabR[TAB_N];
static struct Hot g_thumbR[32]; static int g_nthumb;
static struct Hot g_rbR[24]; static int g_nrb;
static struct Hot g_swR[3];
static int g_rbTab;      /* 0 段落 1 字符 2 页面 */
static int g_pageTab;    /* 0 文档 1 Qref 表格 */
static int g_qrefX, g_qrefY;   /* 旧的 Qref 占位卡按钮位置（0.9.2 起不再用） */

/* Qref 表格 */
static QRef g_sheet;

/* 3.3：修订开关分文档与表格两套 */
/* 3.7：目标格式装不下修订 / 一格多条批注时，存完把话说清，别让人以为存住了 */
static int ReviewAtRisk(void)
{
    if (QRefRevCount(&g_sheet) > 0) return 1;
    int ncm = g_sheet.ncmt > 512 ? 512 : g_sheet.ncmt;
    for (int i = 0; i < ncm; i++)
        if (QRefCmtCountAt(&g_sheet, g_sheet.cmts[i].r, g_sheet.cmts[i].c) > 1) return 1;
    return 0;
}

static int TrackOnL(void) { return g_pageTab == 1 ? QRefTrack(&g_sheet) : g_doc.track; }
static int  g_sheetInit;
static char g_qrefPath[512];
static int  g_shScroll, g_shScrollX;

/* QRSL 幻灯片 */
static QSl  g_deck;
static int  g_deckInit;
static char g_deckPath[512];
static double g_slScale = 1.0;
static int  g_slOx, g_slOy;
struct SlHot { int id, x, y, w, h; };
static struct SlHot g_slRb[8]; static int g_nslRb;
static struct SlHot g_slThumb[QSL_MAXPAGE]; static int g_nslThumb;

/* 图标类型 */
enum {
    I_NEW = 1, I_OPEN, I_SAVE, I_IMPORT, I_DOC, I_EXPORT, I_PDF, I_PRINT,
    I_BOLD, I_UNDER, I_AL, I_AC, I_AR, I_LIST, I_NUM, I_SPACE, I_LINE, I_INDENT,
    I_UNDO, I_REDO, I_FIND, I_COPY, I_CUT, I_PASTE,
    I_TABLE, I_IMAGE, I_HEADER, I_FOOTER, I_MERGE_R, I_MERGE_D, I_BORDER, I_THEAD,
    I_PAPER, I_MARGIN, I_ZIN, I_ZOUT, I_HELP,
    I_ITAL, I_SUP, I_SUB, I_COLOR, I_FACE, I_SHEETADD, I_SHEETNEXT, I_NUMFMT,
    I_SORT, I_FILTER, I_FREEZE, I_CHART,
    I_STY_B, I_STY_H1, I_STY_H2, I_STY_H3, I_TOC,
    I_CMT, I_CMT_LST, I_CMT_DEL, I_TRACK, I_ACC, I_REJ
};

/* 配色 */
#define CL_PAPER 0.988, 0.980, 0.957
#define CL_DESK  0.957, 0.945, 0.918
#define CL_INK   0.106, 0.133, 0.173
#define CL_INK2  0.290, 0.318, 0.357
#define CL_INK3  0.478, 0.502, 0.537
#define CL_BLUE  0.118, 0.227, 0.420
#define CL_LINE  0.863, 0.835, 0.776
#define CL_SOFT  0.929, 0.910, 0.863
#define CL_HOV   0.941, 0.925, 0.878

static void FillR(cairo_t *cr, double x, double y, double w, double h,
                  double r, double g, double b)
{
    cairo_set_source_rgb(cr, r, g, b);
    cairo_rectangle(cr, x, y, w, h);
    cairo_fill(cr);
}

static void HLine(cairo_t *cr, double x, double y, double w,
                  double r, double g, double b)
{
    cairo_set_source_rgb(cr, r, g, b);
    cairo_set_line_width(cr, 1);
    cairo_move_to(cr, x, y + 0.5);
    cairo_line_to(cr, x + w, y + 0.5);
    cairo_stroke(cr);
}

static void RoundR(cairo_t *cr, double x, double y, double w, double h, double rad,
                   double r, double g, double b, int fill)
{
    double rr = rad;
    if (rr > h / 2) rr = h / 2;
    cairo_new_path(cr);
    cairo_arc(cr, x + rr, y + rr, rr, M_PI, 1.5 * M_PI);
    cairo_arc(cr, x + w - rr, y + rr, rr, 1.5 * M_PI, 2 * M_PI);
    cairo_arc(cr, x + w - rr, y + h - rr, rr, 0, 0.5 * M_PI);
    cairo_arc(cr, x + rr, y + h - rr, rr, 0.5 * M_PI, M_PI);
    cairo_close_path(cr);
    cairo_set_source_rgb(cr, r, g, b);
    if (fill) cairo_fill(cr); else { cairo_set_line_width(cr, 1); cairo_stroke(cr); }
}

/* 在 (x,y,w,h) 里居中放一行字 */
static void MidText(cairo_t *cr, double x, double y, double w, double h,
                    int px, int bold, const char *s, double r, double g, double b)
{
    int tw = UiTextW(cr, px, bold, s);
    cairo_set_source_rgb(cr, r, g, b);
    UiText(cr, x + (w - tw) / 2, y + (h - px * 1.34) / 2, px, bold, s);
}

/* 图标：一律用矢量线条画，15×15 的格子里 */
static void DrawIco(cairo_t *cr, int ico, double x, double y, double s,
                    double r, double g, double b)
{
    cairo_set_source_rgb(cr, r, g, b);
    cairo_set_line_width(cr, s / 8.0);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    double u = s / 15.0;

    switch (ico)
    {
    case I_NEW:
    case I_DOC:
        cairo_rectangle(cr, x + 3 * u, y + 1 * u, 9 * u, 13 * u);
        cairo_stroke(cr);
        cairo_move_to(cr, x + 5.4 * u, y + 5 * u); cairo_line_to(cr, x + 9.6 * u, y + 5 * u);
        cairo_move_to(cr, x + 5.4 * u, y + 8 * u); cairo_line_to(cr, x + 9.6 * u, y + 8 * u);
        cairo_move_to(cr, x + 5.4 * u, y + 11 * u); cairo_line_to(cr, x + 8.4 * u, y + 11 * u);
        cairo_stroke(cr);
        break;
    case I_OPEN:
        cairo_move_to(cr, x + 2 * u, y + 4 * u);
        cairo_line_to(cr, x + 6.4 * u, y + 4 * u);
        cairo_line_to(cr, x + 7.6 * u, y + 6 * u);
        cairo_line_to(cr, x + 13 * u, y + 6 * u);
        cairo_line_to(cr, x + 11.4 * u, y + 12 * u);
        cairo_line_to(cr, x + 2 * u, y + 12 * u);
        cairo_close_path(cr);
        cairo_stroke(cr);
        break;
    case I_SAVE:
        cairo_rectangle(cr, x + 2.5 * u, y + 2.5 * u, 10 * u, 10 * u);
        cairo_stroke(cr);
        cairo_rectangle(cr, x + 5 * u, y + 2.5 * u, 5 * u, 3.6 * u);
        cairo_stroke(cr);
        cairo_rectangle(cr, x + 4.6 * u, y + 8 * u, 5.8 * u, 4.5 * u);
        cairo_stroke(cr);
        break;
    case I_IMPORT:
        cairo_move_to(cr, x + 7.5 * u, y + 2 * u); cairo_line_to(cr, x + 7.5 * u, y + 9 * u);
        cairo_move_to(cr, x + 4.6 * u, y + 6 * u); cairo_line_to(cr, x + 7.5 * u, y + 9 * u);
        cairo_line_to(cr, x + 10.4 * u, y + 6 * u);
        cairo_stroke(cr);
        cairo_move_to(cr, x + 3 * u, y + 12 * u); cairo_line_to(cr, x + 12 * u, y + 12 * u);
        cairo_stroke(cr);
        break;
    case I_EXPORT:
        cairo_move_to(cr, x + 7.5 * u, y + 9.4 * u); cairo_line_to(cr, x + 7.5 * u, y + 2 * u);
        cairo_move_to(cr, x + 4.6 * u, y + 5 * u); cairo_line_to(cr, x + 7.5 * u, y + 2 * u);
        cairo_line_to(cr, x + 10.4 * u, y + 5 * u);
        cairo_stroke(cr);
        cairo_move_to(cr, x + 3 * u, y + 12 * u); cairo_line_to(cr, x + 12 * u, y + 12 * u);
        cairo_stroke(cr);
        break;
    case I_PDF:
        cairo_rectangle(cr, x + 2.6 * u, y + 1.6 * u, 9.8 * u, 12 * u);
        cairo_move_to(cr, x + 4.6 * u, y + 5.4 * u); cairo_line_to(cr, x + 10.4 * u, y + 5.4 * u);
        cairo_stroke(cr);
        MidText(cr, x + 2.6 * u, y + 7.4 * u, 9.8 * u, 6 * u, (int)(s * 0.42), 1, "PDF",
                r, g, b);
        break;
    case I_PRINT:
        cairo_rectangle(cr, x + 4 * u, y + 1.8 * u, 7 * u, 4 * u);
        cairo_stroke(cr);
        cairo_rectangle(cr, x + 2 * u, y + 6 * u, 11 * u, 5 * u);
        cairo_stroke(cr);
        cairo_rectangle(cr, x + 4.6 * u, y + 9.4 * u, 6 * u, 4.2 * u);
        cairo_stroke(cr);
        break;
    case I_BOLD:
        MidText(cr, x, y, s, s, (int)(s * 0.95), 1, "B", r, g, b);
        break;
    case I_ITAL:
        MidText(cr, x, y, s, s, (int)(s * 0.95), 0, "I", r, g, b);
        cairo_move_to(cr, x + s * 0.34, y + s * 0.10);
        cairo_line_to(cr, x + s * 0.30, y + s * 0.62);
        cairo_line_to(cr, x + s * 0.64, y + s * 0.62);
        cairo_stroke(cr);
        break;
    case I_SUP:
        MidText(cr, x - s * 0.10, y + s * 0.18, s, s, (int)(s * 0.62), 0, "x", r, g, b);
        MidText(cr, x + s * 0.42, y - s * 0.16, s * 0.6, s * 0.6, (int)(s * 0.42), 1, "2", r, g, b);
        break;
    case I_SUB:
        MidText(cr, x - s * 0.10, y - s * 0.02, s, s, (int)(s * 0.62), 0, "x", r, g, b);
        MidText(cr, x + s * 0.42, y + s * 0.26, s * 0.6, s * 0.6, (int)(s * 0.42), 1, "2", r, g, b);
        break;
    case I_COLOR:
        cairo_set_source_rgb(cr, 0.75, 0.0, 0.0);
        cairo_arc(cr, x + s * 0.36, y + s * 0.36, s * 0.20, 0, 6.2832);
        cairo_fill(cr);
        cairo_set_source_rgb(cr, 0.0, 0.25, 0.75);
        cairo_arc(cr, x + s * 0.56, y + s * 0.56, s * 0.20, 0, 6.2832);
        cairo_fill(cr);
        cairo_set_source_rgb(cr, 0.0, 0.55, 0.20);
        cairo_arc(cr, x + s * 0.32, y + s * 0.66, s * 0.16, 0, 6.2832);
        cairo_fill(cr);
        break;
    case I_FACE:
        MidText(cr, x, y, s, s, (int)(s * 0.80), 1, "A", r, g, b);
        break;
    case I_SHEETADD:
        cairo_rectangle(cr, x + 2 * u, y + 2 * u, 9 * u, 11 * u);
        cairo_stroke(cr);
        cairo_move_to(cr, x + 8.5 * u, y + 6 * u);
        cairo_line_to(cr, x + 13.5 * u, y + 6 * u);
        cairo_move_to(cr, x + 11 * u, y + 3.5 * u);
        cairo_line_to(cr, x + 11 * u, y + 8.5 * u);
        cairo_stroke(cr);
        break;
    case I_SHEETNEXT:
        cairo_rectangle(cr, x + 1.6 * u, y + 2 * u, 9 * u, 11 * u);
        cairo_stroke(cr);
        cairo_rectangle(cr, x + 4.6 * u, y + 2 * u, 9 * u, 11 * u);
        cairo_stroke(cr);
        break;
    case I_NUMFMT:
        MidText(cr, x, y, s, s, (int)(s * 0.70), 0, "0.0", r, g, b);
        break;
    case I_UNDER:
        MidText(cr, x, y - s * 0.08, s, s, (int)(s * 0.95), 0, "U", r, g, b);
        cairo_move_to(cr, x + s * 0.22, y + s * 0.92);
        cairo_line_to(cr, x + s * 0.78, y + s * 0.92);
        cairo_stroke(cr);
        break;
    case I_AL:
    case I_AC:
    case I_AR:
    {
        double xs[4] = { 2.5, 2.5, 2.5, 2.5 };
        double xe[4] = { 12.5, 12.5, 12.5, 12.5 };
        if (ico == I_AC) { xs[1] = 4.5; xe[1] = 10.5; xs[3] = 4.5; xe[3] = 10.5; }
        if (ico == I_AR) { xs[1] = 4.5; xs[3] = 4.5; }
        for (int i = 0; i < 4; i++)
        {
            double yy = y + (3.2 + i * 2.7) * u;
            cairo_move_to(cr, x + xs[i] * u, yy);
            cairo_line_to(cr, x + xe[i] * u, yy);
        }
        cairo_stroke(cr);
        break;
    }
    case I_LIST:
        for (int i = 0; i < 3; i++)
        {
            double yy = y + (4 + i * 3.4) * u;
            cairo_arc(cr, x + 3.4 * u, yy, 1.05 * u, 0, 2 * M_PI);
            cairo_fill(cr);
            cairo_move_to(cr, x + 6.4 * u, yy);
            cairo_line_to(cr, x + 12.4 * u, yy);
        }
        cairo_stroke(cr);
        break;
    case I_NUM:
        MidText(cr, x, y + 1.2 * u, 4.2 * u, 4 * u, (int)(s * 0.42), 0, "1", r, g, b);
        MidText(cr, x, y + 5.6 * u, 4.2 * u, 4 * u, (int)(s * 0.42), 0, "2", r, g, b);
        MidText(cr, x, y + 10.0 * u, 4.2 * u, 4 * u, (int)(s * 0.42), 0, "3", r, g, b);
        cairo_move_to(cr, x + 6.4 * u, y + 3.2 * u); cairo_line_to(cr, x + 12.4 * u, y + 3.2 * u);
        cairo_move_to(cr, x + 6.4 * u, y + 7.6 * u); cairo_line_to(cr, x + 12.4 * u, y + 7.6 * u);
        cairo_move_to(cr, x + 6.4 * u, y + 12 * u);  cairo_line_to(cr, x + 12.4 * u, y + 12 * u);
        cairo_stroke(cr);
        break;
    case I_SPACE:
        cairo_move_to(cr, x + 7.5 * u, y + 2 * u); cairo_line_to(cr, x + 7.5 * u, y + 12.8 * u);
        cairo_move_to(cr, x + 7.5 * u, y + 2 * u); cairo_line_to(cr, x + 4.8 * u, y + 4.6 * u);
        cairo_move_to(cr, x + 7.5 * u, y + 2 * u); cairo_line_to(cr, x + 10.2 * u, y + 4.6 * u);
        cairo_move_to(cr, x + 7.5 * u, y + 12.8 * u); cairo_line_to(cr, x + 4.8 * u, y + 10.4 * u);
        cairo_move_to(cr, x + 7.5 * u, y + 12.8 * u); cairo_line_to(cr, x + 10.2 * u, y + 10.4 * u);
        cairo_stroke(cr);
        break;
    case I_LINE:
        for (int i = 0; i < 4; i++)
        {
            double yy = y + (3 + i * 3) * u;
            cairo_move_to(cr, x + 2.5 * u, yy);
            cairo_line_to(cr, x + 12.5 * u, yy);
        }
        cairo_stroke(cr);
        break;
    case I_INDENT:
        cairo_move_to(cr, x + 2.5 * u, y + 3 * u); cairo_line_to(cr, x + 12.5 * u, y + 3 * u);
        cairo_move_to(cr, x + 6.5 * u, y + 7.5 * u); cairo_line_to(cr, x + 12.5 * u, y + 7.5 * u);
        cairo_move_to(cr, x + 6.5 * u, y + 12 * u); cairo_line_to(cr, x + 12.5 * u, y + 12 * u);
        cairo_move_to(cr, x + 2.6 * u, y + 6 * u); cairo_line_to(cr, x + 5.2 * u, y + 7.5 * u);
        cairo_line_to(cr, x + 2.6 * u, y + 9 * u);
        cairo_stroke(cr);
        break;
    case I_UNDO:
    case I_REDO:
    {
        if (ico == I_REDO) { cairo_save(cr); cairo_translate(cr, x + s, y); cairo_scale(cr, -1, 1); }
        cairo_move_to(cr, x + 2.4 * u, y + 6.4 * u);
        cairo_line_to(cr, x + 2.4 * u, y + 3.2 * u);
        cairo_move_to(cr, x + 2.4 * u, y + 6.4 * u);
        cairo_line_to(cr, x + 5.6 * u, y + 6.4 * u);
        cairo_stroke(cr);
        cairo_arc(cr, x + 8.2 * u, y + 8.6 * u, 4.2 * u, M_PI * 1.12, M_PI * 0.42);
        cairo_stroke(cr);
        if (ico == I_REDO) cairo_restore(cr);
        break;
    }
    case I_FIND:
        cairo_arc(cr, x + 6.6 * u, y + 6.4 * u, 4.2 * u, 0, 2 * M_PI);
        cairo_stroke(cr);
        cairo_move_to(cr, x + 9.8 * u, y + 9.8 * u);
        cairo_line_to(cr, x + 13 * u, y + 13 * u);
        cairo_stroke(cr);
        break;
    case I_COPY:
        cairo_rectangle(cr, x + 2.4 * u, y + 2.4 * u, 7.4 * u, 9 * u);
        cairo_stroke(cr);
        cairo_rectangle(cr, x + 5.4 * u, y + 5.4 * u, 7.4 * u, 9 * u);
        cairo_stroke(cr);
        break;
    case I_CUT:
        cairo_arc(cr, x + 4.4 * u, y + 11 * u, 2.1 * u, 0, 2 * M_PI);
        cairo_stroke(cr);
        cairo_arc(cr, x + 10.6 * u, y + 11 * u, 2.1 * u, 0, 2 * M_PI);
        cairo_stroke(cr);
        cairo_move_to(cr, x + 5.6 * u, y + 9.2 * u); cairo_line_to(cr, x + 10 * u, y + 2.4 * u);
        cairo_move_to(cr, x + 9.4 * u, y + 9.2 * u); cairo_line_to(cr, x + 5 * u, y + 2.4 * u);
        cairo_stroke(cr);
        break;
    case I_PASTE:
        cairo_rectangle(cr, x + 3 * u, y + 3 * u, 9 * u, 10.4 * u);
        cairo_stroke(cr);
        cairo_rectangle(cr, x + 5.4 * u, y + 1.4 * u, 4.2 * u, 3 * u);
        cairo_stroke(cr);
        break;
    case I_TABLE:
        cairo_rectangle(cr, x + 2 * u, y + 3 * u, 11 * u, 9 * u);
        cairo_stroke(cr);
        cairo_move_to(cr, x + 2 * u, y + 6 * u); cairo_line_to(cr, x + 13 * u, y + 6 * u);
        cairo_move_to(cr, x + 2 * u, y + 9 * u); cairo_line_to(cr, x + 13 * u, y + 9 * u);
        cairo_move_to(cr, x + 6 * u, y + 3 * u); cairo_line_to(cr, x + 6 * u, y + 12 * u);
        cairo_move_to(cr, x + 10 * u, y + 3 * u); cairo_line_to(cr, x + 10 * u, y + 12 * u);
        cairo_stroke(cr);
        break;
    case I_IMAGE:
        cairo_rectangle(cr, x + 2 * u, y + 3 * u, 11 * u, 9 * u);
        cairo_stroke(cr);
        cairo_arc(cr, x + 5.4 * u, y + 5.8 * u, 1.1 * u, 0, 2 * M_PI);
        cairo_fill(cr);
        cairo_move_to(cr, x + 3.2 * u, y + 11 * u);
        cairo_line_to(cr, x + 7 * u, y + 7.4 * u);
        cairo_line_to(cr, x + 9.6 * u, y + 9.6 * u);
        cairo_line_to(cr, x + 11.2 * u, y + 8.2 * u);
        cairo_line_to(cr, x + 12.8 * u, y + 11 * u);
        cairo_stroke(cr);
        break;
    case I_HEADER:
    case I_FOOTER:
        cairo_rectangle(cr, x + 2.4 * u, y + 5 * u, 10.2 * u, 8 * u);
        cairo_stroke(cr);
        if (ico == I_HEADER) FillR(cr, x + 2.4 * u, y + 2 * u, 10.2 * u, 2 * u, r, g, b);
        else                 FillR(cr, x + 2.4 * u, y + 13.4 * u, 10.2 * u, 2 * u, r, g, b);
        break;
    case I_MERGE_R:
    case I_MERGE_D:
        cairo_rectangle(cr, x + 2 * u, y + 3 * u, 5.4 * u, 9 * u);
        cairo_stroke(cr);
        cairo_rectangle(cr, x + 7.4 * u, y + 3 * u, 5.4 * u, 9 * u);
        cairo_stroke(cr);
        if (ico == I_MERGE_R)
        {
            cairo_move_to(cr, x + 5.4 * u, y + 7.5 * u); cairo_line_to(cr, x + 9.6 * u, y + 7.5 * u);
            cairo_move_to(cr, x + 8.4 * u, y + 6.2 * u); cairo_line_to(cr, x + 9.6 * u, y + 7.5 * u);
            cairo_line_to(cr, x + 8.4 * u, y + 8.8 * u);
        }
        else
        {
            cairo_move_to(cr, x + 7.5 * u, y + 5.4 * u); cairo_line_to(cr, x + 7.5 * u, y + 9.6 * u);
            cairo_move_to(cr, x + 6.2 * u, y + 8.4 * u); cairo_line_to(cr, x + 7.5 * u, y + 9.6 * u);
            cairo_line_to(cr, x + 8.8 * u, y + 8.4 * u);
        }
        cairo_stroke(cr);
        break;
    case I_BORDER:
        cairo_rectangle(cr, x + 2.4 * u, y + 2.4 * u, 10.2 * u, 10.2 * u);
        cairo_stroke(cr);
        break;
    case I_THEAD:
        cairo_rectangle(cr, x + 2.4 * u, y + 3.4 * u, 10.2 * u, 8.2 * u);
        cairo_stroke(cr);
        FillR(cr, x + 2.4 * u, y + 3.4 * u, 10.2 * u, 2.4 * u, r, g, b);
        break;
    case I_SORT:
        /* 三根递减的横条 */
        for (int i = 0; i < 3; i++)
        {
            double w = (10.4 - i * 2.6) * u;
            cairo_rectangle(cr, x + 2.4 * u, y + 3.0 * u + i * 3.4 * u, w, 1.9 * u);
            cairo_stroke(cr);
        }
        break;
    case I_FILTER:
        /* 漏斗 */
        cairo_move_to(cr, x + 2.6 * u, y + 2.6 * u);
        cairo_line_to(cr, x + 12.4 * u, y + 2.6 * u);
        cairo_line_to(cr, x + 8.6 * u, y + 7.6 * u);
        cairo_line_to(cr, x + 8.6 * u, y + 12.4 * u);
        cairo_line_to(cr, x + 6.6 * u, y + 11.0 * u);
        cairo_line_to(cr, x + 6.6 * u, y + 7.6 * u);
        cairo_line_to(cr, x + 2.6 * u, y + 2.6 * u);
        cairo_stroke(cr);
        break;
    case I_FREEZE:
        /* 左上十字冻结线 */
        cairo_rectangle(cr, x + 2.4 * u, y + 2.4 * u, 10.2 * u, 10.2 * u);
        cairo_stroke(cr);
        cairo_move_to(cr, x + 2.4 * u, y + 6.4 * u);
        cairo_line_to(cr, x + 12.6 * u, y + 6.4 * u);
        cairo_move_to(cr, x + 6.4 * u, y + 2.4 * u);
        cairo_line_to(cr, x + 6.4 * u, y + 12.6 * u);
        cairo_stroke(cr);
        break;
    case I_CHART:
        /* 三根柱子 */
        cairo_rectangle(cr, x + 2.8 * u, y + 7.4 * u, 2.6 * u, 5.0 * u);
        cairo_stroke(cr);
        cairo_rectangle(cr, x + 6.6 * u, y + 4.4 * u, 2.6 * u, 8.0 * u);
        cairo_stroke(cr);
        cairo_rectangle(cr, x + 10.4 * u, y + 2.8 * u, 2.6 * u, 9.6 * u);
        cairo_stroke(cr);
        break;
    case I_STY_B:
        cairo_move_to(cr, x + 2.6 * u, y + 4.0 * u); cairo_line_to(cr, x + 13.4 * u, y + 4.0 * u);
        cairo_move_to(cr, x + 2.6 * u, y + 8.0 * u); cairo_line_to(cr, x + 13.4 * u, y + 8.0 * u);
        cairo_move_to(cr, x + 2.6 * u, y + 12.0 * u); cairo_line_to(cr, x + 10.0 * u, y + 12.0 * u);
        cairo_stroke(cr);
        break;
    case I_STY_H1:
        cairo_move_to(cr, x + 2.6 * u, y + 3.2 * u); cairo_line_to(cr, x + 13.4 * u, y + 3.2 * u);
        cairo_move_to(cr, x + 2.6 * u, y + 5.6 * u); cairo_line_to(cr, x + 13.4 * u, y + 5.6 * u);
        cairo_move_to(cr, x + 2.6 * u, y + 9.0 * u); cairo_line_to(cr, x + 13.4 * u, y + 9.0 * u);
        cairo_move_to(cr, x + 2.6 * u, y + 12.6 * u); cairo_line_to(cr, x + 9.0 * u, y + 12.6 * u);
        cairo_stroke(cr);
        break;
    case I_STY_H2:
        cairo_move_to(cr, x + 4.0 * u, y + 3.2 * u); cairo_line_to(cr, x + 12.0 * u, y + 3.2 * u);
        cairo_move_to(cr, x + 4.0 * u, y + 5.6 * u); cairo_line_to(cr, x + 12.0 * u, y + 5.6 * u);
        cairo_move_to(cr, x + 4.0 * u, y + 9.0 * u); cairo_line_to(cr, x + 12.0 * u, y + 9.0 * u);
        cairo_move_to(cr, x + 4.0 * u, y + 12.6 * u); cairo_line_to(cr, x + 8.6 * u, y + 12.6 * u);
        cairo_stroke(cr);
        break;
    case I_STY_H3:
        cairo_move_to(cr, x + 5.2 * u, y + 3.2 * u); cairo_line_to(cr, x + 10.8 * u, y + 3.2 * u);
        cairo_move_to(cr, x + 5.2 * u, y + 5.6 * u); cairo_line_to(cr, x + 10.8 * u, y + 5.6 * u);
        cairo_move_to(cr, x + 5.2 * u, y + 9.0 * u); cairo_line_to(cr, x + 10.8 * u, y + 9.0 * u);
        cairo_move_to(cr, x + 5.2 * u, y + 12.6 * u); cairo_line_to(cr, x + 8.2 * u, y + 12.6 * u);
        cairo_stroke(cr);
        break;
    case I_TOC:
        cairo_move_to(cr, x + 2.6 * u, y + 4.0 * u); cairo_line_to(cr, x + 8.0 * u, y + 4.0 * u);
        cairo_move_to(cr, x + 10.4 * u, y + 4.0 * u); cairo_line_to(cr, x + 13.4 * u, y + 4.0 * u);
        cairo_move_to(cr, x + 2.6 * u, y + 8.0 * u); cairo_line_to(cr, x + 8.6 * u, y + 8.0 * u);
        cairo_move_to(cr, x + 10.4 * u, y + 8.0 * u); cairo_line_to(cr, x + 13.4 * u, y + 8.0 * u);
        cairo_move_to(cr, x + 2.6 * u, y + 12.0 * u); cairo_line_to(cr, x + 7.6 * u, y + 12.0 * u);
        cairo_move_to(cr, x + 10.4 * u, y + 12.0 * u); cairo_line_to(cr, x + 13.4 * u, y + 12.0 * u);
        cairo_stroke(cr);
        break;
    case I_CMT:
        cairo_rectangle(cr, x + 2.6 * u, y + 2.8 * u, 8.6 * u, 7.4 * u);
        cairo_stroke(cr);
        cairo_move_to(cr, x + 4.0 * u, y + 4.4 * u); cairo_line_to(cr, x + 10.0 * u, y + 4.4 * u);
        cairo_move_to(cr, x + 4.0 * u, y + 7.2 * u); cairo_line_to(cr, x + 10.0 * u, y + 7.2 * u);
        cairo_stroke(cr);
        break;
    case I_CMT_LST:
        cairo_move_to(cr, x + 2.6 * u, y + 3.2 * u); cairo_line_to(cr, x + 9.0 * u, y + 3.2 * u);
        cairo_move_to(cr, x + 2.6 * u, y + 7.0 * u); cairo_line_to(cr, x + 9.0 * u, y + 7.0 * u);
        cairo_move_to(cr, x + 2.6 * u, y + 10.8 * u); cairo_line_to(cr, x + 9.0 * u, y + 10.8 * u);
        cairo_move_to(cr, x + 11.4 * u, y + 3.2 * u); cairo_line_to(cr, x + 12.6 * u, y + 3.2 * u);
        cairo_move_to(cr, x + 11.4 * u, y + 7.0 * u); cairo_line_to(cr, x + 12.6 * u, y + 7.0 * u);
        cairo_move_to(cr, x + 11.4 * u, y + 10.8 * u); cairo_line_to(cr, x + 12.6 * u, y + 10.8 * u);
        cairo_stroke(cr);
        break;
    case I_CMT_DEL:
        cairo_rectangle(cr, x + 2.6 * u, y + 2.8 * u, 8.6 * u, 7.4 * u);
        cairo_stroke(cr);
        cairo_move_to(cr, x + 4.6 * u, y + 4.8 * u); cairo_line_to(cr, x + 9.2 * u, y + 8.2 * u);
        cairo_move_to(cr, x + 9.2 * u, y + 4.8 * u); cairo_line_to(cr, x + 4.6 * u, y + 8.2 * u);
        cairo_stroke(cr);
        break;
    case I_TRACK:
        cairo_move_to(cr, x + 2.6 * u, y + 11.0 * u); cairo_line_to(cr, x + 9.4 * u, y + 3.6 * u);
        cairo_move_to(cr, x + 9.4 * u, y + 3.6 * u); cairo_line_to(cr, x + 11.4 * u, y + 5.6 * u);
        cairo_move_to(cr, x + 2.6 * u, y + 11.0 * u); cairo_line_to(cr, x + 2.0 * u, y + 12.8 * u);
        cairo_stroke(cr);
        break;
    case I_ACC:
        cairo_move_to(cr, x + 2.8 * u, y + 7.0 * u); cairo_line_to(cr, x + 6.0 * u, y + 10.6 * u);
        cairo_line_to(cr, x + 12.0 * u, y + 3.4 * u);
        cairo_stroke(cr);
        break;
    case I_REJ:
        cairo_move_to(cr, x + 3.4 * u, y + 3.6 * u); cairo_line_to(cr, x + 11.2 * u, y + 11.2 * u);
        cairo_move_to(cr, x + 11.2 * u, y + 3.6 * u); cairo_line_to(cr, x + 3.4 * u, y + 11.2 * u);
        cairo_stroke(cr);
        break;
    case I_PAPER:
        cairo_rectangle(cr, x + 3.4 * u, y + 1.8 * u, 8.2 * u, 11.4 * u);
        cairo_stroke(cr);
        break;
    case I_MARGIN:
        cairo_rectangle(cr, x + 2.4 * u, y + 2.4 * u, 10.2 * u, 10.2 * u);
        cairo_stroke(cr);
        cairo_rectangle(cr, x + 4.6 * u, y + 4.6 * u, 5.8 * u, 5.8 * u);
        cairo_stroke(cr);
        break;
    case I_ZIN:
    case I_ZOUT:
        cairo_arc(cr, x + 6.6 * u, y + 6.4 * u, 4.2 * u, 0, 2 * M_PI);
        cairo_stroke(cr);
        cairo_move_to(cr, x + 9.8 * u, y + 9.8 * u); cairo_line_to(cr, x + 13 * u, y + 13 * u);
        cairo_stroke(cr);
        cairo_move_to(cr, x + 4.6 * u, y + 6.4 * u); cairo_line_to(cr, x + 8.6 * u, y + 6.4 * u);
        if (ico == I_ZIN)
        {
            cairo_move_to(cr, x + 6.6 * u, y + 4.4 * u); cairo_line_to(cr, x + 6.6 * u, y + 8.4 * u);
        }
        cairo_stroke(cr);
        break;
    case I_HELP:
        cairo_arc(cr, x + 7.5 * u, y + 7.5 * u, 5.6 * u, 0, 2 * M_PI);
        cairo_stroke(cr);
        MidText(cr, x, y + 0.4 * u, s, s, (int)(s * 0.66), 1, "?", r, g, b);
        break;
    default:
        cairo_rectangle(cr, x + 3 * u, y + 3 * u, 9 * u, 9 * u);
        cairo_stroke(cr);
        break;
    }
}

/* ---------- 功能区排版 ---------- */

static void RibAdd(int tab, int id, int x, int y, int w, int h,
                   int kind, int icon, const char *label)
{
    if (g_nrib >= 64) return;
    struct Rib *r = &g_rib[g_nrib++];
    r->id = id; r->tab = tab; r->x = x; r->y = y; r->w = w; r->h = h;
    r->kind = kind; r->icon = icon; r->label = label;
}

static void RibBig(int tab, int *x, int y, int id, int icon, const char *label)
{
    RibAdd(tab, id, *x, y, 58, 62, 0, icon, label);
    *x += 60;
}

static void RibSmall(int tab, int x, int y, int w, int id, int icon, const char *label)
{
    RibAdd(tab, id, x, y, w, 24, 1, icon, label);
}

/* 2~3 行的紧凑堆叠 */
static void RibStack2(int tab, int x, int y, int w, int id1, int ic1, const char *l1,
                      int id2, int ic2, const char *l2)
{
    RibSmall(tab, x, y, w, id1, ic1, l1);
    RibSmall(tab, x, y + 26, w, id2, ic2, l2);
}

static void RibStack3(int tab, int x, int y, int w,
                      int id1, int ic1, const char *l1,
                      int id2, int ic2, const char *l2,
                      int id3, int ic3, const char *l3)
{
    RibSmall(tab, x, y, w, id1, ic1, l1);
    RibSmall(tab, x, y + 23, w, id2, ic2, l2);
    RibSmall(tab, x, y + 46, w, id3, ic3, l3);
}

static void RibField(int tab, int x, int y, int w, int id, const char *text)
{
    RibAdd(tab, id, x, y, w, 24, 2, 0, text);
}

static void RibGroupLabel(int x0, int x1, const char *label)
{
    int cx = (x0 + x1) / 2;
    int tw = UiTextW(g_cr, 10, 0, label);
    cairo_set_source_rgb(g_cr, CL_INK3);
    UiText(g_cr, cx - tw / 2, TOP_H - 18, 10, 0, label);
    cairo_set_source_rgb(g_cr, 0, 0, 0);
}

static int TabOn(int i)
{
    if (g_pageTab == 1) return (i == TAB_FILE || i == TAB_TBL || i == TAB_VIEW || i == TAB_REVIEW);
    if (g_pageTab == 2) return (i == TAB_FILE || i == TAB_TBL || i == TAB_VIEW);
    return 1;
}

/* 表格页在幻灯片模式下叫「幻灯片」 */
static const char *TabLabel(int i)
{
    if (g_pageTab == 2 && i == TAB_TBL) return "幻灯片";
    return TAB_LABEL[i];
}

static void LayoutRibbon(void)
{
    g_nrib = 0;
    int yb = TITLE_H + TABS_H + 10;
    int x, sh = (g_pageTab == 1);

    if (g_pageTab == 0)
    {
        /* 文件 */
        x = 14;
        RibBig(TAB_FILE, &x, yb, B_NEW,  I_NEW,  "新建");
        RibBig(TAB_FILE, &x, yb, B_OPEN, I_OPEN, "打开");
        RibBig(TAB_FILE, &x, yb, B_SAVE, I_SAVE, "保存");
        x += 10;
        RibStack3(TAB_FILE, x, yb, 168,
                  X_DOCX, I_IMPORT, "导入 DOCX（只读）",
                  X_SAVEDOC, I_DOC, "另存 DOCX / DOC",
                  X_QROF, I_SAVE, "导出 QROF");
        x += 174;
        RibStack2(TAB_FILE, x, yb, 92, X_RTF, I_EXPORT, "导出 RTF", B_TXT, I_EXPORT, "导出 TXT");
        x += 100;
        RibBig(TAB_FILE, &x, yb, B_PDF,   I_PDF,   "导出 PDF");
        RibBig(TAB_FILE, &x, yb, B_PRINT, I_PRINT, "打印");
        x += 10;
        RibBig(TAB_FILE, &x, yb, B_DIANEW,  I_NEW,  "新建图表");
        RibBig(TAB_FILE, &x, yb, B_DIAOPEN, I_OPEN, "打开图表");

        /* 开始 */
        x = 14;
        RibField(TAB_HOME, x, yb, 84, B_SZUP, "小四 12pt");
        RibStack2(TAB_HOME, x, yb + 26, 84, B_BOLD, I_BOLD, "加粗", B_UNDER, I_UNDER, "下划线");
        x += 90;
        RibBig(TAB_HOME, &x, yb, B_LEFT,   I_AL, "左对齐");
        RibBig(TAB_HOME, &x, yb, B_CENTER, I_AC, "居中");
        RibBig(TAB_HOME, &x, yb, B_RIGHT,  I_AR, "右对齐");
        x += 6;
        RibStack2(TAB_HOME, x, yb, 84, B_LIST, I_LIST, "项目符号", B_NUM, I_NUM, "编号");
        x += 90;
        RibStack3(TAB_HOME, x, yb, 92,
                  B_SPACE, I_SPACE, "段距", B_LINE, I_LINE, "行距",
                  B_INDENT, I_INDENT, "首行缩进");
        x += 98;
        RibBig(TAB_HOME, &x, yb, B_UNDO, I_UNDO, "撤销");
        RibBig(TAB_HOME, &x, yb, B_REDO, I_REDO, "重做");
        RibBig(TAB_HOME, &x, yb, B_FIND, I_FIND, "查找替换");
        x += 6;
        RibStack3(TAB_HOME, x, yb, 88,
                  B_COPY, I_COPY, "复制", B_CUT, I_CUT, "剪切", B_PASTE, I_PASTE, "粘贴");
        x += 96;
        RibStack2(TAB_HOME, x, yb, 84, B_ITAL, I_ITAL, "斜体", B_SUP, I_SUP, "上标");
        x += 90;
        RibStack2(TAB_HOME, x, yb, 84, B_SUB, I_SUB, "下标", B_COLOR, I_COLOR, "字色");
        x += 90;
        RibBig(TAB_HOME, &x, yb, B_FACE, I_FACE, "字体");
        x += 6;
        RibStack2(TAB_HOME, x, yb, 72, X_STY_B, I_STY_B, "正文",
                  X_STY_H1, I_STY_H1, "标题 1");
        x += 78;
        RibStack2(TAB_HOME, x, yb, 72, X_STY_H2, I_STY_H2, "标题 2",
                  X_STY_H3, I_STY_H3, "标题 3");

        /* 插入 */
        x = 14;
        RibBig(TAB_INS, &x, yb, B_TBL, I_TABLE, "表格");
        RibBig(TAB_INS, &x, yb, B_IMG, I_IMAGE, "图片");
        x += 6;
        RibBig(TAB_INS, &x, yb, B_HDR, I_HEADER, "页眉");
        RibBig(TAB_INS, &x, yb, B_FTR, I_FOOTER, "页脚");
        x += 6;
        RibStack2(TAB_INS, x, yb, 80, X_TOC_INS, I_TOC, "插入目录",
                  X_TOC_UPD, I_TOC, "更新目录");

        /* 审阅（3.2） */
        x = 14;
        RibBig(TAB_REVIEW, &x, yb, X_CMT_ADD, I_CMT, "插入批注");
        RibBig(TAB_REVIEW, &x, yb, X_CMT_LST, I_CMT_LST, "批注列表");
        RibBig(TAB_REVIEW, &x, yb, X_CMT_DEL, I_CMT_DEL, "删除批注");
        x += 6;
        snprintf(g_trackLbl, sizeof(g_trackLbl), "修订：%s", TrackOnL() ? "开" : "关");
        RibBig(TAB_REVIEW, &x, yb, X_TRACK, I_TRACK, g_trackLbl);
        x += 6;
        RibStack2(TAB_REVIEW, x, yb, 96, X_REV_ACC, I_ACC, "接受全部",
                  X_REV_REJ, I_REJ, "拒绝全部");

        /* 表格（文档） */
        x = 14;
        RibBig(TAB_TBL, &x, yb, B_MERGE,  I_MERGE_R, "合并右");
        RibBig(TAB_TBL, &x, yb, B_MERGV,  I_MERGE_D, "合并下");
        RibBig(TAB_TBL, &x, yb, B_BORDER, I_BORDER,  "边框");
        RibBig(TAB_TBL, &x, yb, B_THEAD,  I_THEAD,   "表头跨页");
        x += 6;
        RibStack2(TAB_TBL, x, yb, 96, X_SH_SORTA, I_SORT, "升序",
                  X_SH_SORTD, I_SORT, "降序");
        x += 100;
        RibStack2(TAB_TBL, x, yb, 96, X_SH_FILTER, I_FILTER, "筛选",
                  X_SH_FREEZE, I_FREEZE, "冻结窗格");
        x += 100;
        RibBig(TAB_TBL, &x, yb, X_SH_CHART, I_CHART, "图表");
        x += 6;
        RibStack2(TAB_TBL, x, yb, 96, X_BON, I_BORDER, "四边全开",
                  X_BOFF, I_BORDER, "四边全关");
        x += 100;
        RibStack2(TAB_TBL, x, yb, 96, X_BT, I_BORDER, "上边线切换",
                  X_BR, I_BORDER, "右边线切换");
        x += 96;
        RibStack2(TAB_TBL, x, yb, 96, X_BB, I_BORDER, "下边线切换",
                  X_BL, I_BORDER, "左边线切换");

        /* 页面 */
        x = 14;
        RibBig(TAB_PAGE, &x, yb, B_PAGE, I_MARGIN, "纸张与边距");
        x += 6;
        RibStack2(TAB_PAGE, x, yb, 120, X_PA4, I_PAPER, "A4 210 × 297",
                  X_PLT, I_PAPER, "Letter 216 × 279");
        x += 126;
        RibStack3(TAB_PAGE, x, yb, 120,
                  X_MC, I_MARGIN, "常规 96 · 96",
                  X_MW, I_MARGIN, "窄 48 · 48",
                  X_MN, I_MARGIN, "宽 72 · 80");
    }
    else if (g_pageTab == 2)
    {
        /* 文件（幻灯片） */
        x = 14;
        RibBig(TAB_FILE, &x, yb, X_SL_NEW, I_NEW,   "新建幻灯片");
        RibBig(TAB_FILE, &x, yb, B_OPEN,   I_OPEN,  "打开");
        RibBig(TAB_FILE, &x, yb, B_SAVE,   I_SAVE,  "保存");
        x += 10;
        RibBig(TAB_FILE, &x, yb, X_SL_BACK, I_DOC,  "回文档");

        /* 幻灯片 */
        x = 14;
        RibBig(TAB_TBL, &x, yb, X_SL_ADD,    I_NEW,       "加一页");
        RibBig(TAB_TBL, &x, yb, X_SL_DEL,    I_MERGE_D,   "删本页");
        RibStack2(TAB_TBL, x, yb, 96, X_SL_UP, I_AL, "上移", X_SL_DOWN, I_AR, "下移");
        x += 100;
        RibBig(TAB_TBL, &x, yb, X_SL_BOX,    I_TABLE,     "加文本框");
        RibBig(TAB_TBL, &x, yb, X_SL_RECT,   I_BORDER,    "矩形");
        RibBig(TAB_TBL, &x, yb, X_SL_ARROW,  I_AR,        "箭头");
        RibBig(TAB_TBL, &x, yb, X_SL_ELLIPSE,I_BORDER,    "椭圆");
        RibBig(TAB_TBL, &x, yb, X_SL_COLOR,   I_COLOR,     "换色");
        RibBig(TAB_TBL, &x, yb, X_SL_DELBOX, I_BORDER,    "删框");
        x += 6;
        RibBig(TAB_TBL, &x, yb, X_SL_IMG,    I_IMAGE,     "插入图片");
        RibBig(TAB_TBL, &x, yb, X_SL_FIT,    I_PAPER,     "铺满画布");
        RibBig(TAB_TBL, &x, yb, X_SL_DELIMG, I_BORDER,    "删图片");
    }
    else
    {
        /* 文件（Qref） */
        x = 14;
        RibBig(TAB_FILE, &x, yb, X_SH_NEW, I_NEW,  "新建表格");
        RibBig(TAB_FILE, &x, yb, B_OPEN,   I_OPEN, "打开");
        RibBig(TAB_FILE, &x, yb, B_SAVE,   I_SAVE, "保存");
        x += 10;
        RibStack2(TAB_FILE, x, yb, 128, X_SH_TXT, I_EXPORT, "导出 TSV / TXT",
                  X_SH_BACK, I_SAVE, "回文档");

        /* 表格（Qref） */
        x = 14;
        RibBig(TAB_TBL, &x, yb, X_SH_ADDR, I_TABLE,   "加一行");
        RibBig(TAB_TBL, &x, yb, X_SH_ADDC, I_TABLE,   "加一列");
        RibBig(TAB_TBL, &x, yb, X_SH_DELR, I_MERGE_D, "删本行");
        RibBig(TAB_TBL, &x, yb, X_SH_DELC, I_BORDER,  "删本列");
        x += 6;
        RibStack2(TAB_TBL, x, yb, 108, X_SH_CLR, I_NEW, "清空表格",
                  X_SH_TXT, I_EXPORT, "导出 TXT");
        x += 120;
        RibBig(TAB_TBL, &x, yb, X_SH_IMG,    I_IMAGE,  "插入图片");
        RibBig(TAB_TBL, &x, yb, X_SH_DELIMG, I_BORDER, "删图片");
        x += 6;
        RibBig(TAB_TBL, &x, yb, X_SH_SADD,  I_SHEETADD,  "新工作表");
        RibBig(TAB_TBL, &x, yb, X_SH_SNEXT, I_SHEETNEXT, "切换工作表");
        RibBig(TAB_TBL, &x, yb, X_SH_FMT,   I_NUMFMT,    "数字格式");
        x += 6;
        RibStack2(TAB_TBL, x, yb, 96, X_SH_SORTA, I_SORT, "升序",
                  X_SH_SORTD, I_SORT, "降序");
        x += 100;
        RibStack2(TAB_TBL, x, yb, 104, X_SH_FILTER, I_FILTER, "筛选",
                  X_SH_FREEZE, I_FREEZE, "冻结窗格");
        x += 108;
        RibBig(TAB_TBL, &x, yb, X_SH_CHART, I_CHART, "图表");
        RibStack2(TAB_TBL, x - 6, yb, 108, X_SH_MERGER, I_MERGE_R, "合并右",
                  X_SH_MERGED, I_MERGE_D, "合并下");
        x += 112;
        RibBig(TAB_TBL, &x, yb, X_SH_UNMERGE, I_BORDER, "拆开合并");

        /* 3.3：表格也进审阅页，批注与单元格修订在同一处 */
        x = 14;
        RibBig(TAB_REVIEW, &x, yb, X_CMT_ADD, I_CMT, "插入批注");
        RibBig(TAB_REVIEW, &x, yb, X_CMT_LST, I_CMT_LST, "批注列表");
        RibBig(TAB_REVIEW, &x, yb, X_CMT_DEL, I_CMT_DEL, "删除批注");
        x += 6;
        snprintf(g_trackLbl, sizeof(g_trackLbl), "修订：%s", TrackOnL() ? "开" : "关");
        RibBig(TAB_REVIEW, &x, yb, X_TRACK, I_TRACK, g_trackLbl);
        x += 6;
        RibStack2(TAB_REVIEW, x, yb, 96, X_REV_ACC, I_ACC, "接受全部",
                  X_REV_REJ, I_REJ, "拒绝全部");
    }

    /* 视图 */
    x = 14;
    if (g_pageTab == 0)
    {
        RibBig(TAB_VIEW, &x, yb, B_ZIN,   I_ZIN,  "放大");
        RibBig(TAB_VIEW, &x, yb, B_ZOUT,  I_ZOUT, "缩小");
        RibBig(TAB_VIEW, &x, yb, B_Z100,  I_PAPER, "100%");
        x += 6;
    }
    RibBig(TAB_VIEW, &x, yb, X_ABOUT, I_HELP, "关于");

    /* 选项卡 */
    int tx = 14;
    for (int i = 0; i < TAB_N; i++)
    {
        g_tabR[i].id = i;
        g_tabR[i].x = tx;
        g_tabR[i].y = TITLE_H;
        g_tabR[i].w = 58;
        g_tabR[i].h = TABS_H;
        tx += 60;
    }

    /* 标题栏右侧的 文档 / Qref */
    g_swR[0].id = 0; g_swR[1].id = 1;
}

/* ---------- 三块：标题条 / 选项卡 / 功能区 ---------- */

static void PaintTitleBar(void)
{
    cairo_t *cr = g_cr;
    FillR(cr, 0, 0, g_w, TITLE_H, 0.984, 0.973, 0.945);
    HLine(cr, 0, TITLE_H - 1, g_w, CL_LINE);

    RoundR(cr, 12, 8, 19, 19, 5, CL_BLUE, 1);
    MidText(cr, 12, 8, 19, 19, 12, 1, "Q", 1, 1, 1);

    const char *name = "未命名";
    char base[300];
    const char *curPath = (g_pageTab == 1) ? g_qrefPath
                        : (g_pageTab == 2) ? g_deckPath : g_path;
    if (curPath[0])
    {
        const char *sl = strrchr(curPath, '/');
        name = sl ? sl + 1 : curPath;
    }
    else if (g_pageTab == 1)
    {
        name = "未命名.qref";
    }
    else if (g_pageTab == 2)
    {
        name = "未命名.qrsl";
    }
    snprintf(base, sizeof(base), "%s", name);
    cairo_set_source_rgb(cr, CL_INK);
    UiText(cr, 40, 9, 12, 0, base);

    int nw = UiTextW(cr, 12, 0, base);
    if (nw > 300) nw = 300;

    /* 保存状态小点 */
    int dirty = (g_pageTab == 1) ? g_sheet.dirty
                : (g_pageTab == 2) ? g_deck.dirty : 0;
    if (dirty) cairo_set_source_rgb(cr, 0.722, 0.502, 0.216);
    else cairo_set_source_rgb(cr, 0.431, 0.620, 0.447);
    cairo_arc(cr, 40 + nw + 14, TITLE_H / 2.0, 1.6, 0, 2 * M_PI);
    cairo_fill(cr);
    cairo_set_source_rgb(cr, CL_INK3);
    UiText(cr, 40 + nw + 20, 10, 10, 0, dirty ? "未保存" : "已保存到本地");

    /* 文档 / Qref 表格 / 幻灯片 三档胶囊 */
    static const int SWW[3] = { 46, 74, 52 };
    int total = SWW[0] + SWW[1] + SWW[2] + 4;
    int swx = g_w - 8 - total;
    if (swx > 40 + nw + 130)
    {
        RoundR(cr, swx, 7, total, 20, 10, CL_SOFT, 1);
        int cx2 = swx + 2;
        for (int i = 0; i < 3; i++)
        {
            g_swR[i].x = cx2;
            g_swR[i].y = 9;
            g_swR[i].w = SWW[i];
            g_swR[i].h = 16;
            if (g_pageTab == i)
                RoundR(cr, g_swR[i].x, g_swR[i].y, g_swR[i].w, g_swR[i].h, 8, 1, 1, 1, 1);
            cx2 += SWW[i];
        }
        for (int k = 0; k < 3; k++)
        {
            int on = (g_pageTab == k);
            MidText(cr, g_swR[k].x, g_swR[k].y, g_swR[k].w, g_swR[k].h, 10, on,
                    k == 0 ? "文档" : k == 1 ? "Qref 表格" : "幻灯片",
                    on ? 0.106 : 0.290, on ? 0.133 : 0.318, on ? 0.173 : 0.357);
        }
    }
}

static void PaintTabs(void)
{
    cairo_t *cr = g_cr;
    FillR(cr, 0, TITLE_H, g_w, TABS_H, 0.969, 0.957, 0.925);
    HLine(cr, 0, TITLE_H + TABS_H - 1, g_w, CL_LINE);

    for (int i = 0; i < TAB_N; i++)
    {
        struct Hot *b = &g_tabR[i];
        int on = (g_tab == i);
        if (on)
        {
            FillR(cr, b->x, b->y, b->w, b->h, CL_PAPER);
            FillR(cr, b->x, b->y, b->w, 2, CL_BLUE);
        }
        if (!TabOn(i))
        {
            MidText(cr, b->x, b->y + 2, b->w, b->h - 4, 12, 0, TabLabel(i),
                    0.706, 0.714, 0.729);
            continue;
        }
        MidText(cr, b->x, b->y + 2, b->w, b->h - 4, 12, on, TabLabel(i),
                on ? 0.118 : 0.290, on ? 0.227 : 0.318, on ? 0.420 : 0.357);
    }
}

static void PaintRibbon(void)
{
    cairo_t *cr = g_cr;
    FillR(cr, 0, TOP_H - RIBBON_H, g_w, RIBBON_H, CL_PAPER);
    HLine(cr, 0, TOP_H - 1, g_w, CL_LINE);

    for (int i = 0; i < g_nrib; i++)
    {
        struct Rib *r = &g_rib[i];
        if (r->tab != g_tab) continue;

        int on = 0;
        if (r->id == B_BOLD && g_doc.curBold) on = 1;
        if (r->id == B_UNDER && g_doc.curUnder) on = 1;
        if (r->id == B_ITAL && g_doc.curItalic) on = 1;
        if (r->id == B_SUP && g_doc.curVert == 1) on = 1;
        if (r->id == B_SUB && g_doc.curVert == -1) on = 1;
        int al = CurAlign();
        if (r->id == B_LEFT && al == 0) on = 1;
        if (r->id == B_CENTER && al == 1) on = 1;
        if (r->id == B_RIGHT && al == 2) on = 1;
        if (r->id == B_LIST || r->id == B_NUM)
        {
            int par, off;
            QDocLocate(&g_doc, g_doc.pos, &par, &off);
            if (par >= 0 && par < g_doc.npar)
            {
                if (r->id == B_LIST && g_doc.paras[par].list == 1) on = 1;
                if (r->id == B_NUM && g_doc.paras[par].list == 2) on = 1;
            }
        }

        if (on)
            RoundR(cr, r->x, r->y, r->w, r->h, 5, 0.878, 0.910, 0.965, 1);

        if (r->kind == 0)          /* 大按钮 */
        {
            DrawIco(cr, r->icon, r->x + (r->w - 26) / 2, r->y + 8, 26, CL_INK2);
            MidText(cr, r->x, r->y + 36, r->w, 20, 10, 0, r->label, CL_INK2);
        }
        else if (r->kind == 1)     /* 小按钮 */
        {
            DrawIco(cr, r->icon, r->x + 6, r->y + 5, 14, CL_INK2);
            cairo_set_source_rgb(cr, CL_INK2);
            UiText(cr, r->x + 24, r->y + 4, 10, 0, r->label);
        }
        else                       /* 字段 */
        {
            RoundR(cr, r->x, r->y, r->w, r->h, 4, 1, 1, 1, 1);
            RoundR(cr, r->x, r->y, r->w, r->h, 4, 0.796, 0.780, 0.729, 0);
            cairo_set_source_rgb(cr, CL_INK);
            UiText(cr, r->x + 7, r->y + 4, 11, 0, r->label);
            cairo_move_to(cr, r->x + r->w - 14, r->y + 10);
            cairo_line_to(cr, r->x + r->w - 8, r->y + 10);
            cairo_line_to(cr, r->x + r->w - 11, r->y + 15);
            cairo_close_path(cr);
            cairo_set_source_rgb(cr, CL_INK3);
            cairo_fill(cr);
        }
    }

    /* 分组竖线与组名 */
    static const char *G_FILE[] = { "文件", "格式", "输出", 0 };
    static const char *G_HOME[] = { "字体", "段落对齐", "列表与间距", "编辑", "剪贴板", 0 };
    static const char *G_INS[]  = { "对象", "页眉与页脚", 0 };
    static const char *G_TBL[]  = { "结构", "边框", 0 };
    static const char *G_PAGE[] = { "页面设置", "纸张", "页边距", 0 };
    static const char *G_VIEW[] = { "显示比例", "其他", 0 };
    static const char *G_SFILE[] = { "文件", "表格", 0 };
    static const char *G_SSL[]   = { "页面", "文本框", 0 };
    static const char *G_STBL[]  = { "行列", "整表", 0 };
    const char **gl = G_HOME;
    if (g_pageTab == 1 && g_tab == TAB_FILE) gl = G_SFILE;
    else if (g_pageTab == 1 && g_tab == TAB_TBL) gl = G_STBL;
    else if (g_pageTab == 2 && g_tab == TAB_TBL) gl = G_SSL;
    else if (g_pageTab == 2 && g_tab == TAB_FILE) gl = G_SFILE;
    else if (g_tab == TAB_FILE) gl = G_FILE;
    else if (g_tab == TAB_INS) gl = G_INS;
    else if (g_tab == TAB_TBL) gl = G_TBL;
    else if (g_tab == TAB_PAGE) gl = G_PAGE;
    else if (g_tab == TAB_VIEW) gl = G_VIEW;

    /* 每组的右边界 = 同组里最右的项；用简单办法：按 tab 顺序扫 */
    int gi = 0;
    for (int i = 0; i < g_nrib && gl[gi]; i++)
    {
        struct Rib *r = &g_rib[i];
        if (r->tab != g_tab) continue;
        int nextSameGroup = 0;
        if (i + 1 < g_nrib)
        {
            struct Rib *n = &g_rib[i + 1];
            if (n->tab == g_tab && n->x <= r->x + r->w + 4)
                nextSameGroup = 1;
        }
        if (!nextSameGroup)
        {
            /* 组的右端 */
            int xr = r->x + r->w;
            const char *lab = gl[gi] ? gl[gi] : "";
            int tw = UiTextW(cr, 10, 0, lab);
            cairo_set_source_rgb(cr, CL_INK3);
            UiText(cr, xr - tw, TOP_H - 18, 10, 0, lab);
            gi++;
            if (gl[gi])
            {
                cairo_set_source_rgb(cr, 0.878, 0.855, 0.808);
                cairo_set_line_width(cr, 1);
                cairo_move_to(cr, xr + 6.5, TITLE_H + TABS_H + 10);
                cairo_line_to(cr, xr + 6.5, TOP_H - 28);
                cairo_stroke(cr);
            }
        }
    }
}

/* ---------- 左栏缩略图 ---------- */

static void PaintLeftBar(void)
{
    cairo_t *cr = g_cr;
    int y0 = TOP_H, y1 = g_h - STATUS_H;
    FillR(cr, 0, y0, LEFT_W, y1 - y0, 0.969, 0.957, 0.925);
    cairo_set_source_rgb(cr, CL_LINE);
    cairo_set_line_width(cr, 1);
    cairo_move_to(cr, LEFT_W - 0.5, y0);
    cairo_line_to(cr, LEFT_W - 0.5, y1);
    cairo_stroke(cr);

    cairo_set_source_rgb(cr, CL_INK3);
    UiText(cr, 14, y0 + 8, 10, 0, "页面");

    double pw = DocPW(), ph = DocPH();
    double step = ph * g_scale + QPAGE_GAP;
    int curPage = (g_scroll + 1) / (int)(step > 1 ? step : 1);

    int ty = y0 + 24;
    g_nthumb = 0;
    for (int i = 0; i < g_L.n && ty < y1 - 40; i++)
    {
        double tw = LEFT_W - 40;
        double th = tw * ph / pw;
        double tx = 14;

        g_thumbR[g_nthumb].id = i;
        g_thumbR[g_nthumb].x = (int)tx - 4;
        g_thumbR[g_nthumb].y = (int)ty - 3;
        g_thumbR[g_nthumb].w = (int)tw + 8;
        g_thumbR[g_nthumb].h = (int)th + 22;
        g_nthumb++;

        cairo_set_source_rgba(cr, 0, 0, 0, 0.10);
        cairo_rectangle(cr, tx + 2, ty + 2, tw, th);
        cairo_fill(cr);
        cairo_save(cr);
        cairo_rectangle(cr, tx, ty, tw, th);
        cairo_clip(cr);
        RenderPage(cr, &g_doc, &g_L, i, tx, ty, tw / pw);
        cairo_restore(cr);

        cairo_set_source_rgb(cr, (i == curPage) ? CL_BLUE : 0.78, 0.78, 0.80);
        cairo_set_line_width(cr, (i == curPage) ? 1.6 : 1.0);
        cairo_rectangle(cr, tx - 0.5, ty - 0.5, tw + 1, th + 1);
        cairo_stroke(cr);

        char nb[16];
        snprintf(nb, sizeof(nb), "%d", i + 1);
        MidText(cr, tx, ty + th + 3, tw, 14, 10, 0, nb, CL_INK3);

        ty += th + 22;
    }
}

/* ---------- 右栏属性 ---------- */

static void RbRow(int y, const char *label, const char *value)
{
    cairo_t *cr = g_cr;
    cairo_set_source_rgb(cr, CL_INK3);
    UiText(cr, g_w - RIGHT_W + 14, y + 3, 10, 0, label);
    int vw = 108;
    int vx = g_w - 14 - vw;
    RoundR(cr, vx, y - 2, vw, 22, 4, 1, 1, 1, 1);
    RoundR(cr, vx, y - 2, vw, 22, 4, 0.796, 0.780, 0.729, 0);
    MidText(cr, vx, y - 2, vw, 22, 10, 0, value, CL_INK);
}

static void RbChips(int y, const char *const *labels, int n, int sel, int id0)
{
    cairo_t *cr = g_cr;
    int x0 = g_w - RIGHT_W + 14;
    int total = g_w - 14 - x0;
    int gap = 4;
    int cw = (total - (n - 1) * gap) / n;
    for (int i = 0; i < n; i++)
    {
        int x = x0 + i * (cw + gap);
        int on = (sel == i);
        RoundR(cr, x, y, cw, 22, 4, on ? 0.118 : 1, on ? 0.227 : 1, on ? 0.420 : 1, 1);
        RoundR(cr, x, y, cw, 22, 4, on ? 0.118 : 0.796, on ? 0.227 : 0.780,
               on ? 0.420 : 0.729, 0);
        MidText(cr, x, y, cw, 22, 10, on, labels[i], on ? 1 : CL_INK2);
        if (g_nrb < 24)
        {
            g_rbR[g_nrb].id = id0 + i;
            g_rbR[g_nrb].x = x; g_rbR[g_nrb].y = y;
            g_rbR[g_nrb].w = cw; g_rbR[g_nrb].h = 22;
            g_nrb++;
        }
    }
}

static void PaintRightBar(void)
{
    cairo_t *cr = g_cr;
    int y0 = TOP_H, y1 = g_h - STATUS_H;
    int rx = g_w - RIGHT_W;
    FillR(cr, rx, y0, RIGHT_W, y1 - y0, 0.984, 0.973, 0.945);
    cairo_set_source_rgb(cr, CL_LINE);
    cairo_set_line_width(cr, 1);
    cairo_move_to(cr, rx + 0.5, y0);
    cairo_line_to(cr, rx + 0.5, y1);
    cairo_stroke(cr);

    g_nrb = 0;
    static const char *RB_TAB[3] = { "段落", "字符", "页面" };
    int tw = (RIGHT_W - 28) / 3;
    for (int i = 0; i < 3; i++)
    {
        int on = (g_rbTab == i);
        MidText(cr, rx + 14 + i * tw, y0 + 6, tw, 24, 10, on, RB_TAB[i],
                on ? 0.118 : 0.478, on ? 0.227 : 0.502, on ? 0.420 : 0.537);
        if (on)
        {
            cairo_set_source_rgb(cr, CL_BLUE);
            cairo_rectangle(cr, rx + 14 + i * tw + 6, y0 + 28, tw - 12, 1.6);
            cairo_fill(cr);
        }
        if (g_nrb < 24)
        {
            g_rbR[g_nrb].id = 200 + i;
            g_rbR[g_nrb].x = rx + 14 + i * tw; g_rbR[g_nrb].y = y0 + 6;
            g_rbR[g_nrb].w = tw; g_rbR[g_nrb].h = 24;
            g_nrb++;
        }
    }
    HLine(cr, rx + 14, y0 + 33, RIGHT_W - 28, CL_LINE);

    int y = y0 + 46;
    if (g_rbTab == 0)
    {
        char v[64];
        QPara *p0 = (g_doc.npar > 0) ? &g_doc.paras[0] : NULL;
        RbRow(y, "行距", "单倍");
        y += 34;
        if (p0) snprintf(v, sizeof(v), "%d / %d pt", p0->sb, p0->sa);
        else    snprintf(v, sizeof(v), "0 / 0 pt");
        RbRow(y, "段前 / 段后", v);
        y += 34;
        cairo_set_source_rgb(cr, CL_INK3);
        UiText(cr, rx + 14, y + 3, 10, 0, "对齐");
        y += 18;
        static const char *AL[3] = { "左", "中", "右" };
        RbChips(y, AL, 3, CurAlign(), 110);
        y += 34;
        cairo_set_source_rgb(cr, CL_INK3);
        UiText(cr, rx + 14, y + 3, 10, 0, "列表");
        y += 18;
        static const char *LI[3] = { "无", "• 点", "1. 号" };
        int lsel = 0, lpar = 0, loff = 0;
        QDocLocate(&g_doc, g_doc.pos, &lpar, &loff);
        if (lpar >= 0 && lpar < g_doc.npar)
            lsel = g_doc.paras[lpar].list == 1 ? 1 : (g_doc.paras[lpar].list == 2 ? 2 : 0);
        RbChips(y, LI, 3, lsel, 120);
        y += 34;
        cairo_set_source_rgb(cr, CL_INK3);
        UiText(cr, rx + 14, y + 3, 10, 0, "单元格边框");
        y += 18;
        static const char *BD[4] = { "上", "右", "下", "左" };
        int sel = -1, cell = 0, par = 0;
        if (CurCell(&cell))
        {
            int par2, off2;
            QDocLocate(&g_doc, g_doc.pos, &par2, &off2);
            (void)par;
            int mask = g_doc.paras[par2].cborder[cell];
            (void)mask;
        }
        RbChips(y, BD, 4, sel, 130);
        y += 34;
        cairo_set_source_rgb(cr, CL_INK3);
        UiText(cr, rx + 14, y + 3, 10, 0, "页面");
        y += 18;
        RbRow(y, "纸张", g_doc.pw == 816 ? "Letter" : "A4");
        y += 34;
        snprintf(v, sizeof(v), "%d · %d", g_doc.mt, g_doc.ml);
        RbRow(y, "页边距", v);
    }
    else if (g_rbTab == 1)
    {
        char v[64];
        snprintf(v, sizeof(v), "%d pt", CurPt());
        RbRow(y, "字号", v);
        y += 34;
        cairo_set_source_rgb(cr, CL_INK3);
        UiText(cr, rx + 14, y + 3, 10, 0, "字形");
        y += 18;
        static const char *ST[3] = { "B", "U", "A" };
        RbChips(y, ST, 3, g_doc.curBold ? 0 : (g_doc.curUnder ? 1 : -1), 140);
        y += 34;
        cairo_set_source_rgb(cr, CL_INK3);
        UiText(cr, rx + 14, y + 3, 10, 0, "缩放");
        y += 18;
        static const char *ZP[2] = { "增大字号", "减小字号" };
        RbChips(y, ZP, 2, -1, 143);
        y += 34;
        cairo_set_source_rgb(cr, CL_INK3);
        UiText(cr, rx + 14, y + 3, 10, 0, "统计");
        y += 18;
        snprintf(v, sizeof(v), "%d 字", QDocTextLen(&g_doc));
        RbRow(y, "文字字数", v);
    }
    else
    {
        char v[64];
        cairo_set_source_rgb(cr, CL_INK3);
        UiText(cr, rx + 14, y + 3, 10, 0, "纸张");
        y += 18;
        static const char *PP[2] = { "A4", "Letter" };
        RbChips(y, PP, 2, g_doc.pw == 816 ? 1 : 0, 150);
        y += 34;
        cairo_set_source_rgb(cr, CL_INK3);
        UiText(cr, rx + 14, y + 3, 10, 0, "页边距");
        y += 18;
        static const char *MM[3] = { "常规", "窄", "宽" };
        RbChips(y, MM, 3, -1, 152);
        y += 34;
        RbRow(y, "上 / 左", (snprintf(v, sizeof(v), "%d · %d", g_doc.mt, g_doc.ml), v));
        y += 34;
        RbRow(y, "下 / 右", (snprintf(v, sizeof(v), "%d · %d", g_doc.mb, g_doc.mr), v));
        y += 34;
        RoundR(cr, rx + 14, y, RIGHT_W - 28, 26, 5, CL_BLUE, 1);
        MidText(cr, rx + 14, y, RIGHT_W - 28, 26, 10, 1, "页面设置…", 1, 1, 1);
        g_rbR[g_nrb].id = B_PAGE;
        g_rbR[g_nrb].x = rx + 14; g_rbR[g_nrb].y = y;
        g_rbR[g_nrb].w = RIGHT_W - 28; g_rbR[g_nrb].h = 26;
        g_nrb++;
    }
}

/* ---------- 状态栏 ---------- */

/* ---------- 状态栏 ---------- */

static void DrawStatus(void)
{
    cairo_t *cr = g_cr;
    int y = g_h - STATUS_H;
    FillR(cr, 0, y, g_w, STATUS_H, 0.984, 0.973, 0.945);
    HLine(cr, 0, y, g_w, CL_LINE);

    char left[240];
    char mid[96];
    int mw;
    if (g_pageTab == 2)
    {
        snprintf(left, sizeof(left), "幻灯片  第 %d 页 / 共 %d 页 · 第 %d 个框",
                 g_deck.cur + 1, g_deck.np, g_deck.cb + 1);
        snprintf(mid, sizeof(mid), "%s", g_deck.dirty ? "未保存" : "已保存");
    }
    else if (g_pageTab == 1)
    {
        char nm[4];
        ShColName(g_sheet.cc, nm);
        snprintf(left, sizeof(left), "表格  %d 行 × %d 列 · 当前 %s%d",
                 g_sheet.rows, g_sheet.cols, nm, g_sheet.cr + 1);
        snprintf(mid, sizeof(mid), "%s",
                 g_sheet.dirty ? "未保存" : "已保存");
    }
    else
    {
        snprintf(left, sizeof(left), "编辑中   字数 %d · 段 %d · 表 %d",
                 QDocTextLen(&g_doc), g_doc.npar, g_doc.ntbl);
        int page = 1, cx = 0, cy = 0, ch = 0;
        LayoutCaretRect(&g_L, &g_doc, g_doc.pos, &page, &cx, &cy, &ch);
        snprintf(mid, sizeof(mid), "第 %d 页 / 共 %d 页", page + 1, g_L.n);
    }
    cairo_set_source_rgb(cr, CL_INK3);
    UiText(cr, 14, y + 7, 10, 0, left);

    mw = UiTextW(cr, 10, 0, mid);
    cairo_set_source_rgb(cr, CL_INK3);
    UiText(cr, (g_w - mw) / 2, y + 7, 10, 0, mid);

    /* 右侧缩放 */
    int zx = g_w - 190;
    cairo_set_source_rgb(cr, CL_INK3);
    UiText(cr, zx, y + 7, 10, 0, "缩放");
    cairo_set_source_rgb(cr, 0.855, 0.831, 0.776);
    cairo_set_line_width(cr, 2);
    cairo_move_to(cr, zx + 34, y + STATUS_H / 2.0);
    cairo_line_to(cr, zx + 104, y + STATUS_H / 2.0);
    cairo_stroke(cr);
    double zp = (g_scale - 0.5) / 2.5;
    if (zp < 0) zp = 0;
    if (zp > 1) zp = 1;
    cairo_set_source_rgb(cr, CL_BLUE);
    cairo_arc(cr, zx + 34 + zp * 70, y + STATUS_H / 2.0, 4, 0, 2 * M_PI);
    cairo_fill(cr);

    char zs[16];
    snprintf(zs, sizeof(zs), "%d%%", (int)(g_scale * 100));
    cairo_set_source_rgb(cr, CL_INK2);
    UiText(cr, g_w - 60, y + 7, 10, 0, zs);
}

/* ---------- 插图：内存图片字节 -> cairo 表面（幻灯片 / 表格共用） ---------- */

#define QCIMG_MAX 8

static struct QcImg { const void *key; int len; cairo_surface_t *surf; } g_qcImg[QCIMG_MAX];
static int g_nqcImg;

static void QCImgClear(void)
{
    for (int i = 0; i < g_nqcImg; i++)
        if (g_qcImg[i].surf) cairo_surface_destroy(g_qcImg[i].surf);
    g_nqcImg = 0;
}

/* 解码并缓存；同一个字节指针 + 长度只解一次 */
static cairo_surface_t *QCImgGet(const unsigned char *p, int n, int *ow, int *oh)
{
    if (!p || n <= 0) return NULL;
    for (int i = 0; i < g_nqcImg; i++)
        if (g_qcImg[i].key == (const void *)p && g_qcImg[i].len == n)
        {
            *ow = cairo_image_surface_get_width(g_qcImg[i].surf);
            *oh = cairo_image_surface_get_height(g_qcImg[i].surf);
            return g_qcImg[i].surf;
        }
    cairo_surface_t *s = QImgLoad(p, n);
    if (!s) return NULL;
    if (g_nqcImg < QCIMG_MAX)
    {
        g_qcImg[g_nqcImg].key = p;
        g_qcImg[g_nqcImg].len = n;
        g_qcImg[g_nqcImg].surf = s;
        g_nqcImg++;
    }
    *ow = cairo_image_surface_get_width(s);
    *oh = cairo_image_surface_get_height(s);
    return s;
}

/* 等比塞进 (x,y,w,h)，居中；pad 是内边距 */
static void QCImgFit(cairo_t *cr, cairo_surface_t *s, double x, double y,
                     double w, double h, double pad)
{
    int iw = cairo_image_surface_get_width(s), ih = cairo_image_surface_get_height(s);
    double aw = w - pad * 2, ah = h - pad * 2;
    if (iw <= 0 || ih <= 0 || aw < 2 || ah < 2) return;
    double sc = aw / iw, sy = ah / ih;
    if (sy < sc) sc = sy;
    double dw = iw * sc, dh = ih * sc;
    cairo_save(cr);
    cairo_translate(cr, x + (w - dw) / 2, y + (h - dh) / 2);
    cairo_scale(cr, dw / iw, dh / ih);
    cairo_set_source_surface(cr, s, 0, 0);
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
    cairo_paint(cr);
    cairo_restore(cr);
}

/* 把整张文件读进内存（上限 40MB）；成功返回字节，*n 是长度 */
static unsigned char *QCReadFile(const char *path, int *n)
{
    *n = 0;
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long sz = ftell(f);
    if (sz <= 0 || sz > 40L * 1024 * 1024) { fclose(f); return NULL; }
    rewind(f);
    unsigned char *b = (unsigned char *)malloc((size_t)sz);
    if (!b) { fclose(f); return NULL; }
    if (fread(b, 1, (size_t)sz, f) != (size_t)sz) { free(b); fclose(f); return NULL; }
    fclose(f);
    *n = (int)sz;
    return b;
}

/* ---------- Qref 纯表格视图 ---------- */

#define SH_HDRW 46
#define SH_HDRH 24
#define SH_PAD  12

static int ShBodyL(void) { return SH_PAD + SH_HDRW; }
static int ShBodyT(void) { return TOP_H + SH_PAD + SH_HDRH; }
static int ShBodyR(void) { return g_w - SH_PAD; }
static int ShBodyB(void) { return g_h - STATUS_H - SH_PAD; }

static int ShExtraW(void)
{
    if (g_sheet.cols <= 0) return 0;
    int vw = ShBodyR() - ShBodyL();
    int tot = 0;
    for (int i = 0; i < g_sheet.cols && i < QREF_MAXCOL; i++) tot += g_sheet.cw[i];
    if (tot >= vw) return 0;
    return (vw - tot) / g_sheet.cols;      /* 列宽不够铺满就平均摊开，只影响显示 */
}

static int ShColW(int c)
{
    int base = (c >= 0 && c < QREF_MAXCOL) ? g_sheet.cw[c] : QREF_DEFCOLW;
    return base + ShExtraW();
}

/* 2.4：冻结带宽度 / 高度 */
static int ShFrzW(void)
{
    int n = QRefFrzC(&g_sheet), w = 0;
    for (int i = 0; i < n && i < g_sheet.cols; i++) w += ShColW(i);
    return w;
}

static int ShFrzH(void)
{
    int n = QRefFrzR(&g_sheet), h = 0;
    for (int i = 0; i < n && i < g_sheet.rows; i++) h += QRefRowH(&g_sheet, i);
    return h;
}

/* 冻结列在左边不动，其余列从冻结带右边开始跟着横向滚动 */
static int ShColX(int c)
{
    int fz = QRefFrzC(&g_sheet);
    if (c < fz)
    {
        int x = ShBodyL();
        for (int i = 0; i < c && i < QREF_MAXCOL; i++) x += ShColW(i);
        return x;
    }
    int x = ShBodyL() + ShFrzW() - g_shScrollX;
    for (int i = fz; i < c && i < QREF_MAXCOL; i++) x += ShColW(i);
    return x;
}

/* 可见行累计高度：筛选隐藏的行不占位置 */
static int ShRowTopV(int r)
{
    int y = 0;
    for (int i = 0; i < r && i < g_sheet.rows; i++)
        if (!QRefRowHidden(&g_sheet, i)) y += QRefRowH(&g_sheet, i);
    return y;
}

static int ShRowTop(int r) { return ShRowTopV(r); }

static int ShRowY(int r)
{
    int fz = QRefFrzR(&g_sheet);
    if (r < fz) return ShBodyT() + ShRowTopV(r);
    return ShBodyT() + ShFrzH() + (ShRowTopV(r) - ShRowTopV(fz)) - g_shScroll;
}

static void ShColName(int c, char *out)
{
    if (c < 26) { out[0] = (char)('A' + c); out[1] = 0; }
    else { out[0] = (char)('A' + c / 26 - 1); out[1] = (char)('A' + c % 26); out[2] = 0; }
}

/* 单元格文字：宽字符转 UTF-8 再画 */
static void ShCellText(cairo_t *cr, double x, double y, double w, double h, const wchar_t *t)
{
    char u8[512];
    W2U(t, u8, sizeof(u8));
    cairo_save(cr);
    cairo_rectangle(cr, x, y, w, h);
    cairo_clip(cr);
    cairo_set_source_rgb(cr, CL_INK);
    UiText(cr, x + 5, y + (h - 17) / 2.0, 12, 0, u8);
    cairo_restore(cr);
}

/* 3.3：带颜色的格子字，删除修订用灰字 */
static void ShCellTextC(cairo_t *cr, double x, double y, double w, double h, const wchar_t *t,
                        double rr, double gg, double bb)
{
    char u8[512];
    W2U(t, u8, sizeof(u8));
    cairo_save(cr);
    cairo_rectangle(cr, x, y, w, h);
    cairo_clip(cr);
    cairo_set_source_rgb(cr, rr, gg, bb);
    UiText(cr, x + 5, y + (h - 17) / 2.0, 12, 0, u8);
    cairo_restore(cr);
}

static int ShPrefixW(const wchar_t *t, int n)
{
    wchar_t tmp[512];
    if (n > 500) n = 500;
    memcpy(tmp, t, (size_t)n * sizeof(wchar_t));
    tmp[n] = 0;
    char u8[1024];
    W2U(tmp, u8, sizeof(u8));
    return UiTextW(g_cr, 12, 0, u8);
}

static void ShEnsureVisible(void)
{
    int vw = ShBodyR() - ShBodyL();
    int vh = ShBodyB() - ShBodyT();
    if (vw < 40) vw = 40;
    if (vh < 40) vh = 40;

    int ux = 0;
    for (int i = 0; i < g_sheet.cc && i < QREF_MAXCOL; i++) ux += ShColW(i);
    int w = ShColW(g_sheet.cc);
    if (ux - g_shScrollX < 0) g_shScrollX = ux;
    else if (ux - g_shScrollX + w > vw) g_shScrollX = ux + w - vw;

    int fzr = QRefFrzR(&g_sheet);
    vh -= ShFrzH();
    if (vh < 40) vh = 40;
    int uy = ShRowTopV(g_sheet.cr) - ShRowTopV(fzr);
    int uh = QRefRowH(&g_sheet, g_sheet.cr);
    if (g_sheet.cr < fzr) { /* 冻结行永远看得见，不用滚 */ }
    else if (uy - g_shScroll < 0) g_shScroll = uy;
    else if (uy - g_shScroll + uh > vh) g_shScroll = uy + uh - vh;

    if (g_shScroll < 0) g_shScroll = 0;
    if (g_shScrollX < 0) g_shScrollX = 0;
}

/* 冻结后画布分四块：左上/右上/左下/右下，每块各自裁剪 */
static void ShBandRect(int rband, int cband, int *x0, int *y0, int *x1, int *y1)
{
    int bl = ShBodyL(), bt = ShBodyT();
    *x0 = cband ? bl + ShFrzW() : bl;
    *x1 = cband ? ShBodyR() : bl + ShFrzW();
    *y0 = rband ? bt + ShFrzH() : bt;
    *y1 = rband ? ShBodyB() : bt + ShFrzH();
}

/* 合并区：盖掉里面的分隔线，把左上格的字按整块画出来 */
static void ShMergePaint(cairo_t *cr)
{
    int n = QRefMergeCount(&g_sheet);
    for (int k = 0; k < n; k++)
    {
        const QRefMerge *m = &g_sheet.mg[k];
        if (m->r2 <= m->r1 && m->c2 <= m->c1) continue;   /* 1x1 不用画 */
        int hid = 0;
        for (int r = m->r1; r <= m->r2 && r < g_sheet.rows; r++)
            if (QRefRowHidden(&g_sheet, r)) { hid = 1; break; }
        if (hid) continue;
        if (m->r1 >= g_sheet.rows || m->c2 >= g_sheet.cols) continue;

        int x0 = ShColX(m->c1), x1 = ShColX(m->c2) + ShColW(m->c2);
        int y0 = ShRowY(m->r1);
        int y1 = ShRowY(m->r2) + QRefRowH(&g_sheet, m->r2);
        if (y1 < y0 + 4 || x1 < x0 + 4) continue;

        FillR(cr, x0, y0, x1 - x0, y1 - y0, 1, 1, 1);
        const wchar_t *t = QRefCell(&g_sheet, m->r1, m->c1);
        if (t && t[0]) ShCellText(cr, x0 + 6, y0, x1 - x0 - 12, y1 - y0, t);
        cairo_set_source_rgb(cr, CL_LINE);
        cairo_set_line_width(cr, 1);
        cairo_rectangle(cr, x0 + 0.5, y0 + 0.5, x1 - x0 - 1, y1 - y0 - 1);
        cairo_stroke(cr);
    }
}

static void DrawSheetView(void)
{
    cairo_t *cr = g_cr;
    int bl = ShBodyL(), bt = ShBodyT(), br = ShBodyR(), bb = ShBodyB();

    FillR(cr, 0, TOP_H, g_w, g_h - STATUS_H - TOP_H, CL_DESK);
    if (br - bl < 20 || bb - bt < 20) return;

    int fzr = QRefFrzR(&g_sheet), fzc = QRefFrzC(&g_sheet);
    int fzh = ShFrzH(), fzw = ShFrzW();

    /* ---- 四块格体 ---- */
    for (int rband = 0; rband < 2; rband++)
        for (int cband = 0; cband < 2; cband++)
        {
            int rlo = rband ? fzr : 0, rhi = rband ? g_sheet.rows : fzr;
            int clo = cband ? fzc : 0, chi = cband ? g_sheet.cols : fzc;
            if (rlo >= rhi || clo >= chi) continue;

            int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
            ShBandRect(rband, cband, &x0, &y0, &x1, &y1);
            if (x1 > br) x1 = br;
            if (y1 > bb) y1 = bb;
            if (x1 - x0 < 1 || y1 - y0 < 1) continue;

            cairo_save(cr);
            cairo_rectangle(cr, x0, y0, x1 - x0, y1 - y0);
            cairo_clip(cr);

            for (int r = rlo; r < rhi; r++)
            {
                if (QRefRowHidden(&g_sheet, r)) continue;
                int y = ShRowY(r);
                int rh = QRefRowH(&g_sheet, r);
                if (y > y1) break;
                if (y + rh < y0) continue;
                for (int c = clo; c < chi; c++)
                {
                    int x = ShColX(c), w = ShColW(c);
                    if (x > x1) break;
                    if (x + w < x0) continue;
                    int cur = (r == g_sheet.cr && c == g_sheet.cc);
                    FillR(cr, x, y, w, rh, cur ? 0.910 : 1.0, cur ? 0.929 : 1.0, cur ? 0.973 : 1.0);
                    int rv3 = QRefCellRev(&g_sheet, r, c);
                    if (rv3 == 1) FillR(cr, x, y, w, rh, 0.913, 0.969, 0.925);
                    else if (rv3 == 2) FillR(cr, x, y, w, rh, 0.988, 0.941, 0.937);
                    if (QRefCmtAt(&g_sheet, r, c) >= 0)
                    {
                        /* 3.2：有批注的格子右上角画个红三角 */
                        cairo_set_source_rgb(cr, 0.86, 0.25, 0.22);
                        cairo_move_to(cr, x + w - 7, y + 1);
                        cairo_line_to(cr, x + w - 1, y + 1);
                        cairo_line_to(cr, x + w - 1, y + 7);
                        cairo_close_path(cr);
                        cairo_fill(cr);
                    }
                    wchar_t dbuf[256];
                    const wchar_t *t = QRefDisp(&g_sheet, r, c, dbuf, 256);
                    if (t[0])
                    {
                        if (rv3 == 2)
                        {
                            ShCellTextC(cr, x, y, w, rh, t, 0.60, 0.58, 0.56);
                            int tw3 = ShPrefixW(t, (int)wcslen(t));
                            if (tw3 > w - 10) tw3 = w - 10;
                            cairo_set_source_rgb(cr, 0.69, 0.24, 0.24);
                            cairo_set_line_width(cr, 1.0);
                            cairo_move_to(cr, x + 5, y + rh / 2.0);
                            cairo_line_to(cr, x + 5 + tw3, y + rh / 2.0);
                            cairo_stroke(cr);
                        }
                        else ShCellText(cr, x, y, w, rh, t);
                    }
                    int il = 0;
                    const unsigned char *ib = QRefCellImagePtr(&g_sheet, r, c, &il);
                    if (ib && il > 0)
                    {
                        int iw = 0, ih = 0;
                        cairo_surface_t *ims = QCImgGet(ib, il, &iw, &ih);
                        if (ims && iw > 0 && ih > 0)
                        {
                            cairo_save(cr);
                            cairo_rectangle(cr, x + 1, y + 1, w - 1, rh - 1);
                            cairo_clip(cr);
                            QCImgFit(cr, ims, x, y, w, rh, 3);
                            cairo_restore(cr);
                        }
                    }
                }
            }
            /* 格线：横向跟着行，竖向跟着列 */
            for (int r = rlo; r <= rhi; r++)
            {
                int y = (r == g_sheet.rows) ? ShRowY(g_sheet.rows) : ShRowY(r);
                if (r != rlo && r != rhi && QRefRowHidden(&g_sheet, r)) continue;
                if (y < y0 || y > y1) { if (r == g_sheet.rows && y <= y1) {} else continue; }
                if (r == g_sheet.rows)
                {
                    int last = g_sheet.rows - 1;
                    while (last > 0 && QRefRowHidden(&g_sheet, last)) last--;
                    y = ShRowY(last) + QRefRowH(&g_sheet, last);
                }
                if (y < y0 || y > y1) continue;
                HLine(cr, x0, y, x1 - x0, 0.894, 0.875, 0.827);
            }
            for (int c = clo; c <= chi; c++)
            {
                int x = (c == g_sheet.cols) ? ShColX(c) : ShColX(c);
                if (x < x0 || x > x1) continue;
                cairo_set_source_rgb(cr, 0.894, 0.875, 0.827);
                cairo_set_line_width(cr, 1);
                cairo_move_to(cr, x + 0.5, y0);
                cairo_line_to(cr, x + 0.5, y1);
                cairo_stroke(cr);
            }
            cairo_restore(cr);
        }

    /* 冻结分界：往里压一条深一点的线，视觉上分开两块 */
    if (fzr > 0 && bt + fzh < bb)
    {
        HLine(cr, bl, bt + fzh, br - bl, 0.62, 0.66, 0.72);
        cairo_set_source_rgb(cr, 0.62, 0.66, 0.72);
        cairo_set_line_width(cr, 1);
        cairo_move_to(cr, bl, bt + fzh - 0.5);
        cairo_line_to(cr, br, bt + fzh - 0.5);
        cairo_stroke(cr);
    }
    if (fzc > 0 && bl + fzw < br)
    {
        cairo_set_source_rgb(cr, 0.62, 0.66, 0.72);
        cairo_set_line_width(cr, 1);
        cairo_move_to(cr, bl + fzw - 0.5, bt);
        cairo_line_to(cr, bl + fzw - 0.5, bb);
        cairo_stroke(cr);
    }

    /* ---- 当前格 + 光标 ---- */
    if (!QRefRowHidden(&g_sheet, g_sheet.cr))
    {
        int cx = ShColX(g_sheet.cc), cy = ShRowY(g_sheet.cr);
        int ch = QRefRowH(&g_sheet, g_sheet.cr);
        int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
        ShBandRect(g_sheet.cr < fzr ? 0 : 1, g_sheet.cc < fzc ? 0 : 1, &x0, &y0, &x1, &y1);
        cairo_save(cr);
        cairo_rectangle(cr, x0, y0, x1 - x0, y1 - y0);
        cairo_clip(cr);
        if (cx >= bl - 2 && cx < br && cy >= bt - 2 && cy < bb)
        {
            cairo_set_source_rgb(cr, CL_BLUE);
            cairo_set_line_width(cr, 2);
            cairo_rectangle(cr, cx + 1, cy + 1, ShColW(g_sheet.cc) - 2, ch - 2);
            cairo_stroke(cr);
            if (g_caretOn)
            {
                const wchar_t *t = QRefCell(&g_sheet, g_sheet.cr, g_sheet.cc);
                int px = ShPrefixW(t, g_sheet.ce);
                cairo_set_line_width(cr, 1.5);
                cairo_move_to(cr, cx + 5 + px + 0.5, cy + 4);
                cairo_line_to(cr, cx + 5 + px + 0.5, cy + ch - 4);
                cairo_stroke(cr);
            }
        }
        cairo_restore(cr);
    }

    /* ---- 列标 / 行号 ---- */
    FillR(cr, SH_PAD, TOP_H + SH_PAD, g_w - 2 * SH_PAD, SH_HDRH, 0.969, 0.957, 0.925);
    FillR(cr, SH_PAD, TOP_H + SH_PAD, SH_HDRW, g_h - STATUS_H - TOP_H - 2 * SH_PAD, 0.969, 0.957, 0.925);

    for (int cband = 0; cband < 2; cband++)
    {
        int clo = cband ? fzc : 0, chi = cband ? g_sheet.cols : fzc;
        if (clo >= chi) continue;
        cairo_save(cr);
        int hx0 = cband ? bl + fzw : SH_PAD;
        int hx1 = cband ? br : bl + fzw;
        cairo_rectangle(cr, hx0, TOP_H + SH_PAD, hx1 - hx0, SH_HDRH);
        cairo_clip(cr);
        for (int c = clo; c < chi; c++)
        {
            int x = ShColX(c), w = ShColW(c);
            if (x + w < hx0 || x > hx1) continue;
            int cur = (c == g_sheet.cc);
            if (cur) FillR(cr, x, TOP_H + SH_PAD, w, SH_HDRH, 0.910, 0.929, 0.973);
            char nm[4];
            ShColName(c, nm);
            MidText(cr, x, TOP_H + SH_PAD, w, SH_HDRH, 10, cur, nm,
                    cur ? 0.118 : 0.290, cur ? 0.227 : 0.318, cur ? 0.420 : 0.357);
            cairo_set_source_rgb(cr, 0.894, 0.875, 0.827);
            cairo_set_line_width(cr, 1);
            cairo_move_to(cr, x + 0.5, TOP_H + SH_PAD);
            cairo_line_to(cr, x + 0.5, TOP_H + SH_PAD + SH_HDRH);
            cairo_stroke(cr);
        }
        cairo_restore(cr);
    }

    for (int rband = 0; rband < 2; rband++)
    {
        int rlo = rband ? fzr : 0, rhi = rband ? g_sheet.rows : fzr;
        if (rlo >= rhi) continue;
        cairo_save(cr);
        int hy0 = rband ? bt + fzh : TOP_H + SH_PAD;
        int hy1 = rband ? bb : bt + fzh;
        cairo_rectangle(cr, SH_PAD, hy0, SH_HDRW, hy1 - hy0);
        cairo_clip(cr);
        for (int r = rlo; r < rhi; r++)
        {
            if (QRefRowHidden(&g_sheet, r)) continue;
            int y = ShRowY(r);
            int rh = QRefRowH(&g_sheet, r);
            if (y + rh < hy0 || y > hy1) continue;
            int cur = (r == g_sheet.cr);
            if (cur) FillR(cr, SH_PAD, y, SH_HDRW, rh, 0.910, 0.929, 0.973);
            char nm[12];
            snprintf(nm, sizeof(nm), "%d", r + 1);
            MidText(cr, SH_PAD, y, SH_HDRW - 8, rh, 10, cur, nm,
                    cur ? 0.118 : 0.290, cur ? 0.227 : 0.318, cur ? 0.420 : 0.357);
            HLine(cr, SH_PAD, y, SH_HDRW, 0.894, 0.875, 0.827);
        }
        cairo_restore(cr);
    }


    ShMergePaint(cr);

    /* 左上角 Q */
    FillR(cr, SH_PAD, TOP_H + SH_PAD, SH_HDRW, SH_HDRH, CL_BLUE);
    MidText(cr, SH_PAD, TOP_H + SH_PAD, SH_HDRW, SH_HDRH, 11, 1, "Q", 1, 1, 1);

    /* 外框 */
    cairo_set_source_rgb(cr, CL_LINE);
    cairo_set_line_width(cr, 1);
    cairo_rectangle(cr, SH_PAD + 0.5, TOP_H + SH_PAD + 0.5,
                    g_w - 2 * SH_PAD - 1, g_h - STATUS_H - TOP_H - 2 * SH_PAD - 1);
    cairo_stroke(cr);
}

static int ShHit(int mx, int my, int *rr, int *cc)
{
    int bl = ShBodyL(), bt = ShBodyT(), br = ShBodyR(), bb = ShBodyB();
    if (mx < bl || my < bt || mx >= br || my >= bb) return 0;

    int fzr = QRefFrzR(&g_sheet), fzh = ShFrzH();

    int r = -1, yacc = bt;
    if (my < bt + fzh)
    {
        for (int i = 0; i < fzr && i < g_sheet.rows; i++)
        {
            int rh = QRefRowH(&g_sheet, i);
            if (my >= yacc && my < yacc + rh) { r = i; break; }
            yacc += rh;
        }
    }
    if (r < 0)
    {
        yacc = bt + fzh - g_shScroll;
        for (int i = fzr; i < g_sheet.rows; i++)
        {
            if (QRefRowHidden(&g_sheet, i)) continue;
            int rh = QRefRowH(&g_sheet, i);
            if (my >= yacc && my < yacc + rh) { r = i; break; }
            yacc += rh;
        }
    }
    if (r < 0 || r >= g_sheet.rows) return 0;

    int c = -1, acc = 0;
    for (int i = 0; i < g_sheet.cols; i++)
    {
        int x = ShColX(i), w = ShColW(i);
        if (mx >= x && mx < x + w) { c = i; acc = x; break; }
    }
    if (c < 0) return 0;

    const wchar_t *t = QRefCell(&g_sheet, r, c);
    int len = QRefCellLen(&g_sheet, r, c);
    int best = 0, bestd = 1 << 30;
    for (int k = 0; k <= len; k++)
    {
        int px = ShPrefixW(t, k);
        int d = abs((mx - acc) - (px + 5));
        if (d < bestd) { bestd = d; best = k; }
    }
    *rr = r;
    *cc = c;
    g_sheet.ce = best;
    return 1;
}

static void ShAfterEdit(void)
{
    if (g_sheet.ce > QRefCellLen(&g_sheet, g_sheet.cr, g_sheet.cc))
        g_sheet.ce = QRefCellLen(&g_sheet, g_sheet.cr, g_sheet.cc);
    QRefRecalc(&g_sheet);         /* 1.2：公式跟着重算 */
    QCImgClear();                 /* 格子内容动了，缓存的解码图作废 */
    ShEnsureVisible();
    g_caretOn = 1;
}

/* 2.4：排序 / 筛选 / 冻结 */
static void ShSort(int asc)
{
    if (g_sheet.rows < 2) { Say("表里没几行，排不出顺序"); return; }
    if (!QRefSortRows(&g_sheet, g_sheet.cc, asc)) { Say("这一列排不了"); return; }
    if (QRefFrzR(&g_sheet) < 1) QRefSetFreeze(&g_sheet, 1, QRefFrzC(&g_sheet));  /* 有表头就冻上，排序不把它带着走 */
    g_sheet.dirty = 1;
    QRefFilter(&g_sheet, g_sheet.cc, NULL);   /* 排序把行换了位，旧筛选作废 */
    QCImgClear();
    ShEnsureVisible();
    Say(asc ? "按这一列升序排好了" : "按这一列降序排好了");
}

static void ShFilterAsk(void)
{
    g_promptId = X_SH_FILTER;
    g_promptTitle = "筛选这一列";
    g_promptHint = "输入关键字，只留包含它的行；留空回车就是取消筛选";
    snprintf(g_promptBuf, sizeof(g_promptBuf), "");
    Say("输入要保留的关键字，留空就是取消筛选");
}

static void ShFreezeToggle(void)
{
    if (QRefFrzR(&g_sheet) > 0 || QRefFrzC(&g_sheet) > 0)
    {
        QRefSetFreeze(&g_sheet, 0, 0);
        Say("冻结取消了");
    }
    else
    {
        QRefSetFreeze(&g_sheet, 1, 1);
        Say("首行首列冻住了，滚动时不动");
    }
    g_sheet.dirty = 1;
    g_shScroll = g_shScrollX = 0;
    ShEnsureVisible();
}

static void ShMove(int dr, int dc)
{
    int r = g_sheet.cr + dr, c = g_sheet.cc + dc;
    if (r < 0) r = 0;
    if (r >= g_sheet.rows) r = g_sheet.rows - 1;
    if (c < 0) c = 0;
    if (c >= g_sheet.cols) c = g_sheet.cols - 1;
    g_sheet.cr = r;
    g_sheet.cc = c;
    if (g_sheet.ce > QRefCellLen(&g_sheet, r, c)) g_sheet.ce = QRefCellLen(&g_sheet, r, c);
    ShAfterEdit();
}

static void ShJump(int back)
{
    int idx = g_sheet.cr * g_sheet.cols + g_sheet.cc + (back ? -1 : 1);
    if (idx < 0) idx = 0;
    if (idx >= g_sheet.rows * g_sheet.cols) idx = g_sheet.rows * g_sheet.cols - 1;
    g_sheet.cr = idx / g_sheet.cols;
    g_sheet.cc = idx % g_sheet.cols;
    g_sheet.ce = 0;
    ShAfterEdit();
}

/* 3.3：修订开时，动过的格子打「新增」标记 */
static void ShTouchL(void)
{
    if (!QRefTrack(&g_sheet)) return;
    if (QRefCellRev(&g_sheet, g_sheet.cr, g_sheet.cc) == 2) return;
    QRefRevMark(&g_sheet, g_sheet.cr, g_sheet.cc, 1);
}

static void ShCharW(wchar_t ch)
{
    wchar_t s[2] = { ch, 0 };
    QRefInsert(&g_sheet, g_sheet.cr, g_sheet.cc, g_sheet.ce, s, 1);
    g_sheet.ce++;
    ShTouchL();
    g_caretOn = 1;
    ShAfterEdit();
}

static void ShBack(void)
{
    if (g_sheet.ce > 0)
    {
        QRefErase(&g_sheet, g_sheet.cr, g_sheet.cc, g_sheet.ce - 1, 1);
        g_sheet.ce--;
        ShTouchL();
        ShAfterEdit();
    }
    else if (g_sheet.cc > 0 || g_sheet.cr > 0)
    {
        ShJump(1);
        g_sheet.ce = QRefCellLen(&g_sheet, g_sheet.cr, g_sheet.cc);
        ShAfterEdit();
    }
}

static void ShDel(void)
{
    if (g_sheet.ce < QRefCellLen(&g_sheet, g_sheet.cr, g_sheet.cc))
    {
        QRefErase(&g_sheet, g_sheet.cr, g_sheet.cc, g_sheet.ce, 1);
        ShTouchL();
        ShAfterEdit();
    }
}

/* 表格：往当前格塞一张图（行按列宽等比长高） */
static void ShInsertImage(const char *path)
{
    int n = 0;
    unsigned char *raw = QCReadFile(path, &n);
    if (!raw) { Say("这张图片读不进来（太大或格式不支持）"); return; }
    if (!QRefSetCellImage(&g_sheet, g_sheet.cr, g_sheet.cc, raw, n))
    {
        free(raw);
        Say("这一格放不下这张图片");
        return;
    }
    int iw = 0, ih = 0;
    cairo_surface_t *s = QCImgGet(raw, n, &iw, &ih);
    if (s && iw > 0 && ih > 0)
    {
        int aw = ShColW(g_sheet.cc) - 8;
        if (aw < 40) aw = 40;
        int want = (int)((double)aw * ih / iw) + 8;
        if (want > 600) want = 600;
        QRefSetRowH(&g_sheet, g_sheet.cr, want);
    }
    free(raw);
    ShAfterEdit();
    Say("图片放进格子了，这一行自动长高了");
}

static void ShDeleteImage(void)
{
    if (!QRefCellImagePtr(&g_sheet, g_sheet.cr, g_sheet.cc, NULL))
    {
        Say("这一格没有图片");
        return;
    }
    QRefClearCellImage(&g_sheet, g_sheet.cr, g_sheet.cc);
    QRefSetRowH(&g_sheet, g_sheet.cr, QREF_ROWH);
    ShAfterEdit();
    Say("格子里的图片删了");
}

/* Qref 模式切换 */
static void SheetMode(int on)
{
    if (on)
    {
        if (!g_sheetInit) { QRefInit(&g_sheet); g_sheetInit = 1; }
        g_pageTab = 1;
        if (!TabOn(g_tab)) g_tab = TAB_TBL;
    }
    else
    {
        g_pageTab = 0;
        g_tab = TAB_HOME;
        Relayout();
    }
    LayoutRibbon();
    Say(on ? "Qref 表格" : "回到文档");
}

/* 看前 4 字节判断是不是 ZIP（OOXML 系）：WPS 少数版本另存 .wps/.et/.dps 时会
   套一层 OOXML 壳，这时不能走 OLE2 解析，要改走 docx/xlsx/pptx。 */
static int FileIsZip(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    unsigned char h[4] = { 0, 0, 0, 0 };
    size_t n = fread(h, 1, 4, f);
    fclose(f);
    return n == 4 && h[0] == 'P' && h[1] == 'K' && h[2] == 3 && h[3] == 4;
}

/* WPS Office 从 2005 年起，.wps / .et / .dps 与 doc / xls / ppt 是同一套二进制
   （模板 .wpt / .ett / .dpt 同理），只是扩展名不同。这里做成别名，
   打开、保存、标题栏、另存为的既有判断全部自动认这三种。 */
static const char *ExtAliasWps(const char *e)
{
    if (!strcmp(e, ".wps") || !strcmp(e, ".wpt")) return ".doc";
    if (!strcmp(e, ".et")  || !strcmp(e, ".ett")) return ".xls";
    if (!strcmp(e, ".dps") || !strcmp(e, ".dpt")) return ".ppt";
    /* 2.2：老 Office 模板与同族后缀，容器和正体完全一样，做成别名最省事 */
    if (!strcmp(e, ".dot")) return ".doc";
    if (!strcmp(e, ".xlt")) return ".xls";
    if (!strcmp(e, ".pot")) return ".ppt";
    if (!strcmp(e, ".ott")) return ".odt";
    if (!strcmp(e, ".ots")) return ".ods";
    if (!strcmp(e, ".otp")) return ".odp";
    if (!strcmp(e, ".text")) return ".txt";
    if (!strcmp(e, ".mdown") || !strcmp(e, ".mkd")) return ".md";
    if (!strcmp(e, ".xhtml")) return ".html";
    return e;
}

static int ExtIs(const char *path, const char *ext)
{
    int L = (int)strlen(path), i = L - 1;
    while (i > 0 && path[i] != '.') i--;
    if (i <= 0 || path[i] != '.') return 0;
    char suf[16];
    int k = 0;
    for (; i < L && k < 15; i++)
    {
        char c = path[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        suf[k++] = c;
    }
    suf[k] = 0;
    char want[16];
    k = 0;
    for (int j = 0; ext[j] && k < 15; j++)
    {
        char c = ext[j];
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        want[k++] = c;
    }
    want[k] = 0;
    return strcmp(ExtAliasWps(suf), ExtAliasWps(want)) == 0;
}

/* 把扩展名换掉：老二进制只读导入后，保存落到自家格式，原文件一个字节都不动 */
static void SwapExt(char *path, const char *newext)
{
    int L = (int)strlen(path), i = L - 1;
    while (i > 0 && path[i] != '.' && path[i] != '/') i--;
    if (i > 0 && path[i] == '.')
    {
        path[i] = 0;
        strncat(path, newext, 1100 - strlen(path));
    }
    else strncat(path, newext, 1100 - strlen(path));
}

static int QrefIsPath(const char *path)
{
    return ExtIs(path, ".qref") || ExtIs(path, ".xlsx") || ExtIs(path, ".ods") ||
           ExtIs(path, ".fods") || ExtIs(path, ".xlsm") || ExtIs(path, ".xltx") ||
           ExtIs(path, ".xltm") || ExtIs(path, ".xlam") ||
           ExtIs(path, ".csv") || ExtIs(path, ".tsv") || ExtIs(path, ".json") ||
           ExtIs(path, ".xls") || ExtIs(path, ".xlsb") ||
           ExtIs(path, ".slk") || ExtIs(path, ".dif") || ExtIs(path, ".dbf") ||
           ExtIs(path, ".sxc") || ExtIs(path, ".wk1") || ExtIs(path, ".wk3") ||
           ExtIs(path, ".123");
}

static void QrefOpenPath(const char *path)
{
    QRef tmp;
    QRefInit(&tmp);
    /* 2.9：WPS 表格（.et / .ett），按容器认：Excel 97 二进制 / xlsx 壳 / 私有二进制提取 */
    {
        wchar_t wq[1024];
        U2W(path, wq, 1024);
        if (WpsIsSheetExt(wq))
        {
            if (!WpsSheetLoad(&tmp, wq))
            {
                QRefFree(&tmp);
                Say("这个 .et 认不出来（试过 Excel 97 二进制、xlsx 壳与私有二进制提取）");
                return;
            }
            if (g_sheetInit) QRefFree(&g_sheet);
            g_sheet = tmp;
            g_sheetInit = 1;
            snprintf(g_qrefPath, sizeof(g_qrefPath), "%s", path);
            g_shScroll = g_shScrollX = 0;
            SheetMode(1);
            Say("已打开 WPS 表格（.et，容器不变，Ctrl+S 存回）");
            return;
        }
    }
    if (ExtIs(path, ".xlsb"))
    {
        if (!XlsbLoadPath(&tmp, path))
        {
            QRefFree(&tmp);
            Say("这个 .xlsb 读不出来（只支持 Excel 二进制工作簿）");
            return;
        }
        if (g_sheetInit) QRefFree(&g_sheet);
        g_sheet = tmp;
        g_sheetInit = 1;
        snprintf(g_qrefPath, sizeof(g_qrefPath), "%s", path);
        g_shScroll = g_shScrollX = 0;
        SheetMode(1);
        Say("已导入 XLSB 二进制工作簿（只读，Ctrl+S 另存为 QREF / XLSX）");
        return;
    }
    if (ExtIs(path, ".xls") && FileIsZip(path))
    {
        if (!OOXlsxImport(&tmp, path))
        {
            QRefFree(&tmp);
            Say("这个文件看着像 OOXML 壳，但读不出来");
            return;
        }
        if (g_sheetInit) QRefFree(&g_sheet);
        g_sheet = tmp;
        g_sheetInit = 1;
        snprintf(g_qrefPath, sizeof(g_qrefPath), "%s", path);
        g_shScroll = g_shScrollX = 0;
        SheetMode(1);
        Say("已打开（WPS 的 OOXML 壳，按 xlsx 读的）");
        return;
    }
    if (ExtIs(path, ".xls"))
    {
        if (!OldBinLoadXls(&tmp, path))
        {
            QRefFree(&tmp);
            Say("这个 .xls 读不出来（只支持 Excel 97-2003）");
            return;
        }
        if (g_sheetInit) QRefFree(&g_sheet);
        g_sheet = tmp;
        g_sheetInit = 1;
        snprintf(g_qrefPath, sizeof(g_qrefPath), "%s", path);
        g_shScroll = g_shScrollX = 0;
        SheetMode(1);
        Say("已导入 Excel 97-2003（只读，Ctrl+S 另存为 QREF / XLSX）");
        return;
    }
    if (ExtIs(path, ".json"))
    {
        wchar_t jw[1024];
        U2W(path, jw, 1024);
        if (!JsonLoadSheet(&tmp, jw))
        {
            QRefFree(&tmp);
            Say("这个 JSON 读不出来（要数组：对象数组或二维数组）");
            return;
        }
        if (g_sheetInit) QRefFree(&g_sheet);
        g_sheet = tmp;
        g_sheetInit = 1;
        snprintf(g_qrefPath, sizeof(g_qrefPath), "%s", path);
        g_shScroll = g_shScrollX = 0;
        SheetMode(1);
        Say("已打开 JSON（按 Ctrl+S 存回 JSON）");
        return;
    }
    if (ExtIs(path, ".csv") || ExtIs(path, ".tsv"))
    {
        if (!QCsvLoad(&tmp, path, QCsvSepFor(path)))
        {
            QRefFree(&tmp);
            Say("这个 CSV / TSV 读不出来（空文件或编码不认识）");
            return;
        }
        if (g_sheetInit) QRefFree(&g_sheet);
        g_sheet = tmp;
        g_sheetInit = 1;
        snprintf(g_qrefPath, sizeof(g_qrefPath), "%s", path);
        g_shScroll = g_shScrollX = 0;
        SheetMode(1);
        char m[300];
        snprintf(m, sizeof(m), "已打开 %s（Ctrl+S 存回，一律 UTF-8 带 BOM）：%s",
                 ExtIs(path, ".tsv") ? "TSV" : "CSV", path);
        Say(m);
        return;
    }
    /* 2.2：SYLK / DIF / dBASE / StarOffice Calc / Lotus 1-2-3 */
    if (ExtIs(path, ".slk") || ExtIs(path, ".dif") || ExtIs(path, ".dbf") ||
        ExtIs(path, ".sxc") || ExtIs(path, ".wk1") || ExtIs(path, ".wk3") || ExtIs(path, ".123"))
    {
        wchar_t wp2[1024];
        U2W(path, wp2, 1024);
        int sok = 0, ro = 0;
        const char *nm = "表格";
        if (ExtIs(path, ".slk")) { sok = SlkLoad(&tmp, wp2); nm = "SYLK"; }
        else if (ExtIs(path, ".dif")) { sok = DifLoad(&tmp, wp2); nm = "DIF"; }
        else if (ExtIs(path, ".dbf")) { sok = DbfLoad(&tmp, wp2); nm = "dBASE"; }
        else if (ExtIs(path, ".sxc")) { sok = SxcLoad(&tmp, wp2); nm = "StarOffice Calc"; ro = 1; }
        else if (ExtIs(path, ".wk1")) { sok = LotusLoad(&tmp, wp2); nm = "Lotus 1-2-3"; ro = 1; }
        else if (ExtIs(path, ".wk3")) { sok = LotusLoad(&tmp, wp2); nm = "Lotus 1-2-3"; ro = 1; }
        else { sok = LotusLoad(&tmp, wp2); nm = "Lotus 1-2-3"; ro = 1; }
        if (!sok)
        {
            QRefFree(&tmp);
            char em[260];
            snprintf(em, sizeof(em), "这个 %s 表格读不出来（空文件、加密或损坏）", nm);
            Say(em);
            return;
        }
        if (g_sheetInit) QRefFree(&g_sheet);
        g_sheet = tmp;
        g_sheetInit = 1;
        snprintf(g_qrefPath, sizeof(g_qrefPath), "%s", path);
        g_shScroll = g_shScrollX = 0;
        SheetMode(1);
        char mm[320];
        if (ro) snprintf(mm, sizeof(mm), "已导入 %s（只读，Ctrl+S 另存为 QREF / XLSX）：%s", nm, path);
        else snprintf(mm, sizeof(mm), "已打开 %s（Ctrl+S 直接回写）：%s", nm, path);
        Say(mm);
        return;
    }
    int isXmlSheet = 0;
    if (ExtIs(path, ".xml"))
    {
        wchar_t wx[1024];
        U2W(path, wx, 1024);
        isXmlSheet = (XmlProbe(wx) == 2);
    }
    int isOoxlsx = ExtIs(path, ".xlsx") || ExtIs(path, ".xlsm") || ExtIs(path, ".xltx") ||
                   ExtIs(path, ".xltm") || ExtIs(path, ".xlam") || isXmlSheet;
    int isXlsx = isOoxlsx || ExtIs(path, ".ods") || ExtIs(path, ".fods");
    if (isXlsx)
    {
        wchar_t wp[1024];
        U2W(path, wp, 1024);
        if (!OFSheetOpen(&tmp, wp))
        {
            QRefFree(&tmp);
            Say("这个 .xlsx 读不出来（只支持 xlsx，老 .xls 不支持）");
            return;
        }
    }
    else if (!QRefLoad(&tmp, path))
    {
        QRefFree(&tmp);
        Say("这个 .qref 读不出来（只认 QREF 1）");
        return;
    }
    if (g_sheetInit) QRefFree(&g_sheet);
    g_sheet = tmp;
    g_sheetInit = 1;
    snprintf(g_qrefPath, sizeof(g_qrefPath), "%s", path);
    g_shScroll = g_shScrollX = 0;
    SheetMode(1);
    char m[560];
    snprintf(m, sizeof(m), isXlsx ? "已打开 XLSX（改动按 Ctrl+S 直接回写，原文件留 .bak）：%s" : "已打开表格：%s", path);
    /* 3.8：Excel 共享工作簿重存会断共享，别让人以为还连着 */
    if (isOoxlsx && OOXlsxWasShared())
        strncat(m, "；这份原来是 Excel 共享工作簿，本软件按普通工作簿重存，共享关系和合并记录会断开",
                sizeof(m) - strlen(m) - 1);
    /* 4.0：Excel 365 线程批注摊平成普通批注，回复关系不保留 */
    if (isOoxlsx && OOXlsxWasThreaded())
        strncat(m, "；这份用的是 Excel 365 线程批注，每条（含回复）已摊平成普通批注，回复关系不保留",
                sizeof(m) - strlen(m) - 1);
    Say(m);
}

static void QrefSavePath(const char *path0)
{
    char path[1200];
    snprintf(path, sizeof(path), "%s", path0);
    {
        wchar_t wq[1024];
        U2W(path, wq, 1024);
        if (WpsIsSheetExt(wq))   /* 2.9：WPS 表格，容器不变 */
        {
            BakUp(path);
            if (!WpsSheetSave(&g_sheet, wq))
            {
                Say("这个 .et 写不回去（私有二进制只读），请另存为 .xlsx / .qref");
                return;
            }
            snprintf(g_qrefPath, sizeof(g_qrefPath), "%s", path);
            g_sheet.dirty = 0;
            Say(ReviewAtRisk() ? "已存回 WPS 表格（.et，容器不变）；它的二进制容器放不下修订和一格多条批注，只保住了内容"
                               : "已存回 WPS 表格（.et，容器不变）");
            return;
        }
    }
    if (ExtIs(path, ".sxc") || ExtIs(path, ".wk1") || ExtIs(path, ".wk3") || ExtIs(path, ".123"))
    {
        Say("这个格式是只读导入（StarOffice Calc / Lotus 1-2-3），请另存为 .xlsx / .qref");
        return;
    }
    if (ExtIs(path, ".slk") || ExtIs(path, ".dif") || ExtIs(path, ".dbf"))
    {
        wchar_t wp2[1024];
        U2W(path, wp2, 1024);
        BakUp(path);
        int sok = ExtIs(path, ".slk") ? SlkSave(&g_sheet, wp2)
                : ExtIs(path, ".dif") ? DifSave(&g_sheet, wp2) : DbfSave(&g_sheet, wp2);
        if (!sok) { Say("这个交换格式写不进去，看看路径"); return; }
        snprintf(g_qrefPath, sizeof(g_qrefPath), "%s", path);
        g_sheet.dirty = 0;
        Say(ExtIs(path, ".slk") ? "已存回 SYLK（.slk）" : (ExtIs(path, ".dif") ? "已存回 DIF（.dif）" : "已存回 dBASE（.dbf）"));
        return;
    }
    if (ExtIs(path, ".xls"))
    {
        BakUp(path);
        if (!XlsWrite(&g_sheet, path)) { Say("Excel 97 写不进去，看看路径"); return; }
        snprintf(g_qrefPath, sizeof(g_qrefPath), "%s", path);
        g_sheet.dirty = 0;
        Say(ReviewAtRisk() ? "已存回 Excel 97-2003（.xls）；这个老格式放不下修订和一格多条批注，只保住了内容"
                           : "已存回 Excel 97-2003（.xls）");
        return;
    }
    if (ExtIs(path, ".xlsb"))
    {
        BakUp(path);
        if (!XlsbWrite(&g_sheet, path)) { Say("二进制工作簿写不进去，看看路径"); return; }
        snprintf(g_qrefPath, sizeof(g_qrefPath), "%s", path);
        g_sheet.dirty = 0;
        Say(ReviewAtRisk() ? "已存回二进制工作簿（.xlsb）；这个格式放不下修订和一格多条批注，只保住了内容"
                           : "已存回二进制工作簿（.xlsb）");
        return;
    }
    if (ExtIs(path, ".json"))
    {
        wchar_t wp[1024];
        U2W(path, wp, 1024);
        if (!JsonSaveSheet(&g_sheet, wp)) { Say("JSON 写不进去，看看路径"); return; }
        snprintf(g_qrefPath, sizeof(g_qrefPath), "%s", path);
        g_sheet.dirty = 0;
        Say("已存回 JSON");
        return;
    }
    if (ExtIs(path, ".csv") || ExtIs(path, ".tsv"))
    {
        if (!QCsvSave(&g_sheet, path, QCsvSepFor(path), 1)) { Say("CSV 写不进去，看看文件是不是只读或被占用"); return; }
        snprintf(g_qrefPath, sizeof(g_qrefPath), "%s", path);
        g_sheet.dirty = 0;
        char m[220];
        snprintf(m, sizeof(m), "已存回 %s：%s", ExtIs(path, ".tsv") ? "TSV" : "CSV", path);
        Say(m);
        return;
    }
    if (ExtIs(path, ".xlsx") || ExtIs(path, ".xlsm") || ExtIs(path, ".xltx") ||
        ExtIs(path, ".xltm") || ExtIs(path, ".xlam") || ExtIs(path, ".ods"))
    {
        wchar_t wp[1024];
        U2W(path, wp, 1024);
        if (!OFSheetSave(&g_sheet, wp)) { Say("表格回写失败，看看文件是不是被占用"); return; }
        snprintf(g_qrefPath, sizeof(g_qrefPath), "%s", path);
        g_sheet.dirty = 0;
        Say(ExtIs(path, ".ods") ? "已存成 ODS（原文件已备份为 .bak）" : "已回写 XLSX（原文件已备份为 .bak）");
        return;
    }
    if (!PathHasDotExt(path))
        strncat(path, ".qref", sizeof(path) - strlen(path) - 1);
    if (!QRefSave(&g_sheet, path)) { Say("保存失败，看看路径"); return; }
    snprintf(g_qrefPath, sizeof(g_qrefPath), "%s", path);
    g_sheet.dirty = 0;
    char m[220];
    snprintf(m, sizeof(m), "已保存表格：%s", path);
    Say(m);
}

static void QrefExportTxt(const char *path0)
{
    char path[1200];
    snprintf(path, sizeof(path), "%s", path0);
    if (!strstr(path, ".txt")) strncat(path, ".txt", sizeof(path) - strlen(path) - 1);
    if (!QRefTxtSave(&g_sheet, path)) { Say("导出失败"); return; }
    char m[220];
    snprintf(m, sizeof(m), "已导出 TSV：%s", path);
    Say(m);
}

/* ---------- QRSL 幻灯片视图 ---------- */

#define SL_LEFT  166
#define SL_RIGHT 214

static double SlFpx(int pt) { return pt * (96.0 / 72.0) * g_slScale; }

static void SlLayout(void)
{
    int aw = g_w - SL_LEFT - SL_RIGHT - 24;
    int ah = g_h - STATUS_H - TOP_H - 24;
    if (aw < 80) aw = 80;
    if (ah < 60) ah = 60;
    double sx = (double)aw / g_deck.w, sy = (double)ah / g_deck.h;
    g_slScale = sx < sy ? sx : sy;
    if (g_slScale <= 0.05) g_slScale = 0.05;
    int pw = (int)(g_deck.w * g_slScale), ph = (int)(g_deck.h * g_slScale);
    g_slOx = SL_LEFT + (aw - pw) / 2;
    g_slOy = TOP_H + 12 + (ah - ph) / 2;
}

static int SlLineOf(const QSlBox *b, int care, int *col)
{
    int line = 0, c = 0;
    for (int i = 0; i < care && i < b->len; i++)
    {
        if (b->t[i] == L'\n') { line++; c = 0; }
        else c++;
    }
    if (col) *col = c;
    return line;
}

static int SlLineWidth(const QSlBox *b, int line, int px, int bold)
{
    int s, e;
    QSlLineRange(b->t, b->len, line, &s, &e);
    wchar_t tmp[2048];
    int m = e - s;
    if (m > 2000) m = 2000;
    if (m > 0) memcpy(tmp, b->t + s, (size_t)m * sizeof(wchar_t));
    tmp[m] = 0;
    char u8[8192];
    W2U(tmp, u8, sizeof(u8));
    return UiTextW(g_cr, px, bold, u8);
}

/* 画一行字，按框内对齐摆 */
/* 1.9：基本形状的画法，颜色跟导出的 pptx 一致（蓝底深蓝边） */
static void SlDrawShape(cairo_t *cr, double x, double y, double w, double h, int kind,
                        unsigned int fill, unsigned int lns)
{
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    unsigned int fv = fill ? (fill & 0xFFFFFF) : 0x4A90D9;
    unsigned int lv = lns ? (lns & 0xFFFFFF) : 0x1F5C99;
    cairo_set_source_rgb(cr, ((fv >> 16) & 255) / 255.0, ((fv >> 8) & 255) / 255.0, (fv & 255) / 255.0);
    cairo_set_line_width(cr, 1.5);

    if (kind == 6)   /* 直线 */
    {
        cairo_move_to(cr, x, y + h / 2);
        cairo_line_to(cr, x + w, y + h / 2);
        cairo_set_source_rgb(cr, ((lv >> 16) & 255) / 255.0, ((lv >> 8) & 255) / 255.0, (lv & 255) / 255.0);
        cairo_stroke(cr);
        return;
    }
    if (kind == 4)   /* 椭圆 */
    {
        cairo_save(cr);
        cairo_translate(cr, x + w / 2, y + h / 2);
        cairo_scale(cr, w / 2, h / 2);
        cairo_arc(cr, 0, 0, 1, 0, 2 * 3.14159265358979);
        cairo_restore(cr);
        cairo_fill_preserve(cr);
    }
    else if (kind == 3)   /* 圆角矩形 */
    {
        double r = (w < h ? w : h) * 0.14;
        if (r > 18) r = 18;
        cairo_move_to(cr, x + r, y);
        cairo_line_to(cr, x + w - r, y);
        cairo_arc(cr, x + w - r, y + r, r, -1.5708, 0);
        cairo_line_to(cr, x + w, y + h - r);
        cairo_arc(cr, x + w - r, y + h - r, r, 0, 1.5708);
        cairo_line_to(cr, x + r, y + h);
        cairo_arc(cr, x + r, y + h - r, r, 1.5708, 3.14159);
        cairo_line_to(cr, x, y + r);
        cairo_arc(cr, x + r, y + r, r, 3.14159, 4.71239);
        cairo_close_path(cr);
        cairo_fill_preserve(cr);
    }
    else if (kind == 5)   /* 右箭头 */
    {
        double sh = h * 0.30;            /* 箭杆高 */
        double tw = w < h ? w * 0.32 : w * 0.30;  /* 箭头宽 */
        double y0 = y + (h - sh) / 2;
        cairo_move_to(cr, x, y0);
        cairo_line_to(cr, x + w - tw, y0);
        cairo_line_to(cr, x + w - tw, y);
        cairo_line_to(cr, x + w, y + h / 2);
        cairo_line_to(cr, x + w - tw, y + h);
        cairo_line_to(cr, x + w - tw, y0 + sh);
        cairo_line_to(cr, x, y0 + sh);
        cairo_close_path(cr);
        cairo_fill_preserve(cr);
    }
    else              /* 2 矩形 */
    {
        cairo_rectangle(cr, x, y, w, h);
        cairo_fill_preserve(cr);
    }
    cairo_set_source_rgb(cr, ((lv >> 16) & 255) / 255.0, ((lv >> 8) & 255) / 255.0, (lv & 255) / 255.0);
    cairo_stroke(cr);
}

static void SlDrawLine(cairo_t *cr, const QSlBox *b, double bx, double by,
                       double innerW, int line)
{
    int s, e;
    QSlLineRange(b->t, b->len, line, &s, &e);
    wchar_t tmp[2048];
    int m = e - s;
    if (m > 2000) m = 2000;
    if (m > 0) memcpy(tmp, b->t + s, (size_t)m * sizeof(wchar_t));
    tmp[m] = 0;
    char u8[8192];
    W2U(tmp, u8, sizeof(u8));

    int px = (int)SlFpx(b->pt);
    if (px < 6) px = 6;
    int tw = UiTextW(cr, px, b->bold, u8);
    double tx = bx;
    if (b->align == 1) tx = bx + (innerW - tw) / 2;
    else if (b->align == 2) tx = bx + innerW - tw;
    if (tx < bx) tx = bx;
    cairo_set_source_rgb(cr, CL_INK);
    UiText(cr, tx, by, px, b->bold, u8);
}

/* 画单元格里的光标（幻灯片里是文本框光标） */
static void SlDrawCaret(const QSlBox *b, double bx, double by, double innerW)
{
    int px = (int)SlFpx(b->pt);
    if (px < 6) px = 6;
    int col = 0;
    int line = SlLineOf(b, g_deck.care, &col);
    int s, e;
    QSlLineRange(b->t, b->len, line, &s, &e);
    if (g_deck.care > e) col = e - s;

    wchar_t pre[2048];
    int m = col;
    if (m > 2000) m = 2000;
    if (m > 0) memcpy(pre, b->t + s, (size_t)m * sizeof(wchar_t));
    pre[m] = 0;
    char u8[8192];
    W2U(pre, u8, sizeof(u8));
    int w = UiTextW(g_cr, px, b->bold, u8);

    int fw = SlLineWidth(b, line, px, b->bold);
    double off = 0;
    if (b->align == 1) off = (innerW - fw) / 2.0;
    else if (b->align == 2) off = innerW - fw;
    if (off < 0) off = 0;

    double lh = px * 1.3;
    double cx = bx + off + w, cy = by + line * lh;
    cairo_set_source_rgb(g_cr, CL_BLUE);
    cairo_set_line_width(g_cr, 1.6);
    cairo_move_to(g_cr, cx + 0.5, cy + 1);
    cairo_line_to(g_cr, cx + 0.5, cy + lh - 1);
    cairo_stroke(g_cr);
}

static void SlThumb(int i, cairo_t *cr)
{
    int x = 14, y = TOP_H + 38 + i * 96, w = 132, h = 74;
    if (y + h > g_h - STATUS_H - 8) return;
    g_slThumb[g_nslThumb].id = i;
    g_slThumb[g_nslThumb].x = x; g_slThumb[g_nslThumb].y = y;
    g_slThumb[g_nslThumb].w = w; g_slThumb[g_nslThumb].h = h;
    g_nslThumb++;

    FillR(cr, x, y, w, h, 1, 1, 1);
    if (i == g_deck.cur) cairo_set_source_rgb(cr, 0.118, 0.227, 0.420);
    else cairo_set_source_rgb(cr, 0.780, 0.773, 0.749);
    cairo_set_line_width(cr, i == g_deck.cur ? 2 : 1);
    cairo_rectangle(cr, x + 0.5, y + 0.5, w - 1, h - 1);
    cairo_stroke(cr);

    /* 页内示意：框按比例缩到缩略里 */
    const QSlPage *pg = &g_deck.p[i];
    double sc = (double)(w - 14) / g_deck.w;
    for (int k = 0; k < pg->nb; k++)
    {
        const QSlBox *b = &pg->b[k];
        FillR(cr, x + 6 + b->x * sc, y + 6 + b->y * sc,
              b->w * sc, b->h * sc, 0.96, 0.96, 0.94);
        if (b->kind == 1 && b->img && b->imgLen > 0)
        {
            int iw = 0, ih = 0;
            cairo_surface_t *s2 = QCImgGet(b->img, b->imgLen, &iw, &ih);
            if (s2)
            {
                cairo_save(cr);
                cairo_rectangle(cr, x + 6 + b->x * sc, y + 6 + b->y * sc,
                                b->w * sc, b->h * sc);
                cairo_clip(cr);
                QCImgFit(cr, s2, x + 6 + b->x * sc, y + 6 + b->y * sc,
                         b->w * sc, b->h * sc, 0);
                cairo_restore(cr);
            }
        }
    }
    char nm[16];
    snprintf(nm, sizeof(nm), "%d", i + 1);
    MidText(cr, x, y + h + 3, w, 16, 10, i == g_deck.cur, nm,
            i == g_deck.cur ? 0.118 : 0.478, i == g_deck.cur ? 0.227 : 0.502,
            i == g_deck.cur ? 0.420 : 0.537);
}

static void DrawSlideView(void)
{
    cairo_t *cr = g_cr;
    SlLayout();

    FillR(cr, 0, TOP_H, g_w, g_h - STATUS_H - TOP_H, CL_DESK);

    /* 左：页列表 */
    FillR(cr, 0, TOP_H, SL_LEFT, g_h - STATUS_H - TOP_H, 0.969, 0.957, 0.925);
    HLine(cr, SL_LEFT - 1, TOP_H, g_h - STATUS_H - TOP_H, CL_LINE);
    cairo_set_source_rgb(cr, CL_INK3);
    UiText(cr, 14, TOP_H + 12, 10, 0, "页面");
    g_nslThumb = 0;
    for (int i = 0; i < g_deck.np; i++) SlThumb(i, cr);

    /* 中：画布 */
    int pw = (int)(g_deck.w * g_slScale), ph = (int)(g_deck.h * g_slScale);
    cairo_set_source_rgba(cr, 0, 0, 0, 0.10);
    cairo_rectangle(cr, g_slOx + 3, g_slOy + 4, pw, ph);
    cairo_fill(cr);
    FillR(cr, g_slOx, g_slOy, pw, ph, 1, 1, 1);
    cairo_set_source_rgb(cr, 0.780, 0.773, 0.749);
    cairo_set_line_width(cr, 1);
    cairo_rectangle(cr, g_slOx - 0.5, g_slOy - 0.5, pw + 1, ph + 1);
    cairo_stroke(cr);

    const QSlPage *pg = &g_deck.p[g_deck.cur];
    for (int k = 0; k < pg->nb; k++)
    {
        const QSlBox *b = &pg->b[k];
        double bxx = g_slOx + b->x * g_slScale;
        double byy = g_slOy + b->y * g_slScale;
        double bww = b->w * g_slScale, bhh = b->h * g_slScale;

        if (b->kind == 1)
        {
            /* 图片框：等比塞进框里 */
            if (b->img && b->imgLen > 0)
            {
                int iw = 0, ih = 0;
                cairo_surface_t *s2 = QCImgGet(b->img, b->imgLen, &iw, &ih);
                if (s2)
                {
                    cairo_save(cr);
                    cairo_rectangle(cr, bxx, byy, bww, bhh);
                    cairo_clip(cr);
                    QCImgFit(cr, s2, bxx, byy, bww, bhh, 0);
                    cairo_restore(cr);
                }
            }
            else
            {
                FillR(cr, bxx, byy, bww, bhh, 0.93, 0.92, 0.89);
            }
            if (k == g_deck.cb)
            {
                cairo_set_source_rgb(cr, CL_BLUE);
                cairo_set_line_width(cr, 1.5);
                cairo_set_dash(cr, (double[]){ 5, 4 }, 2, 0);
                cairo_rectangle(cr, bxx + 0.5, byy + 0.5, bww - 1, bhh - 1);
                cairo_stroke(cr);
                cairo_set_dash(cr, NULL, 0, 0);
            }
            continue;
        }

        if (b->kind >= 2 && b->kind <= 6)
        {
            SlDrawShape(cr, bxx, byy, bww, bhh, b->kind, b->fill, b->ln);
            if (k == g_deck.cb)
            {
                cairo_set_source_rgb(cr, CL_BLUE);
                cairo_set_line_width(cr, 1.5);
                cairo_set_dash(cr, (double[]){ 5, 4 }, 2, 0);
                cairo_rectangle(cr, bxx + 0.5, byy + 0.5, bww - 1, bhh - 1);
                cairo_stroke(cr);
                cairo_set_dash(cr, NULL, 0, 0);
            }
            if (!b->t || b->len <= 0) continue;
        }

        double bx = g_slOx + b->x * g_slScale + 10 * g_slScale;
        double by = g_slOy + b->y * g_slScale + 8 * g_slScale;
        double innerW = (b->w - 20) * g_slScale;
        int px = (int)SlFpx(b->pt);
        if (px < 6) px = 6;
        double lh = px * 1.3;
        int nl = QSlLineCount(b->t, b->len);

        cairo_save(cr);
        cairo_rectangle(cr, g_slOx + b->x * g_slScale, g_slOy + b->y * g_slScale,
                        b->w * g_slScale, b->h * g_slScale);
        cairo_clip(cr);
        for (int ln = 0; ln < nl; ln++)
            SlDrawLine(cr, b, bx, by + ln * lh, innerW, ln);
        if (k == g_deck.cb && g_caretOn) SlDrawCaret(b, bx, by, innerW);
        cairo_restore(cr);

        if (k == g_deck.cb)
        {
            cairo_set_source_rgb(cr, CL_BLUE);
            cairo_set_line_width(cr, 1.5);
            cairo_set_dash(cr, (double[]){ 5, 4 }, 2, 0);
            cairo_rectangle(cr, g_slOx + b->x * g_slScale + 0.5,
                            g_slOy + b->y * g_slScale + 0.5,
                            b->w * g_slScale - 1, b->h * g_slScale - 1);
            cairo_stroke(cr);
            cairo_set_dash(cr, NULL, 0, 0);
        }
    }

    /* 右：属性 */
    int rx = g_w - SL_RIGHT;
    FillR(cr, rx, TOP_H, SL_RIGHT, g_h - STATUS_H - TOP_H, CL_PAPER);
    HLine(cr, rx, TOP_H, g_h - STATUS_H - TOP_H, CL_LINE);

    const QSlBox *cb = &pg->b[g_deck.cb];
    g_nslRb = 0;
    int isPic = (cb->kind == 1);

    cairo_set_source_rgb(cr, CL_INK);
    UiText(cr, rx + 16, TOP_H + 14, 12, 1, isPic ? "图片" : "文本框");
    cairo_set_source_rgb(cr, CL_INK3);
    char info[128];
    snprintf(info, sizeof(info), "第 %d 页 / 共 %d 页 · 第 %d 个框",
             g_deck.cur + 1, g_deck.np, g_deck.cb + 1);
    UiText(cr, rx + 16, TOP_H + 34, 10, 0, info);

    if (isPic)
    {
        int iw = 0, ih = 0;
        QCImgGet(cb->img, cb->imgLen, &iw, &ih);
        char s2[96];
        snprintf(s2, sizeof(s2), "%d × %d px", iw, ih);
        UiText(cr, rx + 16, TOP_H + 60, 10, 0, s2);
        snprintf(s2, sizeof(s2), "框大小 %d × %d", cb->w, cb->h);
        UiText(cr, rx + 16, TOP_H + 78, 10, 0, s2);

        struct SlHot *p1 = &g_slRb[g_nslRb++];
        p1->id = X_SL_FIT; p1->x = rx + 16; p1->y = TOP_H + 104; p1->w = 170; p1->h = 30;
        RoundR(cr, p1->x, p1->y, p1->w, p1->h, 5, 0.118, 0.227, 0.420, 1);
        MidText(cr, p1->x, p1->y, p1->w, p1->h, 11, 1, "铺满画布", 1, 1, 1);

        struct SlHot *p2 = &g_slRb[g_nslRb++];
        p2->id = X_SL_BIG; p2->x = rx + 16; p2->y = TOP_H + 140; p2->w = 82; p2->h = 28;
        RoundR(cr, p2->x, p2->y, p2->w, p2->h, 5, CL_SOFT, 1);
        MidText(cr, p2->x, p2->y, p2->w, p2->h, 10, 0, "放大 10%", 0.290, 0.318, 0.357);

        struct SlHot *p3 = &g_slRb[g_nslRb++];
        p3->id = X_SL_SMALL; p3->x = rx + 104; p3->y = TOP_H + 140; p3->w = 82; p3->h = 28;
        RoundR(cr, p3->x, p3->y, p3->w, p3->h, 5, CL_SOFT, 1);
        MidText(cr, p3->x, p3->y, p3->w, p3->h, 10, 0, "缩小 10%", 0.290, 0.318, 0.357);

        struct SlHot *p4 = &g_slRb[g_nslRb++];
        p4->id = X_SL_DELIMG; p4->x = rx + 16; p4->y = TOP_H + 252; p4->w = 170; p4->h = 30;
        RoundR(cr, p4->x, p4->y, p4->w, p4->h, 5, CL_SOFT, 1);
        MidText(cr, p4->x, p4->y, p4->w, p4->h, 11, 0, "删除这张图片", 0.290, 0.318, 0.357);
        return;
    }

    cairo_set_source_rgb(cr, CL_INK3);
    UiText(cr, rx + 16, TOP_H + 66, 10, 0, "字号");
    RoundR(cr, rx + 16, TOP_H + 84, 96, 26, 5, CL_SOFT, 1);
    char sz[24];
    snprintf(sz, sizeof(sz), "%d pt", cb->pt);
    MidText(cr, rx + 16, TOP_H + 84, 96, 26, 11, 0, sz, 0.106, 0.133, 0.173);
    struct SlHot *h1 = &g_slRb[g_nslRb++];
    h1->id = X_SL_SZDN; h1->x = rx + 120; h1->y = TOP_H + 84; h1->w = 30; h1->h = 26;
    RoundR(cr, h1->x, h1->y, h1->w, h1->h, 5, CL_SOFT, 1);
    MidText(cr, h1->x, h1->y, h1->w, h1->h, 13, 1, "−", 0.290, 0.318, 0.357);
    struct SlHot *h2 = &g_slRb[g_nslRb++];
    h2->id = X_SL_SZUP; h2->x = rx + 156; h2->y = TOP_H + 84; h2->w = 30; h2->h = 26;
    RoundR(cr, h2->x, h2->y, h2->w, h2->h, 5, CL_SOFT, 1);
    MidText(cr, h2->x, h2->y, h2->w, h2->h, 13, 1, "+", 0.290, 0.318, 0.357);

    cairo_set_source_rgb(cr, CL_INK3);
    UiText(cr, rx + 16, TOP_H + 126, 10, 0, "字重");
    struct SlHot *h3 = &g_slRb[g_nslRb++];
    h3->id = X_SL_BOLD; h3->x = rx + 16; h3->y = TOP_H + 144; h3->w = 64; h3->h = 26;
    if (cb->bold) RoundR(cr, h3->x, h3->y, h3->w, h3->h, 5, 0.118, 0.227, 0.420, 1);
    else RoundR(cr, h3->x, h3->y, h3->w, h3->h, 5, 0.929, 0.910, 0.863, 1);
    MidText(cr, h3->x, h3->y, h3->w, h3->h, 11, 1, "B 加粗",
            cb->bold ? 1 : 0.290, cb->bold ? 1 : 0.318, cb->bold ? 1 : 0.357);

    cairo_set_source_rgb(cr, CL_INK3);
    UiText(cr, rx + 16, TOP_H + 186, 10, 0, "对齐");
    for (int i = 0; i < 3; i++)
    {
        struct SlHot *hb = &g_slRb[g_nslRb++];
        hb->id = (i == 0) ? X_SL_AL : (i == 1) ? X_SL_AC : X_SL_AR;
        hb->x = rx + 16 + i * 56;
        hb->y = TOP_H + 204;
        hb->w = 48;
        hb->h = 28;
        int on = (cb->align == i);
        if (on) RoundR(cr, hb->x, hb->y, hb->w, hb->h, 5, 0.118, 0.227, 0.420, 1);
        else RoundR(cr, hb->x, hb->y, hb->w, hb->h, 5, 0.929, 0.910, 0.863, 1);
        MidText(cr, hb->x, hb->y, hb->w, hb->h, 10, on,
                i == 0 ? "左" : i == 1 ? "中" : "右",
                on ? 1 : 0.290, on ? 1 : 0.318, on ? 1 : 0.357);
    }

    struct SlHot *h4 = &g_slRb[g_nslRb++];
    h4->id = X_SL_DELBOX;
    h4->x = rx + 16; h4->y = TOP_H + 270; h4->w = 170; h4->h = 30;
    RoundR(cr, h4->x, h4->y, h4->w, h4->h, 5, CL_SOFT, 1);
    MidText(cr, h4->x, h4->y, h4->w, h4->h, 11, 0, "删除这个文本框", 0.290, 0.318, 0.357);
}

static int SlDeckPt(int vx, int vy, int *dx, int *dy)
{
    if (vx < g_slOx || vy < g_slOy) return 0;
    if (vx > g_slOx + g_deck.w * g_slScale) return 0;
    if (vy > g_slOy + g_deck.h * g_slScale) return 0;
    *dx = (int)((vx - g_slOx) / g_slScale);
    *dy = (int)((vy - g_slOy) / g_slScale);
    return 1;
}

static int SlHitBox(int dx, int dy)
{
    const QSlPage *pg = &g_deck.p[g_deck.cur];
    for (int k = pg->nb - 1; k >= 0; k--)
    {
        const QSlBox *b = &pg->b[k];
        if (dx >= b->x && dx <= b->x + b->w && dy >= b->y && dy <= b->y + b->h)
            return k;
    }
    return -1;
}

/* 点进框里，光标落到最近的字缝 */
static void SlCaretFromPoint(const QSlBox *b, int dx, int dy, int px)
{
    double innerW = b->w - 20;
    double lh = px * 1.3;
    int nl = QSlLineCount(b->t, b->len);
    int line = (int)((dy - b->y - 8) / lh);
    if (line < 0) line = 0;
    if (line >= nl) line = nl - 1;

    int s, e;
    QSlLineRange(b->t, b->len, line, &s, &e);
    int fw = SlLineWidth(b, line, px, b->bold);
    double off = 0;
    if (b->align == 1) off = (innerW - fw) / 2.0;
    else if (b->align == 2) off = innerW - fw;
    if (off < 0) off = 0;
    double rel = dx - b->x - 10 - off;

    int best = 0, bestd = 1 << 30;
    for (int k = 0; k <= e - s; k++)
    {
        wchar_t pre[2048];
        int m = k;
        if (m > 2000) m = 2000;
        if (m > 0) memcpy(pre, b->t + s, (size_t)m * sizeof(wchar_t));
        pre[m] = 0;
        char u8[8192];
        W2U(pre, u8, sizeof(u8));
        int w = UiTextW(g_cr, px, b->bold, u8);
        int d = (int)(rel - w);
        if (d < 0) d = -d;
        if (d < bestd) { bestd = d; best = k; }
    }
    g_deck.care = s + best;
}

static void SlEnsure(void)
{
    if (g_deck.cur < 0) g_deck.cur = 0;
    if (g_deck.cur >= g_deck.np) g_deck.cur = g_deck.np - 1;
    const QSlPage *pg = &g_deck.p[g_deck.cur];
    if (g_deck.cb < 0) g_deck.cb = 0;
    if (g_deck.cb >= pg->nb) g_deck.cb = pg->nb - 1;
    int L = QSlBoxLen(&g_deck, g_deck.cur, g_deck.cb);
    if (g_deck.care > L) g_deck.care = L;
    if (g_deck.care < 0) g_deck.care = 0;
}

static void SlideMode(int on)
{
    if (on)
    {
        if (!g_deckInit) { QSlInit(&g_deck); g_deckInit = 1; }
        g_pageTab = 2;
        if (!TabOn(g_tab)) g_tab = TAB_TBL;
        SlEnsure();
    }
    else
    {
        g_pageTab = 0;
        g_tab = TAB_HOME;
        Relayout();
    }
    LayoutRibbon();
    Say(on ? "QRSL 幻灯片" : "回到文档");
}

static int QslIsPath(const char *path)
{
    return ExtIs(path, ".qrsl") || ExtIs(path, ".pptx") || ExtIs(path, ".pptm") ||
           ExtIs(path, ".potx") || ExtIs(path, ".potm") || ExtIs(path, ".ppsx") ||
           ExtIs(path, ".ppsm") || ExtIs(path, ".ppam") || ExtIs(path, ".sldx") ||
           ExtIs(path, ".sldm") || ExtIs(path, ".odp") || ExtIs(path, ".fodp") ||
           ExtIs(path, ".ppt") || ExtIs(path, ".sxi");
}

static void QslOpenPath(const char *path)
{
    QSl tmp;
    QSlInit(&tmp);
    /* 2.9：WPS 演示（.dps / .dpt），按容器认：PPT 97 二进制 / pptx 壳 */
    {
        wchar_t wq[1024];
        U2W(path, wq, 1024);
        if (WpsIsDeckExt(wq))
        {
            if (!WpsDeckLoad(&tmp, wq))
            {
                QSlFree(&tmp);
                Say("这个 .dps 认不出来（试过 PPT 97 二进制与 pptx 壳）");
                return;
            }
            if (g_deckInit) QSlFree(&g_deck);
            g_deck = tmp;
            g_deckInit = 1;
            snprintf(g_deckPath, sizeof(g_deckPath), "%s", path);
            g_deck.cur = 0;
            g_deck.cb = 0;
            g_deck.care = 0;
            SlideMode(1);
            Say("已打开 WPS 演示（.dps，容器不变，Ctrl+S 存回）");
            return;
        }
    }
    int isPptBin = ExtIs(path, ".ppt");
    if (isPptBin && FileIsZip(path))
    {
        if (!OOPptxImport(&tmp, path))
        {
            QSlFree(&tmp);
            Say("这个文件看着像 OOXML 壳，但读不出来");
            return;
        }
        isPptBin = 0;      /* 后面按 pptx 处理，保存也回写 pptx 条目 */
    }
    else if (isPptBin)
    {
        if (!OldBinLoadPpt(&tmp, path))
        {
            QSlFree(&tmp);
            Say("这个 .ppt 读不出来（只支持 PowerPoint 97-2003）");
            return;
        }
    }
    int isPptx = ExtIs(path, ".pptx") || ExtIs(path, ".pptm") || ExtIs(path, ".potx") ||
                 ExtIs(path, ".potm") || ExtIs(path, ".ppsx") || ExtIs(path, ".ppsm") ||
                 ExtIs(path, ".ppam") || ExtIs(path, ".sldx") || ExtIs(path, ".sldm") ||
                 ExtIs(path, ".odp") || ExtIs(path, ".fodp");
    if (isPptBin)
    {
        /* 上面已经导进来了，这里什么都不做 */
    }
    else if (isPptx || ExtIs(path, ".sxi"))
    {
        wchar_t wp[1024];
        U2W(path, wp, 1024);
        if (!OFDeckOpen(&tmp, wp))
        {
            QSlFree(&tmp);
            Say("这个 .pptx 读不出来（只支持 pptx）");
            return;
        }
    }
    else if (!QSlLoad(&tmp, path))
    {
        QSlFree(&tmp);
        Say("这个 .qrsl 打不开（只认 QRSL 1）");
        return;
    }
    if (g_deckInit) QSlFree(&g_deck);
    g_deck = tmp;
    g_deckInit = 1;
    snprintf(g_deckPath, sizeof(g_deckPath), "%s", path);
    g_deck.cur = 0;
    g_deck.cb = 0;
    g_deck.care = 0;
    SlideMode(1);
    char m[300];
    if (isPptBin)
        snprintf(m, sizeof(m), "已导入 PowerPoint 97-2003（%d 页，只读，Ctrl+S 另存）：%s", g_deck.np, path);
    else if (isPptx)
        snprintf(m, sizeof(m), "已打开 PPTX（%d 页，Ctrl+S 直接回写，原文件留 .bak）：%s", g_deck.np, path);
    else
        snprintf(m, sizeof(m), "已打开幻灯片：%s（%d 页）", path, g_deck.np);
    Say(m);
}

static void QslSavePath(const char *path0)
{
    char path[1200];
    snprintf(path, sizeof(path), "%s", path0);
    {
        wchar_t wq[1024];
        U2W(path, wq, 1024);
        if (WpsIsDeckExt(wq))   /* 2.9：WPS 演示，容器不变 */
        {
            BakUp(path);
            if (!WpsDeckSave(&g_deck, wq))
            {
                Say("这个 .dps 写不回去（认不出容器），请另存为 .pptx / .qrsl");
                return;
            }
            snprintf(g_deckPath, sizeof(g_deckPath), "%s", path);
            g_deck.dirty = 0;
            Say("已存回 WPS 演示（.dps，容器不变）");
            return;
        }
    }
    if (ExtIs(path, ".sxi"))
    {
        Say("StarOffice Impress 是只读导入，请另存为 .pptx / .qrsl");
        return;
    }
    if (ExtIs(path, ".ppt"))
    {
        BakUp(path);
        {   /* 先走编辑式回写：原文件的母版、图片、色块、坐标一律不动，只替换文字 */
            int pr = PptPatchSave(path, &g_deck);
            if (pr == 0) { Say("已存回 PowerPoint 97-2003（版式、位置、字号原样保留）"); return; }
            if (!PptWrite(&g_deck, path)) { Say("PowerPoint 97 写不进去，看看路径"); return; }
        }
        snprintf(g_deckPath, sizeof(g_deckPath), "%s", path);
        g_deck.dirty = 0;
        Say("已存回 PowerPoint 97-2003（.ppt）");
        return;
    }
    if (ExtIs(path, ".pptx") || ExtIs(path, ".pptm") || ExtIs(path, ".potx") ||
        ExtIs(path, ".potm") || ExtIs(path, ".ppsx") || ExtIs(path, ".ppsm") ||
        ExtIs(path, ".ppam") || ExtIs(path, ".sldx") || ExtIs(path, ".sldm") ||
        ExtIs(path, ".odp"))
    {
        wchar_t wp[1024];
        U2W(path, wp, 1024);
        if (!OFDeckSave(&g_deck, wp)) { Say("幻灯片回写失败，看看文件是不是被占用"); return; }
        snprintf(g_deckPath, sizeof(g_deckPath), "%s", path);
        g_deck.dirty = 0;
        Say(ExtIs(path, ".odp") ? "已存成 ODP（原文件已备份为 .bak）" : "已回写 PPTX（原文件已备份为 .bak）");
        return;
    }
    if (!PathHasDotExt(path))
        strncat(path, ".qrsl", sizeof(path) - strlen(path) - 1);
    if (!QSlSave(&g_deck, path)) { Say("保存失败，看看路径"); return; }
    snprintf(g_deckPath, sizeof(g_deckPath), "%s", path);
    g_deck.dirty = 0;
    char m[260];
    snprintf(m, sizeof(m), "已保存幻灯片：%s", path);
    Say(m);
}

/* ---------- 幻灯片插图 ---------- */

static int SlCurIsPic(void)
{
    const QSlPage *pg = &g_deck.p[g_deck.cur];
    if (g_deck.cb < 0 || g_deck.cb >= pg->nb) return 0;
    return QSlBoxIsImage(&g_deck, g_deck.cur, g_deck.cb);
}

/* 最大占画布 84% 宽、78% 高，小图不放大 */
static void SlFitSize(int iw, int ih, int *bw, int *bh)
{
    if (iw <= 0 || ih <= 0) { *bw = 320; *bh = 240; return; }
    double maxW = g_deck.w * 0.84, maxH = g_deck.h * 0.78;
    double sc = 1.0;
    if (iw > maxW) sc = maxW / iw;
    if (ih * sc > maxH) sc = maxH / ih;
    *bw = (int)(iw * sc);
    *bh = (int)(ih * sc);
    if (*bw < 24) *bw = 24;
    if (*bh < 24) *bh = 24;
}

static void SlInsertImage(const char *path)
{
    int n = 0;
    unsigned char *raw = QCReadFile(path, &n);
    if (!raw) { Say("这张图片读不进来（太大或格式不支持）"); return; }
    int iw = 0, ih = 0;
    cairo_surface_t *s = QCImgGet(raw, n, &iw, &ih);
    if (!s) { free(raw); Say("这张图解不开（PNG / JPEG / BMP 才行）"); return; }
    int bw = 0, bh = 0;
    SlFitSize(iw, ih, &bw, &bh);
    int bx = (g_deck.w - bw) / 2, by = (g_deck.h - bh) / 2;
    int k = QSlAddImageBox(&g_deck, g_deck.cur, raw, n, bx, by, bw, bh);
    free(raw);
    if (k < 0) { Say("这一页放不下更多框了"); return; }
    g_deck.cb = k;
    g_deck.care = 0;
    g_deck.dirty = 1;
    QCImgClear();
    SlEnsure();
    Say("图片放进这一页了");
}

static void SlDeleteImage(void)
{
    if (!SlCurIsPic()) { Say("当前选的不是图片"); return; }
    const QSlPage *pg = &g_deck.p[g_deck.cur];
    QSlDelBox(&g_deck, g_deck.cur, g_deck.cb);
    if (g_deck.cb >= pg->nb) g_deck.cb = pg->nb - 1;
    if (g_deck.cb < 0) g_deck.cb = 0;
    g_deck.care = 0;
    g_deck.dirty = 1;
    QCImgClear();
    SlEnsure();
    Say("删掉这张图片了");
}

static QSlBox *SlCurBox(void)
{
    const QSlPage *pg = &g_deck.p[g_deck.cur];
    if (g_deck.cb < 0 || g_deck.cb >= pg->nb) return NULL;
    return &((QSlPage *)pg)->b[g_deck.cb];
}

static void SlFitImage(void)
{
    QSlBox *b = SlCurBox();
    if (!b || b->kind != 1) { Say("当前选的不是图片"); return; }
    b->x = 20;
    b->y = 20;
    b->w = g_deck.w - 40;
    b->h = g_deck.h - 40;
    g_deck.dirty = 1;
    Say("图片铺满画布");
}

static void SlScaleImage(int pct)
{
    QSlBox *b = SlCurBox();
    if (!b || b->kind != 1) { Say("当前选的不是图片"); return; }
    int nw = b->w * pct / 100, nh = b->h * pct / 100;
    if (nw < 24) nw = 24;
    if (nh < 24) nh = 24;
    if (nw > g_deck.w * 2) nw = g_deck.w * 2;
    if (nh > g_deck.h * 2) nh = g_deck.h * 2;
    int cx = b->x + b->w / 2, cy = b->y + b->h / 2;
    b->w = nw;
    b->h = nh;
    b->x = cx - nw / 2;
    b->y = cy - nh / 2;
    g_deck.dirty = 1;
    char m[64];
    snprintf(m, sizeof(m), "图片框 %d × %d", nw, nh);
    Say(m);
}

static void SlCharW(wchar_t ch)
{
    if (SlCurIsPic()) return;
    wchar_t s2[2] = { ch, 0 };
    QSlInsert(&g_deck, g_deck.cur, g_deck.cb, g_deck.care, s2, 1);
    g_deck.care++;
    g_caretOn = 1;
    SlEnsure();
}

static void SlMoveCaret(int dir)
{
    int L = QSlBoxLen(&g_deck, g_deck.cur, g_deck.cb);
    g_deck.care += dir;
    if (g_deck.care < 0) g_deck.care = 0;
    if (g_deck.care > L) g_deck.care = L;
    g_caretOn = 1;
}

static void SlMoveV(int dir)
{
    const QSlBox *b = &g_deck.p[g_deck.cur].b[g_deck.cb];
    int col = 0;
    int line = SlLineOf(b, g_deck.care, &col);
    int nl = QSlLineCount(b->t, b->len);
    int to = line + dir;
    if (to < 0 || to >= nl)
    {
        /* 出了框就换框 */
        int nb = g_deck.p[g_deck.cur].nb;
        int k = g_deck.cb + dir;
        if (k >= 0 && k < nb)
        {
            g_deck.cb = k;
            g_deck.care = 0;
            SlEnsure();
            g_caretOn = 1;
        }
        return;
    }
    int s, e;
    QSlLineRange(b->t, b->len, to, &s, &e);
    int c = col;
    if (c > e - s) c = e - s;
    g_deck.care = s + c;
    g_caretOn = 1;
}

static void SlKey(XKeyEvent *ke, KeySym ks, int shift, int ctrl)
{
    (void)shift;
    if (ctrl)
    {
        switch (ks)
        {
        case XK_s: case XK_S: RunButton(B_SAVE); return;
        case XK_o: case XK_O: RunButton(B_OPEN); return;
        case XK_n: case XK_N: RunButton(X_SL_NEW); return;
        }
        return;
    }

    switch (ks)
    {
    case XK_Left:   SlMoveCaret(-1); return;
    case XK_Right:  SlMoveCaret(1); return;
    case XK_Up:     SlMoveV(-1); return;
    case XK_Down:   SlMoveV(1); return;
    case XK_Home:
    {
        const QSlBox *b = &g_deck.p[g_deck.cur].b[g_deck.cb];
        int col;
        int line = SlLineOf(b, g_deck.care, &col);
        int s, e;
        QSlLineRange(b->t, b->len, line, &s, &e);
        g_deck.care = s;
        g_caretOn = 1;
        return;
    }
    case XK_End:
    {
        const QSlBox *b = &g_deck.p[g_deck.cur].b[g_deck.cb];
        int col;
        int line = SlLineOf(b, g_deck.care, &col);
        int s, e;
        QSlLineRange(b->t, b->len, line, &s, &e);
        g_deck.care = e;
        g_caretOn = 1;
        return;
    }
    case XK_BackSpace:
        if (SlCurIsPic()) return;
        if (g_deck.care > 0)
        {
            QSlErase(&g_deck, g_deck.cur, g_deck.cb, g_deck.care - 1, 1);
            g_deck.care--;
            g_deck.dirty = 1;
            g_caretOn = 1;
        }
        return;
    case XK_Delete:
        if (SlCurIsPic()) return;
        if (g_deck.care < QSlBoxLen(&g_deck, g_deck.cur, g_deck.cb))
        {
            QSlErase(&g_deck, g_deck.cur, g_deck.cb, g_deck.care, 1);
            g_deck.dirty = 1;
            g_caretOn = 1;
        }
        return;
    case XK_Return: case XK_KP_Enter:
        SlCharW(L'\n');
        return;
    case XK_Tab:
        g_deck.cb = (g_deck.cb + 1) % g_deck.p[g_deck.cur].nb;
        g_deck.care = 0;
        SlEnsure();
        g_caretOn = 1;
        return;
    }

    char buf[256];
    KeySym dummy;
    Status st;
    int n = g_ic ? Xutf8LookupString(g_ic, ke, buf, sizeof(buf) - 1, &dummy, &st)
                 : XLookupString(ke, buf, sizeof(buf) - 1, &dummy, NULL);
    if (n <= 0) return;
    buf[n] = 0;
    wchar_t wbuf[256];
    int wn = MultiByteToWideChar(0, 0, buf, n, NULL, 0);
    if (wn <= 0) return;
    if (wn > 255) wn = 255;
    MultiByteToWideChar(0, 0, buf, n, wbuf, wn);
    for (int i = 0; i < wn; i++) SlCharW(wbuf[i]);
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


/* ---------------- 2.4 表格图表（柱状 / 折线） ---------------- */

static int g_chartOn = 0, g_chartKind = 0;   /* 0 柱状 1 折线 */

#define CH_MAXPT 200

static int WNum(const wchar_t *t, double *out)
{
    if (!t || !t[0]) return 0;
    wchar_t *end = NULL;
    double d = wcstod(t, &end);
    if (end == t) return 0;
    while (*end == L' ' || *end == L'\t') end++;
    if (*end) return 0;
    *out = d;
    return 1;
}

static int ChartCollect(double *vs, const wchar_t **ls)
{
    int n = 0;
    for (int r = 1; r < g_sheet.rows && n < CH_MAXPT; r++)
    {
        if (QRefRowHidden(&g_sheet, r)) continue;
        double d = 0;
        if (!WNum(QRefCell(&g_sheet, r, 1), &d)) continue;
        const wchar_t *t = QRefCell(&g_sheet, r, 0);
        vs[n] = d;
        ls[n] = t ? t : L"";
        n++;
    }
    return n;
}

static void ChartBox(int *x, int *y, int *w, int *h)
{
    *w = 780; *h = 470;
    *x = (g_w - *w) / 2;
    *y = (g_h - *h) / 2;
    if (*x < 8) *x = 8;
    if (*y < 8) *y = 8;
}

/* 只画坐标区和柱子/折线，面板与外框由调用方处理 */
static void ChartPaint(cairo_t *cr, int x, int y, int w, int h, int kind)
{
    double vs[CH_MAXPT];
    const wchar_t *ls[CH_MAXPT];
    int n = ChartCollect(vs, ls);

    int px = x + 70, py = y + 54, pw = w - 104, ph = h - 142;
    if (pw < 120 || ph < 90) return;

    if (n == 0)
    {
        cairo_set_source_rgb(cr, 0.42, 0.45, 0.50);
        UiText(cr, x + 24, y + h / 2 - 8, 13, 0, "A 列放标签、B 列放数字，才有图可画");
        return;
    }

    double mx = 0, mn = 0;
    for (int i = 0; i < n; i++)
    {
        if (vs[i] > mx) mx = vs[i];
        if (vs[i] < mn) mn = vs[i];
    }
    if (mx == mn) mx = mn + 1;
    double span = mx - mn;
    double zeroY = py + ph - (0.0 - mn) / span * ph;

    /* 网格与刻度 */
    cairo_set_source_rgb(cr, 0.86, 0.88, 0.91);
    cairo_set_line_width(cr, 1);
    char tk[32];
    for (int g = 0; g <= 4; g++)
    {
        double v = mn + span * g / 4.0;
        double gy = py + ph - (v - mn) / span * ph;
        cairo_move_to(cr, px, gy);
        cairo_line_to(cr, px + pw, gy);
        if (v > 1e9 || v < -1e9) snprintf(tk, sizeof(tk), "%.3g", v);
        else if (span < 10) snprintf(tk, sizeof(tk), "%.1f", v);
        else snprintf(tk, sizeof(tk), "%.0f", v);
        cairo_set_source_rgb(cr, 0.42, 0.45, 0.50);
        UiText(cr, x + 12, (int)gy - 7, 11, 0, tk);
        cairo_set_source_rgb(cr, 0.86, 0.88, 0.91);
    }

    double bw = (double)pw / n;
    cairo_set_source_rgb(cr, 0.16, 0.38, 0.72);
    if (kind == 0)
    {
        for (int i = 0; i < n; i++)
        {
            double bx = px + bw * i + bw * 0.22;
            double bwd = bw * 0.56;
            if (bwd < 2) bwd = 2;
            double v = vs[i];
            double top = py + ph - (v - mn) / span * ph;
            double bot = zeroY;
            double yy = top < bot ? top : bot;
            double hh = top < bot ? bot - top : top - bot;
            cairo_rectangle(cr, bx, yy, bwd, hh < 1 ? 1 : hh);
            cairo_fill(cr);
        }
    }
    else
    {
        cairo_set_line_width(cr, 2.2);
        for (int i = 0; i < n; i++)
        {
            double cxp = px + bw * i + bw * 0.5;
            double cyp = py + ph - (vs[i] - mn) / span * ph;
            if (i == 0) cairo_move_to(cr, cxp, cyp);
            else cairo_line_to(cr, cxp, cyp);
        }
        cairo_stroke(cr);
        cairo_set_line_width(cr, 1);
        for (int i = 0; i < n; i++)
        {
            double cxp = px + bw * i + bw * 0.5;
            double cyp = py + ph - (vs[i] - mn) / span * ph;
            cairo_arc(cr, cxp, cyp, 3.2, 0, 6.2831853);
            cairo_fill(cr);
        }
    }

    /* 零轴 */
    cairo_set_source_rgb(cr, 0.45, 0.49, 0.55);
    cairo_set_line_width(cr, 1.2);
    cairo_move_to(cr, px, zeroY);
    cairo_line_to(cr, px + pw, zeroY);
    cairo_stroke(cr);

    /* 标签：太密就隔几个画一个 */
    int stepL = n > 14 ? (n + 9) / 10 : 1;
    cairo_set_source_rgb(cr, 0.30, 0.33, 0.38);
    for (int i = 0; i < n; i++)
    {
        if (i % stepL) continue;
        wchar_t buf[12];
        int ln = 0;
        const wchar_t *t = ls[i];
        while (t[ln] && ln < 8) { buf[ln] = t[ln]; ln++; }
        if (t[ln]) { buf[ln] = L'.'; buf[ln + 1] = L'.'; buf[ln + 2] = 0; }
        else buf[ln] = 0;
        char u8[64];
        W2U(buf, u8, sizeof(u8));
        int cxp = (int)(px + bw * i + bw * 0.5);
        int tw = UiTextW(cr, 11, 0, u8);
        UiText(cr, cxp - tw / 2, (int)(py + ph + 8), 11, 0, u8);
    }
}

static void ChartExport(void)
{
    int W = 1400, H = 800;
    cairo_surface_t *sf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, W, H);
    cairo_t *cr = cairo_create(sf);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_rectangle(cr, 0, 0, W, H);
    cairo_fill(cr);
    cairo_set_source_rgb(cr, 0.13, 0.16, 0.24);
    UiText(cr, 40, 26, 20, 1, g_chartKind ? "折线图" : "柱状图");
    ChartPaint(cr, 20, 60, W - 40, H - 100, g_chartKind);
    cairo_surface_flush(sf);
    char path[600];
    if (g_qrefPath[0])
    {
        snprintf(path, sizeof(path), "%s", g_qrefPath);
        char *dot = strrchr(path, '.');
        char *slash = strrchr(path, '/');
        if (dot && (!slash || dot > slash)) *dot = 0;
        snprintf(path + strlen(path), sizeof(path) - strlen(path), "-图表.png");
    }
    else snprintf(path, sizeof(path), "%s/图表.png", getenv("HOME") ? getenv("HOME") : ".");
    cairo_status_t st = cairo_surface_write_to_png(sf, path);
    cairo_destroy(cr);
    cairo_surface_destroy(sf);
    if (st == CAIRO_STATUS_SUCCESS)
    {
        char m[700];
        snprintf(m, sizeof(m), "图已存成 %s", path);
        Say(m);
    }
    else Say("导出 PNG 失败，目录可能不可写");
}

static void DrawChartPanel(void)
{
    cairo_t *cr = g_cr;
    cairo_set_source_rgba(cr, 0, 0, 0, 0.35);
    cairo_rectangle(cr, 0, 0, g_w, g_h);
    cairo_fill(cr);

    int x, y, w, h;
    ChartBox(&x, &y, &w, &h);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_rectangle(cr, x, y, w, h);
    cairo_fill_preserve(cr);
    cairo_set_source_rgb(cr, 0.55, 0.58, 0.64);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);

    cairo_set_source_rgb(cr, 0.13, 0.16, 0.24);
    UiText(cr, x + 20, y + 14, 15, 1, g_chartKind ? "折线图" : "柱状图");
    cairo_set_source_rgb(cr, 0.42, 0.45, 0.50);
    UiText(cr, x + 20, y + 36, 12, 0, "A 列当标签、B 列当数字，表头那行跳过；筛选掉的行不画进去");

    ChartPaint(cr, x + 6, y + 58, w - 12, h - 120, g_chartKind);

    const char *bn[4] = { "柱状图", "折线图", "存 PNG", "关闭" };
    int bw = 92, bh = 26, gap = 10;
    for (int i = 0; i < 4; i++)
    {
        int bxp = x + 20 + i * (bw + gap);
        int byp = y + h - 40;
        int on = (i == 0 && g_chartKind == 0) || (i == 1 && g_chartKind == 1);
        if (i == 3) cairo_set_source_rgb(cr, 0.92, 0.93, 0.95);
        else if (on) cairo_set_source_rgb(cr, 0.16, 0.38, 0.72);
        else cairo_set_source_rgb(cr, 0.88, 0.90, 0.93);
        cairo_rectangle(cr, bxp, byp, bw, bh);
        cairo_fill(cr);
        double tc = (on && i < 2) ? 1.0 : 0.20;
        cairo_set_source_rgb(cr, tc, tc, tc);
        int tw = UiTextW(cr, 13, 0, bn[i]);
        UiText(cr, bxp + (bw - tw) / 2, byp + 5, 13, 0, bn[i]);
    }
}

/* 图表面板上的点击，返回 1 表示吃掉了 */
static int ChartHit(int mx, int my)
{
    int x, y, w, h;
    ChartBox(&x, &y, &w, &h);
    int bw = 92, bh = 26, gap = 10;
    for (int i = 0; i < 4; i++)
    {
        int bxp = x + 20 + i * (bw + gap);
        int byp = y + h - 40;
        if (mx >= bxp && mx < bxp + bw && my >= byp && my < byp + bh)
        {
            if (i == 0) g_chartKind = 0;
            else if (i == 1) g_chartKind = 1;
            else if (i == 2) ChartExport();
            else g_chartOn = 0;
            return 1;
        }
    }
    if (mx < x || mx > x + w || my < y || my > y + h)
    {
        g_chartOn = 0;   /* 点框外就关掉 */
        return 1;
    }
    return 1;
}

static void DrawAll(void)
{
    if (!g_cr) return;
    cairo_t *cr = g_cr;

    FillR(cr, 0, 0, g_w, g_h, CL_DESK);

    if (g_pageTab == 2)
    {
        DrawSlideView();
    }
    else if (g_pageTab == 1)
    {
        DrawSheetView();
    }
    else
    {
        cairo_save(cr);
        cairo_rectangle(cr, LEFT_W, TOP_H, g_w - LEFT_W - RIGHT_W, g_h - TOP_H - STATUS_H);
        cairo_clip(cr);
        FillR(cr, LEFT_W, TOP_H, g_w - LEFT_W - RIGHT_W, g_h - TOP_H - STATUS_H, CL_DESK);

        double step = DocPH() * g_scale + QPAGE_GAP;
        double ox = PageOx();
        for (int i = 0; i < g_L.n; i++)
        {
            double oy = PageOy(i);
            double ph = DocPH() * g_scale;
            if (oy > g_h - STATUS_H) break;
            if (oy + ph < TOP_H) continue;
            cairo_set_source_rgba(cr, 0, 0, 0, 0.10);
            cairo_rectangle(cr, ox + 3, oy + 4, DocPW() * g_scale, ph);
            cairo_fill(cr);
            cairo_set_source_rgb(cr, 0.780, 0.773, 0.749);
            cairo_set_line_width(cr, 1);
            cairo_rectangle(cr, ox - 0.5, oy - 0.5, DocPW() * g_scale + 1, ph + 1);
            cairo_stroke(cr);
            RenderPage(cr, &g_doc, &g_L, i, ox, oy, g_scale);
        }
        (void)step;
        DrawSelection();
        DrawCaret();
        cairo_restore(cr);

        PaintLeftBar();
        PaintRightBar();
    }

    LayoutRibbon();
    PaintTitleBar();
    PaintTabs();
    PaintRibbon();
    DrawStatus();

    if (g_promptId) DrawPrompt();
    else if (g_chartOn) DrawChartPanel();

    cairo_surface_flush(g_surf);
    XFlush(g_dpy);
}

/* ---------------- 命中测试 ---------------- */

static void HitAt(int vx, int vy, int resetAnchor)
{
    if (vy < TOP_H || vy > g_h - STATUS_H) return;
    if (vx < LEFT_W || vx >= g_w - RIGHT_W) return;
    double docY = vy - TOP_H - 22 + g_scroll;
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

/* ---------- 3.0：表格 / 幻灯片的打印（先出 PDF，再交系统打印） ----------
   逻辑页按 A4 纵向 794 × 1123 px，PDF 尺寸折成点（72/96），内容仍是矢量。 */

#define PR_K (72.0 / 96.0)
#define PR_W 794
#define PR_H 1123
#define PR_MG 42

static cairo_t *PrBeginPdf(const char *path, int w, int h, cairo_surface_t **ps)
{
    cairo_surface_t *s = cairo_pdf_surface_create(path, w * PR_K, h * PR_K);
    if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS)
    {
        cairo_surface_destroy(s);
        return NULL;
    }
    cairo_t *cr = cairo_create(s);
    if (cairo_status(cr) != CAIRO_STATUS_SUCCESS)
    {
        cairo_destroy(cr);
        cairo_surface_destroy(s);
        return NULL;
    }
    cairo_scale(cr, PR_K, PR_K);
    *ps = s;
    return cr;
}

static int PrEndPdf(cairo_t *cr, cairo_surface_t *s)
{
    cairo_destroy(cr);
    cairo_surface_finish(s);
    int bad = (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS);
    cairo_surface_destroy(s);
    RenderFlushFontCache();
    return bad ? 0 : 1;
}

/* 打印用的文字：必须给 PDF 的 cr 单独建 PangoLayout，
   UiText 那个布局是绑在屏幕 g_cr 上的，拿去画 PDF 会崩 */
static PangoLayout *PrLayoutNew(cairo_t *cr, int px, int bold)
{
    PangoLayout *l = pango_cairo_create_layout(cr);
    PangoFontDescription *d = pango_font_description_new();
    pango_font_description_set_family(d, UI_FONT);
    pango_font_description_set_size(d, px * PANGO_SCALE);
    pango_font_description_set_weight(d, bold ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL);
    pango_layout_set_font_description(l, d);
    pango_font_description_free(d);
    return l;
}

static void PrText(cairo_t *cr, double x, double y, int px, int bold, const char *s)
{
    PangoLayout *l = PrLayoutNew(cr, px, bold);
    char clean[1024];
    pango_layout_set_text(l, San(s, clean, sizeof(clean)), -1);
    cairo_move_to(cr, x, y);
    pango_cairo_show_layout(cr, l);
    g_object_unref(l);
}

static int PrTextW(cairo_t *cr, int px, int bold, const char *s)
{
    PangoLayout *l = PrLayoutNew(cr, px, bold);
    char clean[1024];
    pango_layout_set_text(l, San(s, clean, sizeof(clean)), -1);
    int w = 0, h = 0;
    pango_layout_get_pixel_size(l, &w, &h);
    g_object_unref(l);
    return w;
}

static void PrBox(cairo_t *cr, double x, double y, double w, double h,
                  double r, double g, double b)
{
    cairo_set_source_rgb(cr, r, g, b);
    cairo_rectangle(cr, x, y, w, h);
    cairo_fill(cr);
}

static void PrLine(cairo_t *cr, double x, double y, double w, double h)
{
    cairo_set_source_rgb(cr, 0.82, 0.81, 0.78);
    cairo_rectangle(cr, x, y, w, h);
    cairo_fill(cr);
}

static int PrintSheetPdf(const char *path)
{
    const int HDRW = 34, HDRH = 18, FOOT = 16;
    int uw = PR_W - PR_MG * 2 - HDRW;
    int uh = PR_H - PR_MG * 2 - HDRH - FOOT;

    static int cFrom[64], cTo[64], rIdx[4096], rgFrom[512], rgTo[512];
    int ncg = 0, nvis = 0, nrg = 0;

    for (int c = 0; c < g_sheet.cols && ncg < 64;)
    {
        int c0 = c, w = 0;
        while (c < g_sheet.cols && w + ShColW(c) <= uw) w += ShColW(c), c++;
        if (c == c0) c++;
        cFrom[ncg] = c0;
        cTo[ncg] = c;
        ncg++;
    }
    for (int r = 0; r < g_sheet.rows && nvis < 4096; r++)
        if (!QRefRowHidden(&g_sheet, r)) rIdx[nvis++] = r;
    {
        int i = 0;
        while (i < nvis && nrg < 512)
        {
            int i0 = i, h = 0;
            while (i < nvis && h + QRefRowH(&g_sheet, rIdx[i]) <= uh)
                h += QRefRowH(&g_sheet, rIdx[i]), i++;
            if (i == i0) i++;
            rgFrom[nrg] = i0;
            rgTo[nrg] = i;
            nrg++;
        }
    }
    if (ncg < 1 || nrg < 1) return 0;

    cairo_surface_t *s = NULL;
    cairo_t *cr = PrBeginPdf(path, PR_W, PR_H, &s);
    if (!cr) return 0;
    RenderFlushFontCache();

    int pageNo = 0, pages = ncg * nrg;
    for (int g = 0; g < nrg; g++)
    {
        for (int cg = 0; cg < ncg; cg++)
        {
            pageNo++;
            PrBox(cr, 0, 0, PR_W, PR_H, 1, 1, 1);

            int x0 = PR_MG + HDRW, y0 = PR_MG + HDRH, y = y0;
            int x = x0;
            for (int c = cFrom[cg]; c < cTo[cg]; c++)
            {
                int w = ShColW(c);
                char nm[8];
                ShColName(c, nm);
                PrBox(cr, x, PR_MG, w, HDRH, 0.94, 0.93, 0.90);
                cairo_set_source_rgb(cr, 0.43, 0.43, 0.41);
                PrText(cr, x + (w - PrTextW(cr, 11, 0, nm)) / 2, PR_MG + 3, 11, 0, nm);
                x += w;
            }

            for (int i = rgFrom[g]; i < rgTo[g]; i++)
            {
                int r = rIdx[i];
                int rh = QRefRowH(&g_sheet, r);
                char nm[16];
                snprintf(nm, sizeof(nm), "%d", r + 1);
                PrBox(cr, PR_MG, y, HDRW, rh, 0.94, 0.93, 0.90);
                cairo_set_source_rgb(cr, 0.43, 0.43, 0.41);
                PrText(cr, PR_MG + HDRW - 6 - PrTextW(cr, 11, 0, nm), y + (rh - 15) / 2.0, 11, 0, nm);

                x = x0;
                for (int c = cFrom[cg]; c < cTo[cg]; c++)
                {
                    int w = ShColW(c);
                    wchar_t db[256];
                    const wchar_t *t = QRefDisp(&g_sheet, r, c, db, 256);
                    if (t[0])
                    {
                        char u8[512];
                        W2U(t, u8, sizeof(u8));
                        int num = (t[0] >= L'0' && t[0] <= L'9') || t[0] == L'-' ||
                                  t[0] == L'+' || t[0] == L'.';
                        int tw = PrTextW(cr, 12, 0, u8);
                        double tx = x + 5;
                        if (num) { tx = x + w - 6 - tw; if (tx < x + 2) tx = x + 2; }
                        cairo_set_source_rgb(cr, CL_INK);
                        cairo_save(cr);
                        cairo_rectangle(cr, x + 1, y, w - 2, rh);
                        cairo_clip(cr);
                        PrText(cr, tx, y + (rh - 17) / 2.0, 12, 0, u8);
                        cairo_restore(cr);
                    }
                    PrLine(cr, x, y, 1, rh);
                    x += w;
                }
                x = x0;
                for (int c = cFrom[cg]; c < cTo[cg]; c++) x += ShColW(c);
                PrLine(cr, x0, y, x - x0, 1);
                y += rh;
            }
            PrLine(cr, x0, y, PR_W - PR_MG - x0, 1);

            char ft[256];
            snprintf(ft, sizeof(ft), "%s    第 %d / %d 页",
                     g_path[0] ? g_path : "未命名.qref", pageNo, pages);
            cairo_set_source_rgb(cr, 0.47, 0.47, 0.45);
            PrText(cr, PR_W - PR_MG - PrTextW(cr, 11, 0, ft), PR_H - PR_MG - FOOT, 11, 0, ft);

            cairo_show_page(cr);
        }
    }
    return PrEndPdf(cr, s);
}

static int PrintDeckPdf(const char *path)
{
    if (!g_deckInit || g_deck.np < 1) return 0;

    int cw = PR_W - PR_MG * 2, ch = PR_H - PR_MG * 2;
    double sc = (double)cw / g_deck.w;
    double sy = (double)ch / g_deck.h;
    if (sy < sc) sc = sy;

    cairo_surface_t *s = NULL;
    cairo_t *cr = PrBeginPdf(path, PR_W, PR_H, &s);
    if (!cr) return 0;
    RenderFlushFontCache();

    int pw = (int)(g_deck.w * sc), ph = (int)(g_deck.h * sc);
    int ox = (PR_W - pw) / 2, oy = (PR_H - ph) / 2;

    for (int i = 0; i < g_deck.np; i++)
    {
        PrBox(cr, 0, 0, PR_W, PR_H, 1, 1, 1);
        PrBox(cr, ox, oy, pw, ph, 1, 1, 1);

        const QSlPage *pg = &g_deck.p[i];
        for (int k = 0; k < pg->nb; k++)
        {
            const QSlBox *b = &pg->b[k];
            double bx = ox + b->x * sc, by = oy + b->y * sc;
            double bw = b->w * sc, bh = b->h * sc;
            if (bw < 1) bw = 1;
            if (bh < 1) bh = 1;

            if (b->kind == 1)
            {
                if (b->img && b->imgLen > 0)
                {
                    int iw = 0, ih = 0;
                    cairo_surface_t *ims = QCImgGet(b->img, b->imgLen, &iw, &ih);
                    if (ims && iw > 0 && ih > 0)
                    {
                        cairo_save(cr);
                        cairo_rectangle(cr, bx, by, bw, bh);
                        cairo_clip(cr);
                        QCImgFit(cr, ims, bx, by, bw, bh, 0);
                        cairo_restore(cr);
                    }
                }
                continue;
            }
            if (b->kind >= 2 && b->kind <= 6) SlDrawShape(cr, bx, by, bw, bh, b->kind, b->fill, b->ln);
            if (b->len < 1) continue;

            int nl = QSlLineCount(b->t, b->len);
            int px = (int)(b->pt * (96.0 / 72.0) * sc);
            if (px < 6) px = 6;
            int lh = (int)(px * 1.32);

            for (int ln = 0; ln < nl; ln++)
            {
                int s0 = 0, e0 = 0;
                QSlLineRange(b->t, b->len, ln, &s0, &e0);
                if (e0 <= s0) continue;
                wchar_t tmp[2048];
                int m = e0 - s0;
                if (m > 2000) m = 2000;
                memcpy(tmp, b->t + s0, (size_t)m * sizeof(wchar_t));
                tmp[m] = 0;
                char u8[8192];
                W2U(tmp, u8, sizeof(u8));
                int tw = PrTextW(cr, px, b->bold, u8);
                double inner = bw - 20 * sc;
                double tx = bx + 10 * sc;
                if (b->align == 1) tx = bx + 10 * sc + (inner - tw) / 2;
                else if (b->align == 2) tx = bx + bw - 10 * sc - tw;
                if (tx < bx + 2) tx = bx + 2;
                cairo_set_source_rgb(cr, CL_INK);
                PrText(cr, tx, by + 8 * sc + ln * lh, px, b->bold, u8);
            }
        }

        char ft[256];
        snprintf(ft, sizeof(ft), "%s    第 %d / %d 页",
                 g_path[0] ? g_path : "未命名.qrsl", i + 1, g_deck.np);
        cairo_set_source_rgb(cr, 0.47, 0.47, 0.45);
        PrText(cr, PR_W - PR_MG - PrTextW(cr, 11, 0, ft), PR_H - PR_MG - 16, 11, 0, ft);

        cairo_show_page(cr);
    }
    return PrEndPdf(cr, s);
}

static void DoPrint(void)
{
    char path[512];
    snprintf(path, sizeof(path), "/tmp/qo-print-%d.pdf", (int)getpid());

    int ok = (g_pageTab == 1) ? PrintSheetPdf(path)
           : (g_pageTab == 2) ? PrintDeckPdf(path)
           : RenderExportPdf(&g_doc, &g_L, path);
    if (!ok) { Say("生成打印文件失败"); return; }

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

/* 单边/整圈边框切换：mask bit0 上 bit1 右 bit2 下 bit3 左 */
static void DoBorderMask(int mask)
{
    int cell;
    int par = CurCell(&cell);
    if (par < 0) { Say("光标不在表格里"); return; }
    UndoPush();
    QPara *q = &g_doc.paras[par];
    if (mask == 15)
        QDocTableBorder(&g_doc, par, cell, 15, ((q->cborder[cell] & 15) == 15) ? 0 : 1);
    else
        QDocTableBorder(&g_doc, par, cell, mask, (q->cborder[cell] & mask) ? 0 : 1);
    Relayout();
    Say("边框已切换");
}

static void DoStyL(int sty)
{
    int par = 0, off = 0;
    QDocLocate(&g_doc, g_doc.pos, &par, &off);
    if (par < 0 || par >= g_doc.npar) return;
    if (g_doc.paras[par].inTable) { Say("表格行不能套标题样式，光标点到正文段落"); return; }
    UndoPush();
    QDocApplyStyOne(&g_doc, par, sty);
    Relayout();
}

static void DoTocInsL(void)
{
    Relayout();
    UndoPush();
    int n = QDocInsertToc(&g_doc, 3, &g_L);
    if (n < 0) { UndoPop(); Relayout(); Say("插入目录失败：先给章节标题套“标题 1/2/3”"); return; }
    Relayout();
    if (n == 0) Say("目录已插入，但没有标题段落，条目是空的");
    else Say("目录已插入，条目自带点线与页码");
}

static void DoTocUpdL(void)
{
    if (!QDocHasToc(&g_doc)) { Say("这篇还没有目录，先点“插入目录”"); return; }
    Relayout();
    UndoPush();
    int n = QDocTocUpdate(&g_doc, &g_L);
    if (n < 0) { UndoPop(); Relayout(); Say("更新目录失败"); return; }
    Relayout();
    Say("目录页码已更新");
}


/* ---------------- 3.2：批注与修订 ---------------- */

static void ColNameC(int c, char *out)
{
    char tmp[8];
    int n = 0;
    c++;
    while (c > 0) { int m = (c - 1) % 26; tmp[n++] = (char)('A' + m); c = (c - 1) / 26; }
    for (int i = 0; i < n; i++) out[i] = tmp[n - 1 - i];
    out[n] = 0;
}


static void DoCmtAddL(const char *txt)
{
    wchar_t wb0[512];
    int wn0 = U2W(txt, wb0, 512);
    if (g_pageTab == 1)
    {
        if (wn0 <= 0) return;
        QRefCmtAdd(&g_sheet, g_sheet.cr, g_sheet.cc, L"我", wb0);
        Relayout();
        Say("格子批注加好了，导出 XLSX 时写进 comments1.xml");
        return;
    }
    int par = 0, off = 0;
    QDocLocate(&g_doc, g_doc.pos, &par, &off);
    if (par < 0 || par >= g_doc.npar) return;
    wchar_t wb[512];
    int wn = U2W(txt, wb, 512);
    if (wn <= 0) return;

    int a = g_doc.pos < g_doc.anchor ? g_doc.pos : g_doc.anchor;
    int b = g_doc.pos < g_doc.anchor ? g_doc.anchor : g_doc.pos;
    int pa = 0, oa = 0, pb = 0, ob = 0;
    QDocLocate(&g_doc, a, &pa, &oa);
    QDocLocate(&g_doc, b, &pb, &ob);
    int len = (pa == pb && ob > oa) ? ob - oa : 0;

    UndoPush();
    QDocCmtAdd(&g_doc, par, off, len, L"我", wb);
    Relayout();
    Say("批注加在当前这一段的选区上，导出 DOCX 时写进 comments.xml");
}

static void DoCmtListL(void)
{
    if (g_pageTab == 1)
    {
        if (g_sheet.ncmt <= 0) { Say("这张表还没有批注"); return; }
        int cap = 128 + g_sheet.ncmt * 2048;
        char *m = (char *)malloc((size_t)cap);
        if (!m) return;
        snprintf(m, (size_t)cap, "表格批注 %d 条：", g_sheet.ncmt);
        for (int i = 0; i < g_sheet.ncmt; i++)
        {
            char cn[8], txt[1600] = "", line[1900];
            ColNameC(g_sheet.cmts[i].c, cn);
            W2U(g_sheet.cmts[i].text, txt, sizeof(txt));
            int nt = QRefCmtCountAt(&g_sheet, g_sheet.cmts[i].r, g_sheet.cmts[i].c);
            snprintf(line, sizeof(line), "%s%s%d.%s%d%s：%s%s", m, i ? "；" : "", i + 1, cn,
                     g_sheet.cmts[i].r + 1, nt > 1 ? "（本格多条）" : "", txt,
                     g_sheet.cmts[i].solved ? "（已处理）" : "");
            snprintf(m, (size_t)cap, "%s", line);
        }
        {
            FILE *f = fopen("/tmp/qo-comments.txt", "wb");
            if (f) { fwrite(m, 1, strlen(m), f); fputc('\n', f); fclose(f); }
        }
        Say(m);
        free(m);
        return;
    }
    if (g_doc.ncmt <= 0) { Say("这一篇还没有批注"); return; }
    int cap = 128 + g_doc.ncmt * 2048;
    char *m = (char *)malloc((size_t)cap);
    if (!m) return;
    snprintf(m, (size_t)cap, "共 %d 条批注：", g_doc.ncmt);
    for (int i = 0; i < g_doc.ncmt; i++)
    {
        char txt[1600] = "", line[1900];
        W2U(g_doc.cmts[i].text, txt, sizeof(txt));
        snprintf(line, sizeof(line), "%s%s%d.第%d段 %s%s", m, i ? "；" : "", i + 1,
                 g_doc.cmts[i].par + 1, txt, g_doc.cmts[i].solved ? "（已处理）" : "");
        snprintf(m, (size_t)cap, "%s", line);
    }
    {
        FILE *f = fopen("/tmp/qo-comments.txt", "wb");
        if (f) { fwrite(m, 1, strlen(m), f); fputc('\n', f); fclose(f); }
    }
    Say(m);
    free(m);
}

static void DoCmtDelL(void)
{
    if (g_pageTab == 1)
    {
        int idx = QRefCmtAt(&g_sheet, g_sheet.cr, g_sheet.cc);
        if (idx < 0) { Say("当前格子没有批注"); return; }
        int nt = QRefCmtCountAt(&g_sheet, g_sheet.cr, g_sheet.cc);
        QRefCmtDelLast(&g_sheet, g_sheet.cr, g_sheet.cc);
        Relayout();
        if (nt > 1)
        {
            char mm[96];
            snprintf(mm, sizeof(mm), "这一格最后一条批注删掉了，还剩 %d 条", nt - 1);
            Say(mm);
        }
        else Say("格子批注删掉了");
        return;
    }
    int par = 0, off = 0;
    QDocLocate(&g_doc, g_doc.pos, &par, &off);
    int idx = QDocCmtAt(&g_doc, par, off);
    if (idx < 0) { Say("光标这一段没有批注"); return; }
    UndoPush();
    QDocCmtDel(&g_doc, idx);
    Relayout();
    Say("批注删掉了");
}

static void DoTrackL(void)
{
    if (g_pageTab == 1)
    {
        QRefSetTrack(&g_sheet, QRefTrack(&g_sheet) ? 0 : 1);
        snprintf(g_trackLbl, sizeof(g_trackLbl), "修订：%s", QRefTrack(&g_sheet) ? "开" : "关");
        Relayout();
        Say(QRefTrack(&g_sheet) ? "表格修订打开了：改过的格子标新增或删除" : "表格修订关了");
        return;
    }
    g_doc.track = g_doc.track ? 0 : 1;
    snprintf(g_trackLbl, sizeof(g_trackLbl), "修订：%s", g_doc.track ? "开" : "关");
    Relayout();
    Say(g_doc.track ? "修订模式打开了：新输入的字带绿色下划线" : "修订模式关了");
}

static void DoRevApplyL(int accept)
{
    if (g_pageTab == 1)
    {
        if (QRefRevCount(&g_sheet) <= 0) { Say("这张表现在没有待处理的修订"); return; }
        int n = accept ? QRefRevAcceptAll(&g_sheet) : QRefRevRejectAll(&g_sheet);
        Relayout();
        char mm[96];
        snprintf(mm, sizeof(mm), accept ? "已接受 %d 个格子的修订" : "已拒绝 %d 个格子的修订", n);
        Say(mm);
        return;
    }
    if (QDocRevCount(&g_doc) <= 0) { Say("现在没有待处理的修订"); return; }
    UndoPush();
    if (accept) QDocAcceptAll(&g_doc); else QDocRejectAll(&g_doc);
    Relayout();
    Say(accept ? "所有修订已接受" : "所有修订已拒绝");
}

static void RunButton(int id)
{
    switch (id)
    {
    case X_STY_B:   DoStyL(QSTY_BODY); break;
    case X_STY_H1:  DoStyL(QSTY_H1); break;
    case X_STY_H2:  DoStyL(QSTY_H2); break;
    case X_STY_H3:  DoStyL(QSTY_H3); break;
    case X_TOC_INS: DoTocInsL(); break;
    case X_TOC_UPD: DoTocUpdL(); break;
    case X_CMT_LST: DoCmtListL(); break;
    case X_CMT_DEL: DoCmtDelL(); break;
    case X_TRACK:   DoTrackL(); break;
    case X_REV_ACC: DoRevApplyL(1); break;
    case X_REV_REJ: DoRevApplyL(0); break;
    case X_DOCX:
        g_promptId = B_OPEN;
        g_promptTitle = "导入 DOCX（只读）";
        g_promptHint = "输入 .docx 路径，导进来只能看，改完存 QROF";
        DefaultPath(g_promptBuf, sizeof(g_promptBuf));
        g_promptLen = (int)strlen(g_promptBuf);
        break;
    case X_SAVEDOC:
        Say("DOCX / DOC 另存排到 1.0 最后，这一版只出 QROF");
        break;
    case X_QROF: {
        g_promptId = B_SAVE;
        g_promptTitle = "导出 QROF";
        g_promptHint = "输入 .qrof 路径，没写扩展名会自动补";
        if (g_path[0]) snprintf(g_promptBuf, sizeof(g_promptBuf), "%s", g_path);
        else DefaultPath(g_promptBuf, sizeof(g_promptBuf));
        g_promptLen = (int)strlen(g_promptBuf);
        break;
    }
    case X_RTF:
        Say("RTF 走的是 Windows 的 richedit，Linux 这边只出 QROF / TXT / PDF");
        break;
    case X_PA4:
        UndoPush(); QDocPageSetup(&g_doc, 0, g_doc.ml, g_doc.mt, g_doc.mr, g_doc.mb);
        Relayout(); Say("纸张改为 A4");
        break;
    case X_PLT:
        UndoPush(); QDocPageSetup(&g_doc, 1, g_doc.ml, g_doc.mt, g_doc.mr, g_doc.mb);
        Relayout(); Say("纸张改为 Letter");
        break;
    case X_MC:
        UndoPush(); QDocPageSetup(&g_doc, g_doc.pw == 816 ? 1 : 0, 96, 96, 96, 96);
        Relayout(); Say("页边距：常规 96");
        break;
    case X_MW:
        UndoPush(); QDocPageSetup(&g_doc, g_doc.pw == 816 ? 1 : 0, 48, 48, 48, 48);
        Relayout(); Say("页边距：窄 48");
        break;
    case X_MN:
        UndoPush(); QDocPageSetup(&g_doc, g_doc.pw == 816 ? 1 : 0, 72, 72, 80, 80);
        Relayout(); Say("页边距：宽 72 · 80");
        break;
    case X_BON:  DoBorderMask(15); break;
    case X_BOFF: DoBorderMask(15); break;
    case X_BT:   DoBorderMask(1);  break;
    case X_BR:   DoBorderMask(2);  break;
    case X_BB:   DoBorderMask(4);  break;
    case X_BL:   DoBorderMask(8);  break;
    case X_QREF: SheetMode(1); break;
    case X_SL_NEW:
        if (g_deckInit) QSlFree(&g_deck);
        QSlInit(&g_deck);
        g_deckInit = 1;
        g_deckPath[0] = 0;
        SlideMode(1);
        Say("新建了幻灯片（1 页）");
        break;
    case X_SL_ADD:
    {
        int p2 = QSlAddPage(&g_deck, g_deck.cur);
        if (p2 < 0) { Say("页数到顶了"); break; }
        g_deck.cur = p2;
        g_deck.cb = 0;
        g_deck.care = 0;
        SlEnsure();
        Say("加了一页");
        break;
    }
    case X_SL_DEL:
        if (QSlDelPage(&g_deck, g_deck.cur) < 0) { Say("只剩一页了"); break; }
        SlEnsure();
        Say("删了本页");
        break;
    case X_SL_UP:
        if (QSlMovePage(&g_deck, g_deck.cur, -1) < 0) { Say("已经是第一页"); break; }
        SlEnsure();
        break;
    case X_SL_DOWN:
        if (QSlMovePage(&g_deck, g_deck.cur, 1) < 0) { Say("已经是最后一页"); break; }
        SlEnsure();
        break;
    case X_SL_BOX:
    {
        int nb = QSlAddBox(&g_deck, g_deck.cur);
        if (nb < 0) { Say("一个页面最多 64 个框"); break; }
        g_deck.cb = nb;
        g_deck.care = 0;
        Say("加了一个文本框");
        break;
    }
    case X_SL_COLOR:
        if (QSlCycleColor(&g_deck, g_deck.cur, g_deck.cb))
        {
            SlEnsure();
            Say("形状换了个颜色");
        }
        else Say("先选中一个形状（矩形/圆角/椭圆/箭头/直线）");
        break;
    case X_SL_RECT:
    case X_SL_ARROW:
    case X_SL_ELLIPSE:
    {
        int nb = QSlAddBox(&g_deck, g_deck.cur);
        if (nb < 0) { Say("一个页面最多 64 个框"); break; }
        QSlBox *b = &g_deck.p[g_deck.cur].b[nb];
        b->kind = (id == X_SL_RECT) ? 2 : (id == X_SL_ARROW) ? 5 : 4;
        if (b->kind == 5) { b->w = 220; b->h = 70; }
        else { b->w = 180; b->h = 120; }
        g_deck.cb = nb;
        g_deck.care = 0;
        Say(b->kind == 2 ? "加了一个矩形" : b->kind == 5 ? "加了一个箭头" : "加了一个椭圆");
        break;
    }
    case X_SL_DELBOX:
        if (SlCurIsPic()) { SlDeleteImage(); break; }
        if (QSlDelBox(&g_deck, g_deck.cur, g_deck.cb) < 0) { Say("这页至少留一个框"); break; }
        QCImgClear();
        SlEnsure();
        break;
    case X_SL_IMG:
        g_promptId = B_IMGSL;
        g_promptTitle = "插入图片";
        g_promptHint = "输入图片路径（PNG / JPEG / BMP），回车放进当前页";
        g_promptBuf[0] = 0;
        g_promptLen = 0;
        break;
    case X_SL_DELIMG: SlDeleteImage(); break;
    case X_SL_FIT:    SlFitImage();    break;
    case X_SL_BIG:    SlScaleImage(110); break;
    case X_SL_SMALL:  SlScaleImage(91);  break;
    case X_SH_IMG:
        g_promptId = B_IMGSH;
        g_promptTitle = "格内插图片";
        g_promptHint = "输入图片路径（PNG / JPEG / BMP），放进当前格";
        g_promptBuf[0] = 0;
        g_promptLen = 0;
        break;
    case X_SH_DELIMG: ShDeleteImage(); break;
    case X_SL_BACK: SlideMode(0); break;
    case X_SL_SZUP:
    {
        QSlBox *b = &g_deck.p[g_deck.cur].b[g_deck.cb];
        if (b->pt < 120) b->pt += 2;
        g_deck.dirty = 1;
        break;
    }
    case X_SL_SZDN:
    {
        QSlBox *b = &g_deck.p[g_deck.cur].b[g_deck.cb];
        if (b->pt > 8) b->pt -= 2;
        g_deck.dirty = 1;
        break;
    }
    case X_SL_BOLD:
        g_deck.p[g_deck.cur].b[g_deck.cb].bold ^= 1;
        g_deck.dirty = 1;
        break;
    case X_SL_AL: g_deck.p[g_deck.cur].b[g_deck.cb].align = 0; g_deck.dirty = 1; break;
    case X_SL_AC: g_deck.p[g_deck.cur].b[g_deck.cb].align = 1; g_deck.dirty = 1; break;
    case X_SL_AR: g_deck.p[g_deck.cur].b[g_deck.cb].align = 2; g_deck.dirty = 1; break;
    case X_SH_BACK: SheetMode(0); break;
    case X_SH_NEW:
        if (g_sheetInit) QRefFree(&g_sheet);
        QRefInit(&g_sheet);
        g_sheetInit = 1;
        g_qrefPath[0] = 0;
        g_shScroll = g_shScrollX = 0;
        SheetMode(1);
        Say("新建了空表格（24 行 × 8 列）");
        break;
    case X_SH_SADD:
        if (QRefSheetAdd(&g_sheet, NULL) < 0) { Say("最多 16 张工作表"); break; }
        g_shScroll = g_shScrollX = 0;
        ShAfterEdit();
        Say("加了一张工作表");
        break;
    case X_SH_SNEXT:
    {
        int n = QRefSheetCount(&g_sheet);
        if (n <= 1) { Say("只有一张表，先点\"新工作表\""); break; }
        QRefSheetSelect(&g_sheet, (QRefSheetCur(&g_sheet) + 1) % n);
        g_shScroll = g_shScrollX = 0;
        ShAfterEdit();
        char m[128];
        snprintf(m, sizeof(m), "当前工作表：%ls（%d/%d）",
                 QRefSheetName(&g_sheet, QRefSheetCur(&g_sheet)), QRefSheetCur(&g_sheet) + 1, n);
        Say(m);
        break;
    }
    case X_SH_SORTA:   ShSort(1); break;
    case X_SH_SORTD:   ShSort(0); break;
    case X_SH_FILTER:  ShFilterAsk(); break;
    case X_SH_CHART:   g_chartOn = 1; break;
    case X_SH_MERGER:
        if (g_sheet.cc + 1 < g_sheet.cols)
        {
            QRefAddMerge(&g_sheet, g_sheet.cr, g_sheet.cc, g_sheet.cr, g_sheet.cc + 1);
            ShAfterEdit();
            Say("和右边一格并成一格");
        }
        else Say("右边没格子了");
        break;
    case X_SH_MERGED:
        if (g_sheet.cr + 1 < g_sheet.rows)
        {
            QRefAddMerge(&g_sheet, g_sheet.cr, g_sheet.cc, g_sheet.cr + 1, g_sheet.cc);
            ShAfterEdit();
            Say("和下面一格并成一格");
        }
        else Say("下面没格子了");
        break;
    case X_SH_UNMERGE:
        QRefDelMerge(&g_sheet, g_sheet.cr, g_sheet.cc);
        ShAfterEdit();
        Say("这一格的合并拆开了");
        break;
    case X_SH_FREEZE:  ShFreezeToggle(); break;
    case X_SH_FMT:
    {
        int f = QRefCellFmt(&g_sheet, g_sheet.cr, g_sheet.cc);
        int nx = (f + 1) % 6;
        QRefSetFmt(&g_sheet, g_sheet.cr, g_sheet.cc, nx);
        ShAfterEdit();
        const char *nm[6] = { "常规", "两位小数", "千分位", "百分比", "货币", "整数" };
        char m[64];
        snprintf(m, sizeof(m), "数字格式：%s", nm[nx]);
        Say(m);
        break;
    }
    case X_SH_ADDR:
        QRefAddRow(&g_sheet, g_sheet.rows);
        ShAfterEdit();
        Say("加了一行");
        break;
    case X_SH_ADDC:
        if (g_sheet.cols >= QREF_MAXCOL) { Say("列最多 32"); break; }
        QRefAddCol(&g_sheet, g_sheet.cols);
        ShAfterEdit();
        Say("加了一列");
        break;
    case X_SH_DELR:
        if (g_sheet.rows <= 1) { Say("只剩一行了"); break; }
        QRefDelRow(&g_sheet, g_sheet.cr);
        if (g_sheet.cr >= g_sheet.rows) g_sheet.cr = g_sheet.rows - 1;
        ShAfterEdit();
        break;
    case X_SH_DELC:
        if (g_sheet.cols <= 1) { Say("只剩一列了"); break; }
        QRefDelCol(&g_sheet, g_sheet.cc);
        if (g_sheet.cc >= g_sheet.cols) g_sheet.cc = g_sheet.cols - 1;
        g_sheet.ce = 0;
        ShAfterEdit();
        break;
    case X_SH_CLR:
        QRefClearAll(&g_sheet);
        g_sheet.ce = 0;
        ShAfterEdit();
        Say("表格已清空");
        break;
    case X_SH_TXT:
        g_promptId = B_TXT;
        g_promptTitle = "导出 TSV / TXT";
        g_promptHint = "输入 .txt 路径，单元格按制表符分列";
        if (g_qrefPath[0])
        {
            char d[512];
            snprintf(d, sizeof(d), "%s", g_qrefPath);
            char *dot = strrchr(d, '.');
            if (dot) *dot = 0;
            snprintf(g_promptBuf, sizeof(g_promptBuf), "%s.txt", d);
        }
        else
        {
            DefaultPath(g_promptBuf, sizeof(g_promptBuf));
            char *dot = strrchr(g_promptBuf, '.');
            char *sl = strrchr(g_promptBuf, '/');
            if (dot && sl && dot > sl) *dot = 0;
            strncat(g_promptBuf, ".txt", sizeof(g_promptBuf) - strlen(g_promptBuf) - 1);
        }
        g_promptLen = (int)strlen(g_promptBuf);
        break;
    case X_ABOUT:
        Say("Quiddre Officer " APP_VER "  ·  © 2026 Quiddre (LZM). All Rights Reserved.");
        break;
    case B_NEW: DoNew(); break;
    case B_DIANEW:  DiaOpenPath(""); break;
    case B_DIAOPEN:
        g_promptId = B_OPEN;
        g_promptTitle = "打开图表";
        g_promptHint = "输入 .qrdm 路径（思维导图 / 流程图）";
        if (g_pageTab == 2) SlideMode(0);
        else if (g_pageTab == 1) SheetMode(0);
        g_promptBuf[0] = 0;
        g_promptLen = 0;
        break;
    case B_OPEN:
        if (g_pageTab == 2)
        {
            g_promptId = B_OPEN;
            g_promptTitle = "打开幻灯片";
            g_promptHint = "输入 .qrsl 路径（只认 QRSL 1）";
            if (g_deckPath[0]) snprintf(g_promptBuf, sizeof(g_promptBuf), "%s", g_deckPath);
            else DefaultPath(g_promptBuf, sizeof(g_promptBuf));
            g_promptLen = (int)strlen(g_promptBuf);
            break;
        }
        if (g_pageTab == 1)
        {
            g_promptId = B_OPEN;
            g_promptTitle = "打开表格";
            g_promptHint = "输入 .qref 路径（只认 QREF 1）";
            if (g_qrefPath[0]) snprintf(g_promptBuf, sizeof(g_promptBuf), "%s", g_qrefPath);
            else DefaultPath(g_promptBuf, sizeof(g_promptBuf));
            g_promptLen = (int)strlen(g_promptBuf);
            break;
        }
        g_promptId = B_OPEN;
        g_promptTitle = "打开 QROF";
        g_promptHint = "输入路径：.qrof 打开，.docx 导入（默认目录 ~/文档）";
        if (g_path[0]) snprintf(g_promptBuf, sizeof(g_promptBuf), "%s", g_path);
        else DefaultPath(g_promptBuf, sizeof(g_promptBuf));
        g_promptLen = (int)strlen(g_promptBuf);
        break;
    case B_SAVE:
        if (g_pageTab == 2)
        {
            if (g_deckPath[0] && !g_deck.dirty) { Say("幻灯片没有改动"); break; }
            if (g_deckPath[0]) { QslSavePath(g_deckPath); break; }
            g_promptId = B_SAVE;
            g_promptTitle = "保存幻灯片为 QRSL";
            g_promptHint = "输入 .qrsl / .dps / .dpt / .pptx 路径，没写扩展名会自动补 .qrsl";
            DefaultPath(g_promptBuf, sizeof(g_promptBuf));
            {
                char *dot = strrchr(g_promptBuf, '.');
                char *sl = strrchr(g_promptBuf, '/');
                if (dot && sl && dot > sl) *dot = 0;
            }
            g_promptLen = (int)strlen(g_promptBuf);
            break;
        }
        if (g_pageTab == 1)
        {
            if (g_qrefPath[0] && !g_sheet.dirty) { Say("表格没有改动"); break; }
            if (g_qrefPath[0]) { QrefSavePath(g_qrefPath); break; }
            g_promptId = B_SAVE;
            g_promptTitle = "保存表格为 QREF";
            g_promptHint = "输入 .qref / .et / .ett / .xlsx 路径，没写扩展名会自动补 .qref";
            DefaultPath(g_promptBuf, sizeof(g_promptBuf));
            {
                char *dot = strrchr(g_promptBuf, '.');
                char *sl = strrchr(g_promptBuf, '/');
                if (dot && sl && dot > sl) *dot = 0;
            }
            g_promptLen = (int)strlen(g_promptBuf);
            break;
        }
        /* 1.5：能回写原格式的，Ctrl+S 直接存回原文件 */
        if (g_path[0]
            && (ExtIs(g_path, ".doc") || ExtIs(g_path, ".wri") || ExtIs(g_path, ".prc")
                || ExtIs(g_path, ".pdb") || ExtIs(g_path, ".pdf") || ExtIs(g_path, ".md")
                || ExtIs(g_path, ".markdown") || ExtIs(g_path, ".rtf")
                || ExtIs(g_path, ".html") || ExtIs(g_path, ".htm")
                || ExtIs(g_path, ".txt") || ExtIs(g_path, ".ofd")))
        {
            DoSavePath(g_path);
            break;
        }
        g_promptId = B_SAVE;
        g_promptTitle = "保存为 QROF";
        g_promptHint = "输入保存路径：.qrof / .wps / .wpt / .docx / .odt / .pdf …，没写扩展名自动补 .qrof";
        if (g_path[0]) snprintf(g_promptBuf, sizeof(g_promptBuf), "%s", g_path);
        else DefaultPath(g_promptBuf, sizeof(g_promptBuf));
        g_promptLen = (int)strlen(g_promptBuf);
        break;
    case B_TXT:
        if (g_pageTab == 1)
        {
            if (g_qrefPath[0])
            {
                char d[512];
                snprintf(d, sizeof(d), "%s", g_qrefPath);
                char *dot = strrchr(d, '.');
                if (dot) *dot = 0;
                snprintf(g_promptBuf, sizeof(g_promptBuf), "%s.txt", d);
            }
            else
            {
                DefaultPath(g_promptBuf, sizeof(g_promptBuf));
                char *dot = strrchr(g_promptBuf, '.');
                char *sl = strrchr(g_promptBuf, '/');
                if (dot && sl && dot > sl) *dot = 0;
                strncat(g_promptBuf, ".txt", sizeof(g_promptBuf) - strlen(g_promptBuf) - 1);
            }
            g_promptLen = (int)strlen(g_promptBuf);
            g_promptId = B_TXT;
            g_promptTitle = "导出 TSV / TXT";
            g_promptHint = "输入 .txt 路径，单元格按制表符分列";
            break;
        }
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
    case B_ITAL: FmtToggleItalic(); Relayout(); break;
    case B_SUP: FmtToggleSup(); Relayout(); break;
    case B_SUB: FmtToggleSub(); Relayout(); break;
    case B_COLOR: FmtColor(); Relayout(); break;
    case B_FACE: FmtFace(); Relayout(); break;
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
    case B_OPEN:
        if (g_pageTab == 2) QslOpenPath(buf);
        else if (g_pageTab == 1) QrefOpenPath(buf);
        else DoOpenPath(buf);
        break;
    case B_SAVE:
        if (g_pageTab == 2) QslSavePath(buf);
        else if (g_pageTab == 1) QrefSavePath(buf);
        else DoSavePath(buf);
        break;
    case B_TXT: if (g_pageTab == 1) QrefExportTxt(buf); else DoExportTxt(buf); break;
    case X_SH_FILTER:
    {
        wchar_t wf[256];
        U2W(buf, wf, 256);
        if (g_pageTab != 1) break;
        QRefFilter(&g_sheet, g_sheet.cc, wf[0] ? wf : NULL);
        g_sheet.dirty = 1;
        ShEnsureVisible();
        if (wf[0])
        {
            char m3[96];
            int vis = g_sheet.rows - QRefHiddenCount(&g_sheet);
            if (vis <= 1) snprintf(m3, sizeof(m3), "没有一行含「%s」，再点筛选留空就还原", buf);
            else snprintf(m3, sizeof(m3), "筛出 %d 行，不符合的先折起来", vis - 1);
            Say(m3);
        }
        else Say("筛选取消了");
        break;
    }
    case B_IMG:
    {
        wchar_t wp[1024];
        U2W(buf, wp, 1024);
        int w = 0, h = 0;
        unsigned char *pnpng = NULL;
        int pnlen = 0;
        int isPnm = ExtIs(buf, ".pnm") || ExtIs(buf, ".pbm") ||
                    ExtIs(buf, ".pgm") || ExtIs(buf, ".ppm");
        if (isPnm)
        {
            FILE *pf = fopen(buf, "rb");
            if (!pf) { Say("这个 PNM 打不开"); break; }
            fseek(pf, 0, SEEK_END); long sz = ftell(pf); fseek(pf, 0, SEEK_SET);
            unsigned char *raw = NULL;
            if (sz > 0 && sz < 256L * 1024 * 1024) raw = malloc((size_t)sz);
            int got = raw ? (int)fread(raw, 1, (size_t)sz, pf) : 0;
            fclose(pf);
            unsigned char *rgba = NULL;
            int W = 0, H = 0;
            if (!raw || !PnmDecode(raw, got, &rgba, &W, &H)) { free(raw); Say("这个 PNM 解不开"); break; }
            free(raw);
            int enc = PngEncodeRGBA(rgba, W, H, &pnpng, &pnlen);
            free(rgba);
            if (!enc) { Say("PNM 转 PNG 失败"); break; }
            w = W; h = H;
        }
        else if (!QDocImgProbe(wp, &w, &h)) { Say("读不出这张图（PNG 才行）"); break; }
        UndoPush();
        int ins = isPnm ? QDocInsertImageBytes(&g_doc, pnpng, pnlen, w, h)
                        : QDocInsertImage(&g_doc, wp, w, h);
        free(pnpng);
        if (ins < 0) { Say("图片插不进去"); break; }
        Relayout();
        ScrollToCaret();
        break;
    }
    case B_IMGSL: SlInsertImage(buf); break;
    case B_IMGSH: ShInsertImage(buf); break;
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
    case X_CMT_ADD: DoCmtAddL(buf); break;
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

/* 表格模式的键：方向、Tab、回车、退格、删除、Ctrl+S/O/N、文字输入 */
static void OnKeySheet(XKeyEvent *ke, KeySym ks, int shift, int ctrl)
{
    int len = QRefCellLen(&g_sheet, g_sheet.cr, g_sheet.cc);

    if (ctrl)
    {
        switch (ks)
        {
        case XK_s: case XK_S:
            RunButton(B_SAVE);
            return;
        case XK_o: case XK_O:
            RunButton(B_OPEN);
            return;
        case XK_n: case XK_N:
            RunButton(X_SH_NEW);
            return;
        }
        return;
    }

    switch (ks)
    {
    case XK_Left:
        if (g_sheet.ce > 0) { g_sheet.ce--; g_caretOn = 1; }
        else { ShMove(0, -1); g_sheet.ce = QRefCellLen(&g_sheet, g_sheet.cr, g_sheet.cc); }
        return;
    case XK_Right:
        if (g_sheet.ce < len) { g_sheet.ce++; g_caretOn = 1; }
        else { ShMove(0, 1); g_sheet.ce = 0; }
        return;
    case XK_Up:   ShMove(-1, 0); return;
    case XK_Down: ShMove(1, 0); return;
    case XK_Home: g_sheet.ce = 0; g_caretOn = 1; return;
    case XK_End:  g_sheet.ce = len; g_caretOn = 1; return;
    case XK_Tab:  ShJump(shift ? 1 : 0); return;
    case XK_Return: case XK_KP_Enter: ShJump(0); return;
    case XK_BackSpace: ShBack(); return;
    case XK_Delete: ShDel(); return;
    case XK_Prior:
        g_shScroll -= (ShBodyB() - ShBodyT() - QREF_ROWH);
        if (g_shScroll < 0) g_shScroll = 0;
        return;
    case XK_Next:
        g_shScroll += (ShBodyB() - ShBodyT() - QREF_ROWH);
        return;
    }

    /* 文字输入 */
    char buf[256];
    KeySym dummy;
    Status st;
    int n = g_ic ? Xutf8LookupString(g_ic, ke, buf, sizeof(buf) - 1, &dummy, &st)
                 : XLookupString(ke, buf, sizeof(buf) - 1, &dummy, NULL);
    if (n <= 0) return;
    buf[n] = 0;
    wchar_t wbuf[256];
    int wn = MultiByteToWideChar(0, 0, buf, n, NULL, 0);
    if (wn <= 0) return;
    if (wn > 255) wn = 255;
    MultiByteToWideChar(0, 0, buf, n, wbuf, wn);
    for (int i = 0; i < wn; i++) ShCharW(wbuf[i]);
}

/* 输入框开着时的按键全部交给输入框，不再漏到表格/正文 */
static void PromptEdit(XKeyEvent *ke, KeySym ks)
{
    if (ks == XK_Escape) { g_promptId = 0; return; }
    if (ks == XK_Return || ks == XK_KP_Enter) { PromptOk(); return; }
    if (ks == XK_BackSpace)
    {
        if (g_promptLen > 0) g_promptBuf[--g_promptLen] = 0;
        return;
    }
    char buf[256];
    KeySym dummy;
    Status st;
    int n = 0;
    if (g_ic) n = Xutf8LookupString(g_ic, ke, buf, sizeof(buf) - 1, &dummy, &st);
    else n = XLookupString(ke, buf, sizeof(buf) - 1, &dummy, NULL);
    if (n <= 0) return;
    for (int i = 0; i < n && g_promptLen < 500; i++)
        if (buf[i] >= 32 || (unsigned char)buf[i] >= 0x80) g_promptBuf[g_promptLen++] = buf[i];
    g_promptBuf[g_promptLen] = 0;
}

static void OnKey(XKeyEvent *ke)
{
    KeySym ks = XLookupKeysym(ke, 0);
    int shift = (ke->state & ShiftMask) != 0;
    int ctrl = (ke->state & ControlMask) != 0;

    if (g_promptId) { PromptEdit(ke, ks); DrawAll(); return; }
    if (g_chartOn)
    {
        if (ks == XK_Escape) { g_chartOn = 0; DrawAll(); }
        return;
    }

    if (g_pageTab == 2)
    {
        SlKey(ke, ks, shift, ctrl);
        return;
    }
    if (g_pageTab == 1)
    {
        OnKeySheet(ke, ks, shift, ctrl);
        return;
    }

    if (ctrl)
    {
        switch (ks)
        {
        case XK_s: case XK_S:
            /* 1.5：能回写原格式的直接存回原文件，不再弹另存为 */
            if (g_path[0]
                && (ExtIs(g_path, ".doc") || ExtIs(g_path, ".wri") || ExtIs(g_path, ".prc")
                    || ExtIs(g_path, ".pdb") || ExtIs(g_path, ".pdf") || ExtIs(g_path, ".md")
                    || ExtIs(g_path, ".markdown") || ExtIs(g_path, ".rtf")
                    || ExtIs(g_path, ".html") || ExtIs(g_path, ".htm")
                    || ExtIs(g_path, ".txt") || ExtIs(g_path, ".ofd")))
            {
                DoSavePath(g_path);
                return;
            }
            g_promptId = B_SAVE;
            g_promptTitle = "保存为 QROF";
            g_promptHint = "输入保存路径：.qrof / .wps / .wpt / .docx / .odt / .pdf …，没写扩展名自动补 .qrof";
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

/* 2.3：图表窗口（QRDM）全部实现放在这个头里，借外壳的绘图与编码工具 */
#include "dia_linux.h"

/* ---------------- 4.7：命令行、自动备份、崩溃兜底 ---------------- */

static void PrintUsage(FILE *f)
{
    fprintf(f,
        APP_NAME " " APP_VER "  —  国产轻量办公（文档 / 表格 / 幻灯片）\n"
        "\n"
        "用法：quiddre-officer [选项] [文件...]\n"
        "\n"
        "  --sheet            以表格（QREF）身份打开\n"
        "  --slide            以幻灯片（QRSL）身份打开\n"
        "  --printpdf <文件>  排好版直接导出 PDF，不开窗口\n"
        "  --ledger-check     自检：账本表 / 批注 / 修订\n"
        "  --ods-check        自检：ODS 导出与导入\n"
        "  -h, --help         显示这份说明\n"
        "  -v, --version      只打印版本号\n"
        "\n"
        "文件打不开时不会覆盖原文件；改动每 60 秒自动备份到\n"
        "  $XDG_DATA_HOME/quiddre-officer/autosave/（缺省 ~/.local/share）\n"
        "下次启动没有指定文件时会自动把备份捞回来。\n");
}

/* 认得的开关（含只给自动化测试用的那几个） */
static int KnownFlag(const char *a)
{
    static const char *K[] = {
        "--sheet", "--slide", "--printpdf", "--ledger-check", "--ods-check",
        "--demo", "--demo-sl", "--sheet-demo", "--review-demo", "--toc-demo",
        "--sheet2", "-h", "--help", "-v", "--version", NULL
    };
    for (int i = 0; K[i]; i++) if (!strcmp(a, K[i])) return 1;
    return 0;
}

/* mkdir -p */
static void MkdirP(const char *dir)
{
    char t[512];
    snprintf(t, sizeof(t), "%s", dir);
    for (char *q = t + 1; *q; q++)
    {
        if (*q != '/') continue;
        *q = 0;
        mkdir(t, 0755);
        *q = '/';
    }
    mkdir(t, 0755);
}

static char g_autoDir[512];

static void AutoDir(void)
{
    if (g_autoDir[0]) return;
    const char *x = getenv("XDG_DATA_HOME");
    const char *h = getenv("HOME");
    if (!h) h = ".";
    if (x && x[0]) snprintf(g_autoDir, sizeof(g_autoDir), "%s/quiddre-officer/autosave", x);
    else snprintf(g_autoDir, sizeof(g_autoDir), "%s/.local/share/quiddre-officer/autosave", h);
    MkdirP(g_autoDir);
}

static void AutoPath(const char *leaf, char *out, int cap)
{
    AutoDir();
    snprintf(out, (size_t)cap, "%s/%s", g_autoDir, leaf);
}

/* FNV-1a，用来判断内容有没有变，比逐字节比较便宜 */
static unsigned SigText(unsigned h, const wchar_t *t, int n)
{
    h = (h ^ (unsigned)n) * 16777619u;
    for (int i = 0; i < n; i++) h = (h ^ (unsigned)(t[i] & 0xFFFF)) * 16777619u;
    return h;
}

static unsigned DocSig(void)
{
    unsigned h = 2166136261u;
    for (int i = 0; i < g_doc.npar; i++)
    {
        const QPara *p = &g_doc.paras[i];
        h = (h ^ (unsigned)p->nrun) * 16777619u;
        for (int k = 0; k < p->nrun; k++)
        {
            const QRun *r = &p->runs[k];
            if (r->kind != 0 || !r->text) continue;
            h = SigText(h, r->text, r->len);
        }
    }
    return h;
}

static unsigned SheetSig(void)
{
    unsigned h = 2166136261u;
    if (!g_sheet.c) return h;
    for (int i = 0; i < g_sheet.rows * g_sheet.cols; i++)
    {
        const QRefCellT *c = &g_sheet.c[i];
        if (!c->t || c->len <= 0) continue;
        h = SigText(h, c->t, c->len);
    }
    return h;
}

static unsigned DeckSig(void)
{
    unsigned h = 2166136261u;
    for (int i = 0; i < g_deck.np; i++)
    {
        const QSlPage *p = &g_deck.p[i];
        h = (h ^ (unsigned)p->nb) * 16777619u;
        for (int k = 0; k < p->nb; k++)
        {
            const QSlBox *b = &p->b[k];
            if (!b->t || b->len <= 0) continue;
            h = SigText(h, b->t, b->len);
        }
    }
    return h;
}

static unsigned g_autoDoc = 1, g_autoSheet = 1, g_autoDeck = 1;
static int g_tick = 0;

/* 只写自己的三种格式，别的格式（docx/xls/md…）回原格式写入风险太大，不自动备份 */
static void AutosaveTick(void)
{
    unsigned sd = DocSig();
    if (sd != g_autoDoc)
    {
        wchar_t wp[704];
        char p8[640];
        AutoPath("autosave.qrof", p8, sizeof(p8));
        U2W(p8, wp, 704);
        if (QrofSave(&g_doc, wp)) g_autoDoc = sd;
    }
    unsigned ss = SheetSig();
    if (ss != g_autoSheet)
    {
        char p8[640];
        AutoPath("autosave.qref", p8, sizeof(p8));
        if (QRefSave(&g_sheet, (const QREF_PATH *)p8)) g_autoSheet = ss;
    }
    unsigned sk = DeckSig();
    if (sk != g_autoDeck)
    {
        char p8[640];
        AutoPath("autosave.qrsl", p8, sizeof(p8));
        if (QSlSave(&g_deck, (const QSL_PATH *)p8)) g_autoDeck = sk;
    }
}

/* 启动时没有指定文件：把上次的备份捞回来 */
/* 4.7：存成功后把自动备份清掉，下次启动就不会再拿旧内容来问 */
static void ClearAutosaveFiles(void)
{
    char p8[640];
    const char *nm[3] = { "autosave.qrof", "autosave.qref", "autosave.qrsl" };
    for (int i = 0; i < 3; i++)
    {
        AutoPath(nm[i], p8, sizeof(p8));
        remove(p8);
    }
    g_autoDoc = DocSig();
    g_autoSheet = SheetSig();
    g_autoDeck = DeckSig();
}

static void DoSavePath(const char *path0)
{
    DoSavePath2(path0);
    struct stat st2;
    if (stat(path0, &st2) == 0 && st2.st_size > 0) ClearAutosaveFiles();
}

static void RecoverAutosave(void)
{
    char p8[640];
    FILE *f = NULL;
    long n = 0;
    AutoPath("autosave.qrof", p8, sizeof(p8));
    if ((f = fopen(p8, "rb")) != NULL)
    {
        if (fseek(f, 0, SEEK_END) == 0) n = ftell(f);
        fclose(f);
    }
    if (n <= 0) n = 0;   /* 空备份没用，继续看表格 / 幻灯片的备份 */

    wchar_t wp[704];
    U2W(p8, wp, 704);
    if (n > 0 && QrofLoad(&g_doc, wp))
    {
        g_doc.pos = g_doc.anchor = 0;
        QDocSyncCaretFmt(&g_doc);
        Relayout();
        g_autoDoc = DocSig();
        fprintf(stderr, "autosave: 捞回文档 %ld 字节\n", n);
    }

    int gotSheet = 0;
    AutoPath("autosave.qref", p8, sizeof(p8));
    if ((f = fopen(p8, "rb")) != NULL)
    {
        fseek(f, 0, SEEK_END);
        long m = ftell(f);
        fclose(f);
        if (m > 0 && QRefLoad(&g_sheet, (const QREF_PATH *)p8))
        {
            g_autoSheet = SheetSig();
            gotSheet = 1;
            fprintf(stderr, "autosave: 捞回表格 %ld 字节\n", m);
        }
    }
    AutoPath("autosave.qrsl", p8, sizeof(p8));
    if ((f = fopen(p8, "rb")) != NULL)
    {
        fseek(f, 0, SEEK_END);
        long m = ftell(f);
        fclose(f);
        if (m > 0 && QSlLoad(&g_deck, (const QSL_PATH *)p8)) g_autoDeck = DeckSig();
    }
}

int main(int argc, char **argv)
{
    /* 4.7：这些必须在开显示之前处理，否则无 DISPLAY 的机器上 --help 也会卡住；
     * 以前不认的参数还会被当成文件名塞进 DoOpenPath */
    for (int i = 1; i < argc; i++)
    {
        if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help")) { PrintUsage(stdout); return 0; }
        if (!strcmp(argv[i], "-v") || !strcmp(argv[i], "--version"))
        {
            printf("%s %s\n", APP_NAME, APP_VER);
            return 0;
        }
    }
    for (int i = 1; i < argc; i++)
    {
        if (argv[i][0] == '-' && !KnownFlag(argv[i]))
        {
            fprintf(stderr, "不认这个参数：%s\n\n", argv[i]);
            PrintUsage(stderr);
            return 2;
        }
    }

    EnsureHome();
    QDocInit(&g_doc);
    QRefInit(&g_sheet);
    g_sheetInit = 1;
    QSlInit(&g_deck);
    g_deckInit = 1;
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
        const char *d = getenv("DISPLAY");
        fprintf(stderr, "%s %s 需要图形界面才能开窗口。\n", APP_NAME, APP_VER);
        if (!d || !d[0]) fprintf(stderr, "  没设 DISPLAY：本地请从桌面菜单启动，远程请先 ssh -X。\n");
        else fprintf(stderr, "  DISPLAY=%s 连不上：图形会话可能已经断了。\n", d);
        fprintf(stderr, "  只想看版本或用法：quiddre-officer --version / --help\n");
        fprintf(stderr, "  只想导出 PDF：quiddre-officer --printpdf 文件\n");
        return 2;
    }
    int scr = DefaultScreen(g_dpy);
    g_win = XCreateSimpleWindow(g_dpy, RootWindow(g_dpy, scr), 0, 0, g_w, g_h, 0,
                                BlackPixel(g_dpy, scr), WhitePixel(g_dpy, scr));
    XSelectInput(g_dpy, g_win, ExposureMask | KeyPressMask | ButtonPressMask |
                 ButtonReleaseMask | PointerMotionMask | StructureNotifyMask | FocusChangeMask);
    XStoreName(g_dpy, g_win, APP_NAME " " APP_VER);
    XMapWindow(g_dpy, g_win);
    {
        /* 无窗口管理器（纯 Xvfb / 精简会话）时窗口尚未 viewable，强设焦点会 BadMatch 崩溃 */
        XWindowAttributes _wa;
        XSync(g_dpy, False);
        if (XGetWindowAttributes(g_dpy, g_win, &_wa) && _wa.map_state == IsViewable)
            XSetInputFocus(g_dpy, g_win, RevertToParent, CurrentTime);
    }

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

    const char *printOut = NULL;
    int ledgerCheck = 0;
    int openedArg = 0;
    unsigned sigD0 = DocSig(), sigS0 = SheetSig(), sigK0 = DeckSig();
    for (int i = 1; i < argc; i++)
    {
        if (!strcmp(argv[i], "--sheet")) SheetMode(1);
        else if (!strcmp(argv[i], "--slide")) SlideMode(1);
        else if (!strcmp(argv[i], "--printpdf") && i + 1 < argc) printOut = argv[++i];
        else if (!strcmp(argv[i], "--ledger-check")) ledgerCheck = 1;
        else if (!strcmp(argv[i], "--demo-sl"))
        {
            QSlSetText(&g_deck, 0, 0, L"华强南 12 月盘点");
            QSlSetText(&g_deck, 0, 1, L"三星 S24  12 台\niPhone 7   8 台\niPad A1489  5 台\n松典相机    3 台");
            int p2 = QSlAddPage(&g_deck, 0);
            QSlSetText(&g_deck, p2, 0, L"这周要交的东西");
            QSlSetText(&g_deck, p2, 1, L"1. 把 Brotato 的 v6.7.1 史低归档\n2. 拍机堂那两箱 A1490 结账\n3. QRSL 导出再验一遍");
            g_deck.cur = 0;
            g_deck.cb = 1;
            g_deck.care = 0;
            g_deck.dirty = 1;
            SlideMode(1);
        }
        else if (!strcmp(argv[i], "--toc-demo"))
        {
/* 3.1 自检：造一份带标题 1/2/3 的长文档，插目录，再交给 --printpdf 出 PDF */
            QDocClear(&g_doc);
            g_doc.pos = g_doc.anchor = 0;
            struct { const wchar_t *t; int sty; } seq[] = {
                { L"Quiddre Officer 3.1", QSTY_H1 },
                { L"一、段落样式表", QSTY_H2 },
                { L"1.1 三种标题与正文", QSTY_H3 },
                { L"套用样式会把字号、加粗、字体、段距直接写进段落与文字，"
                  L"所以排版层、PDF、打印、DOCX 导出都不用再认样式。", QSTY_BODY },
                { L"1.2 目录条目", QSTY_H3 },
                { L"目录条目用点线连到右侧页码，页码取自排版结果的每页首行。", QSTY_BODY },
                { L"二、目录", QSTY_H2 },
                { L"插入目录后可以随时更新，改完标题再点一次就行。", QSTY_BODY }
            };
            int nseq = (int)(sizeof(seq) / sizeof(seq[0]));
            for (int k = 0; k < nseq; k++)
            {
                int par0 = 0, off0 = 0;
                QDocLocate(&g_doc, g_doc.pos, &par0, &off0);
                QDocInsert(&g_doc, seq[k].t, (int)wcslen(seq[k].t),
                           g_doc.curSize, g_doc.curBold, g_doc.curUnder);
                QDocSplitPara(&g_doc);
                QDocApplyStyOne(&g_doc, par0, seq[k].sty);
            }
            for (int k = 0; k < 60; k++)
            {
                QDocInsert(&g_doc, L"填充段落，让内容跨页，目录页码才有值。", 22,
                           g_doc.curSize, g_doc.curBold, g_doc.curUnder);
                QDocSplitPara(&g_doc);
            }
            g_doc.pos = g_doc.anchor = 0;   /* 目录插到文首 */
            Relayout();
            int ntoc = QDocInsertToc(&g_doc, 3, &g_L);
            Relayout();
            fprintf(stderr, "toc-demo entries=%d npar=%d\n", ntoc, g_doc.npar);
        }
        else if (!strcmp(argv[i], "--review-demo"))
        {
/* 3.2 自检：造一份带批注与修订的文档，配合 --printpdf 出 PDF，并导出 DOCX */
            QDocClear(&g_doc);
            g_doc.pos = g_doc.anchor = 0;
            const wchar_t *t[4] = {
                L"Quiddre Officer 3.3 批注与修订补全",
                L"这一段上有批注：报价与库存按上周数据填写。",
                L"修订模式打开后，新输入的字带绿色下划线，删掉的字保留删除线。",
                L"接受或拒绝之后，修订标记就清干净了。" };
            for (int k = 0; k < 4; k++)
            {
                QDocInsert(&g_doc, t[k], (int)wcslen(t[k]), 12, 0, 0);
                if (k < 3) QDocSplitPara(&g_doc);
            }
            QDocCmtAdd(&g_doc, 1, 8, 6, L"审校", L"这里要写清是哪一周的数据。");

            int len1 = QDocParaLen(&g_doc, 1);
            int len2 = QDocParaLen(&g_doc, 2);
            QDocSetRevRange(&g_doc, QDocOffset(&g_doc, 1, len1 - 4), QDocOffset(&g_doc, 1, len1), 2);
            g_doc.track = 1;
            g_doc.pos = g_doc.anchor = QDocOffset(&g_doc, 2, len2);
            QDocInsert(&g_doc, L"（已核）", 4, 12, 0, 0);
            g_doc.track = 0;
            g_doc.pos = g_doc.anchor = 0;
            Relayout();
            fprintf(stderr, "review-demo cmt=%d rev=%d npar=%d\n",
                    g_doc.ncmt, QDocRevCount(&g_doc), g_doc.npar);
            OODocxExport(&g_doc, "review-demo.docx", NULL);
        }
        else if (!strcmp(argv[i], "--sheet-demo"))
        {
/* 3.3 自检：表格修订与一格多条批注 */
            static const wchar_t *sd[5][4] = {
                { L"型号", L"数量", L"单价", L"备注" },
                { L"S24", L"12", L"2680", L"华强南" },
                { L"Fold6", L"3", L"7999", L"国行" },
                { L"iPad A1489", L"8", L"420", L"翻新" },
                { L"合计", L"38", L"—", L"待盘点" }
            };
            for (int r2 = 0; r2 < 5; r2++)
                for (int c2 = 0; c2 < 4; c2++)
                    QRefSetCell(&g_sheet, r2, c2, sd[r2][c2]);
            SheetMode(1);
            QRefCmtAdd(&g_sheet, 1, 3, L"我", L"这台电池健康度 82%，按换电算");
            QRefCmtAdd(&g_sheet, 1, 3, L"店长", L"复核：换电报价按 2680 折 200，含拆机费。这条故意写长，用来看批注列表是不是全文显示，不再在 96 字处截断加省略号。");
            QRefSetTrack(&g_sheet, 1);
            QRefRevMark(&g_sheet, 3, 3, 1);
            QRefRevMark(&g_sheet, 4, 2, 2);
            /* 3.4：再放一张表，验证多表读写与切换 */
            QRefSheetAdd(&g_sheet, L"第二表");
            QRefSetCell(&g_sheet, 0, 0, L"分店");
            QRefSetCell(&g_sheet, 1, 0, L"南山");
            QRefCmtAdd(&g_sheet, 0, 0, L"店长", L"第二表的批注");
            QRefSheetSelect(&g_sheet, 0);
            for (int a2 = 1; a2 < argc; a2++) if (!strcmp(argv[a2], "--sheet2")) QRefSheetSelect(&g_sheet, 1);

            g_sheet.cr = 2;
            g_sheet.cc = 1;
            g_sheet.ce = 0;
            g_sheet.dirty = 1;
            g_tab = TAB_REVIEW;
            fprintf(stderr, "sheet-demo cmt=%d cell2=%d rev=%d track=%d sheet=%d\n",
                    g_sheet.ncmt, QRefCmtCountAt(&g_sheet, 1, 3),
                    QRefRevCount(&g_sheet), QRefTrack(&g_sheet),
                    QRefSheetCount(&g_sheet));
        }
        else if (!strcmp(argv[i], "--demo"))
        {
            static const wchar_t *d[6][4] = {
                { L"品名",      L"数量", L"单价", L"备注" },
                { L"三星 S24",  L"12",   L"2650", L"华强南" },
                { L"iPhone 7",  L"8",    L"480",  L"电池待换" },
                { L"iPad A1489", L"5",   L"620",  L"屏完好" },
                { L"松典相机",  L"3",    L"380",  L"带配件" },
                { L"断弦吉他",  L"1",    L"260",  L"待修" }
            };
            for (int r2 = 0; r2 < 6; r2++)
                for (int c2 = 0; c2 < 4; c2++)
                    QRefSetCell(&g_sheet, r2, c2, d[r2][c2]);
            g_sheet.cr = 1;
            g_sheet.cc = 1;
            g_sheet.ce = 0;
            g_sheet.dirty = 1;
            SheetMode(1);
        }
        else { DoOpenPath(argv[i]); openedArg = 1; }
    }

    /* 4.7：没给文件就把上次的自动备份捞回来；先记下当前指纹，别一启动就重写备份 */
    if (!openedArg && !printOut
        && DocSig() == sigD0 && SheetSig() == sigS0 && DeckSig() == sigK0) RecoverAutosave();
    g_autoDoc = DocSig();
    g_autoSheet = SheetSig();
    g_autoDeck = DeckSig();

    /* 3.5 自检：--ledger-check 写一份带隐藏账本表的 xlsx 再读回，打印结果就退出 */
    if (ledgerCheck)
    {
        QRef g;
        QRefInit(&g);
        QRefSheetRename(&g, 0, L"主表");
        QRefSetCell(&g, 0, 0, L"货");
        QRefSetCell(&g, 1, 0, L"S24");
        QRefCmtAdd(&g, 1, 0, L"我", L"第一条");
        QRefCmtAdd(&g, 1, 0, L"店长", L"第二条");
        QRefSetTrack(&g, 1);
        QRefRevMark(&g, 1, 0, 1);
        const char *px = "/tmp/qo-ledger-check.xlsx";
        int okw = OOXlsxExport(&g, px, NULL);
        QRef r;
        QRefInit(&r);
        int okr = OOXlsxImport(&r, px);
        fprintf(stderr, "ledger-check export=%d import=%d sheet=%d cmt2=%d track=%d rev=%d\n",
                okw, okr, QRefSheetCount(&r), QRefCmtCountAt(&r, 1, 0),
                QRefTrack(&r), QRefCellRev(&r, 1, 0));
        QRefFree(&r);
        QRefFree(&g);
        int oe = 0, oi = 0, os = 0, oc = 0, ot = 0, ov = 0;
        OdsSelfCheck(L"/tmp/qo-ledger-check.ods", &oe, &oi, &os, &oc, &ot, &ov);
        fprintf(stderr, "ods-check export=%d import=%d sheet=%d cmt2=%d track=%d rev=%d\n", oe, oi, os, oc, ot, ov);
        return (okw && okr && oe && oi) ? 0 : 1;
    }

    /* 3.0 自检：--printpdf <出.pdf> 把当前视图直接印成 PDF 就退出 */
    if (printOut)
    {
        int okp = (g_pageTab == 1) ? PrintSheetPdf(printOut)
                : (g_pageTab == 2) ? PrintDeckPdf(printOut)
                : RenderExportPdf(&g_doc, &g_L, printOut);
        fprintf(stderr, "printpdf view=%d ok=%d -> %s\n", g_pageTab, okp, printOut);
        return okp ? 0 : 1;
    }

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
            if (DiaWinEvent(&ev)) continue;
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
                if (g_chartOn && !g_promptId && ev.xbutton.button == 1)
                {
                    ChartHit(ev.xbutton.x, ev.xbutton.y);
                    DrawAll();
                    continue;
                }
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
                {
                    int mx = ev.xbutton.x, my = ev.xbutton.y;

                    /* 标题条：文档 / Qref 胶囊 */
                    if (my < TITLE_H)
                    {
                        for (int i = 0; i < 3; i++)
                            if (mx >= g_swR[i].x && mx < g_swR[i].x + g_swR[i].w &&
                                my >= g_swR[i].y && my < g_swR[i].y + g_swR[i].h)
                            {
                                if (i == 2) SlideMode(1);
                                else if (i == 1) SheetMode(1);
                                else { if (g_pageTab == 2) SlideMode(0);
                                       else if (g_pageTab == 1) SheetMode(0); }
                                break;
                            }
                        break;
                    }
                    /* 选项卡 */
                    if (my < TITLE_H + TABS_H)
                    {
                        for (int i = 0; i < TAB_N; i++)
                            if (mx >= g_tabR[i].x && mx < g_tabR[i].x + g_tabR[i].w)
                            {
                                if (TabOn(i)) g_tab = i;
                                break;
                            }
                        break;
                    }
                    /* 功能区 */
                    if (my < TOP_H)
                    {
                        for (int i = 0; i < g_nrib; i++)
                            if (g_rib[i].tab == g_tab &&
                                mx >= g_rib[i].x && mx < g_rib[i].x + g_rib[i].w &&
                                my >= g_rib[i].y && my < g_rib[i].y + g_rib[i].h)
                            {
                                if (getenv("QDBG"))
                                    fprintf(stderr, "rib id=%d\n", g_rib[i].id);
                                RunButton(g_rib[i].id);
                                break;
                            }
                        break;
                    }
                    /* 幻灯片 */
                    if (g_pageTab == 2)
                    {
                        if (mx >= g_w - SL_RIGHT)
                        {
                            for (int i = 0; i < g_nslRb; i++)
                                if (mx >= g_slRb[i].x && mx < g_slRb[i].x + g_slRb[i].w &&
                                    my >= g_slRb[i].y && my < g_slRb[i].y + g_slRb[i].h)
                                {
                                    RunButton(g_slRb[i].id);
                                    break;
                                }
                        }
                        else if (mx < SL_LEFT)
                        {
                            for (int i = 0; i < g_nslThumb; i++)
                                if (mx >= g_slThumb[i].x && mx < g_slThumb[i].x + g_slThumb[i].w &&
                                    my >= g_slThumb[i].y && my < g_slThumb[i].y + g_slThumb[i].h)
                                {
                                    g_deck.cur = g_slThumb[i].id;
                                    g_deck.cb = 0;
                                    g_deck.care = 0;
                                    SlEnsure();
                                    break;
                                }
                        }
                        else
                        {
                            int dx = 0, dy = 0;
                            if (SlDeckPt(mx, my, &dx, &dy))
                            {
                                int k = SlHitBox(dx, dy);
                                if (k >= 0)
                                {
                                    g_deck.cb = k;
                                    SlEnsure();
                                    const QSlBox *b = &g_deck.p[g_deck.cur].b[k];
                                    if (b->kind == 1)
                                    {
                                        g_deck.care = 0;   /* 图片框只选中，不落光标 */
                                        g_caretOn = 0;
                                    }
                                    else
                                    {
                                        int px = (int)SlFpx(b->pt);
                                        if (px < 6) px = 6;
                                        SlCaretFromPoint(b, dx, dy, px);
                                        g_caretOn = 1;
                                    }
                                }
                            }
                        }
                        break;
                    }

                    /* Qref 表格 */
                    if (g_pageTab == 1)
                    {
                        if (ev.xbutton.button == 4)
                        {
                            g_shScroll -= QREF_ROWH * 2;
                            if (g_shScroll < 0) g_shScroll = 0;
                        }
                        else if (ev.xbutton.button == 5)
                        {
                            g_shScroll += QREF_ROWH * 2;
                        }
                        else if (ev.xbutton.button == 1)
                        {
                            int rr = 0, cc = 0;
                            if (ShHit(mx, my, &rr, &cc))
                            {
                                g_sheet.cr = rr;
                                g_sheet.cc = cc;
                                g_caretOn = 1;
                            }
                            else if (my >= ShBodyT() - SH_HDRH && my < ShBodyT()
                                     && mx >= ShBodyL() && mx < ShBodyR())
                            {
                                /* 点列标字母：选中这一列，排序/筛选就作用在它上面 */
                                for (int i = 0; i < g_sheet.cols; i++)
                                {
                                    int x = ShColX(i), w = ShColW(i);
                                    if (mx >= x && mx < x + w) { g_sheet.cc = i; break; }
                                }
                                char m2[64];
                                snprintf(m2, sizeof(m2), "选中 %c 列", 'A' + (g_sheet.cc < 26 ? g_sheet.cc : 25));
                                Say(m2);
                            }
                        }
                        break;
                    }
                    /* 左栏缩略图：跳到那一页 */
                    if (mx < LEFT_W)
                    {
                        double step = DocPH() * g_scale + QPAGE_GAP;
                        for (int i = 0; i < g_nthumb; i++)
                            if (mx >= g_thumbR[i].x && mx < g_thumbR[i].x + g_thumbR[i].w &&
                                my >= g_thumbR[i].y && my < g_thumbR[i].y + g_thumbR[i].h)
                            {
                                g_scroll = (int)(i * step);
                                break;
                            }
                        break;
                    }
                    /* 右栏 */
                    if (mx >= g_w - RIGHT_W)
                    {
                        for (int i = 0; i < g_nrb; i++)
                            if (mx >= g_rbR[i].x && mx < g_rbR[i].x + g_rbR[i].w &&
                                my >= g_rbR[i].y && my < g_rbR[i].y + g_rbR[i].h)
                            {
                                int id = g_rbR[i].id;
                                if (id >= 200 && id <= 202) g_rbTab = id - 200;
                                else RunButton(id);
                                break;
                            }
                        break;
                    }

                    /* 正文 */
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

        /* 4.7：每 120 跳（60 秒）把改过的内容落到自动备份里 */
        if (++g_tick >= 120)
        {
            g_tick = 0;
            AutosaveTick();
        }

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
