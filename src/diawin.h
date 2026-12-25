/*
 * diawin.h - Quiddre Officer Windows 端图表视图（QRDM，2.4）
 *
 * 由 main.c 包含，直接用主程序里的配色与绘图小工具，但自己开一个窗口：
 * 图表不是文档流，塞进文档页签反而别扭，所以独立窗口 + 自己的工具栏。
 * 画布固定 960×540 的 QRDM 坐标，按窗口大小等比缩放居中。
 */
#ifndef DIAWIN_H
#define DIAWIN_H

#include "qrdm.h"
#include <math.h>

#define DIA_CANVAS_W 960
#define DIA_CANVAS_H 540
#define DIA_GRID     20
#define DIA_BAR      82   /* 2.6：按钮多了，排两行 */
#define DIA_STATUS   24

static Qd      g_dia;
static int     g_diaInit = 0;
static int     g_diaSel = -1;
static int     g_diaDirty = 0;
static int     g_diaEdit = 0;
static int     g_diaCaret = 0;
static wchar_t g_diaPath[MAX_PATH] = L"";
static HWND    g_diaWnd = NULL;

static wchar_t g_diaNote[160] = L"";   /* 2.6：状态栏提示，替掉弹框 */
static double  g_diaScale = 1.0;
static int     g_diaOx = 0, g_diaOy = 0;
static int     g_diaDrag = 0;
static POINT   g_diaGrab;
static int     g_diaGrabX = 0, g_diaGrabY = 0;
static int     g_diaHover = -1;

static RECT    g_diaBtnR[20];   /* 2.5 工具栏涨到 15 个按钮，10 会越界写坏视图参数 */
static int     g_diaBtnId[20];
static int     g_diaBtnN = 0;

static HFONT   g_diaFont = NULL;
static int     g_diaFontPt = -1;

static BOOL DiaOpenPath(const wchar_t *path);

/* main.c 里 3776 行的输入框（带 EDIT 控件，能吃中文输入法），这里先用后补 */
static BOOL PromptText(const wchar_t *title, const wchar_t *label,
                       const wchar_t *initv, wchar_t *out, int cap);

static COLORREF DiaBranch(int col)
{
    static const COLORREF c[6] = {
        RGB(74, 144, 217), RGB(67, 160, 71), RGB(251, 140, 0),
        RGB(229, 57, 53), RGB(142, 36, 170), RGB(96, 125, 139)
    };
    if (col < 0) col = 0;
    return c[col % 6];
}

static HFONT DiaFont(int pt)
{
    if (pt < 8) pt = 8;
    if (pt > 40) pt = 40;
    if (g_diaFont && g_diaFontPt == pt) return g_diaFont;
    if (g_diaFont) DeleteObject(g_diaFont);
    g_diaFont = CreateFontW(-pt, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET,
                            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                            DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
    g_diaFontPt = pt;
    return g_diaFont;
}

static void DiaCalcView(int w, int h)
{
    int cw = w - 40, ch = h - DIA_BAR - DIA_STATUS - 32;
    if (cw < 100) cw = 100;
    if (ch < 100) ch = 100;
    double sx = (double)cw / DIA_CANVAS_W, sy = (double)ch / DIA_CANVAS_H;
    g_diaScale = sx < sy ? sx : sy;
    if (g_diaScale > 2.0) g_diaScale = 2.0;
    g_diaOx = (w - (int)(DIA_CANVAS_W * g_diaScale)) / 2;
    g_diaOy = DIA_BAR + 16 + (ch - (int)(DIA_CANVAS_H * g_diaScale)) / 2;
}

static int DiaSX(int x) { return g_diaOx + (int)(x * g_diaScale); }
static int DiaSY(int y) { return g_diaOy + (int)(y * g_diaScale); }
static int DiaUX(int sx) { return (int)((sx - g_diaOx) / g_diaScale); }
static int DiaUY(int sy) { return (int)((sy - g_diaOy) / g_diaScale); }

/* ---------- 画布 ---------- */

static void DiaShape(HDC dc, int x, int y, int w, int h, int shape,
                     COLORREF fill, COLORREF ln, int sw)
{
    HPEN pen = CreatePen(PS_SOLID, sw, ln);
    HBRUSH br = CreateSolidBrush(fill);
    HGDIOBJ op = SelectObject(dc, pen), ob = SelectObject(dc, br);

    switch (shape)
    {
    case 1:  /* 圆角矩形 */
        RoundRect(dc, x, y, x + w, y + h, 18, 18);
        break;
    case 2:  /* 菱形 */
    {
        POINT p[4] = { { x + w / 2, y }, { x + w, y + h / 2 },
                       { x + w / 2, y + h }, { x, y + h / 2 } };
        Polygon(dc, p, 4);
        break;
    }
    case 3:  /* 椭圆 */
        Ellipse(dc, x, y, x + w, y + h);
        break;
    case 4:  /* 平行四边形 */
    {
        int k = h / 3;
        POINT p[4] = { { x + k, y }, { x + w, y }, { x + w - k, y + h }, { x, y + h } };
        Polygon(dc, p, 4);
        break;
    }
    case 5:  /* 文档形：底边两个小波浪 */
    {
        int k = h / 6;
        POINT p[6] = { { x, y }, { x + w, y }, { x + w, y + h - k },
                       { x + (2 * w) / 3, y + h - k * 2 },
                       { x + w / 3, y + h - k * 2 }, { x, y + h - k } };
        Polygon(dc, p, 6);
        break;
    }
    case 6:  /* 数据库柱 */
        RoundRect(dc, x, y, x + w, y + h, w / 2, w / 2);
        break;
    case 7:  /* 注释框 */
    {
        int k = h / 6;
        POINT p[7] = { { x, y }, { x + w, y }, { x + w, y + h - k },
                       { x + w / 3, y + h - k }, { x + w / 3, y + h },
                       { x + w / 12, y + h - k }, { x, y + h - k } };
        Polygon(dc, p, 7);
        break;
    }
    default: /* 矩形 */
        Rectangle(dc, x, y, x + w, y + h);
        break;
    }

    SelectObject(dc, op);
    SelectObject(dc, ob);
    DeleteObject(pen);
    DeleteObject(br);
}

static void DiaArrow(HDC dc, int x1, int y1, int x2, int y2, COLORREF c)
{
    double dx = x2 - x1, dy = y2 - y1;
    double len = dx * dx + dy * dy;
    if (len < 1) return;
    double n = 1.0 / (len > 0 ? sqrt(len) : 1.0);
    dx = dx * n; dy = dy * n;
    double a = 9.0 * g_diaScale, b = 4.5 * g_diaScale;
    POINT p[3];
    p[0].x = x2; p[0].y = y2;
    p[1].x = (int)(x2 - dx * a - dy * b);
    p[1].y = (int)(y2 - dy * a + dx * b);
    p[2].x = (int)(x2 - dx * a + dy * b);
    p[2].y = (int)(y2 - dy * a - dx * b);
    HPEN pen = CreatePen(PS_SOLID, 1, c);
    HBRUSH br = CreateSolidBrush(c);
    HGDIOBJ op = SelectObject(dc, pen), ob = SelectObject(dc, br);
    Polygon(dc, p, 3);
    SelectObject(dc, op);
    SelectObject(dc, ob);
    DeleteObject(pen);
    DeleteObject(br);
}

static void DiaEdge(HDC dc, const QdEdge *e, COLORREF c)
{
    int fi = QdIndexById(&g_dia, e->from);
    int ti = QdIndexById(&g_dia, e->to);
    if (fi < 0 || ti < 0) return;
    QdNode *a = &g_dia.nd[fi], *b = &g_dia.nd[ti];

    HPEN pen = CreatePen(PS_SOLID, 2, c);
    HGDIOBJ op = SelectObject(dc, pen);

    /* 2.5：正交线交给模型走，绕开中间节点；箭头顺着最后一段 */
    if (e->kind == 0)
    {
        QdPath pt;
        int ei = (int)(e - g_dia.ed);
        if (QdRouteOrtho(&g_dia, ei, &pt) && pt.n >= 2)
        {
            MoveToEx(dc, DiaSX(pt.x[0]), DiaSY(pt.y[0]), NULL);
            for (int k = 1; k < pt.n; k++) LineTo(dc, DiaSX(pt.x[k]), DiaSY(pt.y[k]));
            SelectObject(dc, op);
            DeleteObject(pen);
            DiaArrow(dc, DiaSX(pt.x[pt.n - 2]), DiaSY(pt.y[pt.n - 2]),
                     DiaSX(pt.x[pt.n - 1]), DiaSY(pt.y[pt.n - 1]), c);
            return;
        }
    }

    int ax, ay, bx, by;
    if (b->x + b->w / 2 >= a->x + a->w / 2) { ax = a->x + a->w; bx = b->x; }
    else { ax = a->x; bx = b->x + b->w; }
    ay = a->y + a->h / 2;
    by = b->y + b->h / 2;

    int sx1 = DiaSX(ax), sy1 = DiaSY(ay), sx2 = DiaSX(bx), sy2 = DiaSY(by);
    if (e->kind == 1)
    {
        int k = abs(sx2 - sx1) / 2 + 12;
        POINT p[4] = { { sx1, sy1 }, { sx1 + (sx2 >= sx1 ? k : -k), sy1 },
                       { sx2 + (sx2 >= sx1 ? -k : k), sy2 }, { sx2, sy2 } };
        PolyBezier(dc, p, 4);
    }
    else
        MoveToEx(dc, sx1, sy1, NULL), LineTo(dc, sx2, sy2);

    SelectObject(dc, op);
    DeleteObject(pen);
    DiaArrow(dc, sx2 - (sx2 >= sx1 ? 8 : -8), sy2, sx2, sy2, c);
}

static void DiaNode(HDC dc, const QdNode *n)
{
    int x = DiaSX(n->x), y = DiaSY(n->y);
    int w = (int)(n->w * g_diaScale), h = (int)(n->h * g_diaScale);
    COLORREF fill = n->fill ? (COLORREF)n->fill : RGB(255, 255, 255);
    COLORREF ln = n->ln ? (COLORREF)n->ln : DiaBranch(n->col);
    DiaShape(dc, x, y, w, h, n->shape, fill, ln, 2);

    /* 文字：按 \n 分段，居中 */
    int fs = (int)(16 * g_diaScale);
    HFONT f = DiaFont(fs);
    HGDIOBJ of = SelectObject(dc, f);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(38, 42, 48));

    wchar_t tmp[QD_MAXTEXT];
    wcscpy_s(tmp, QD_MAXTEXT, n->text);
    int lines = 1;
    for (const wchar_t *p = tmp; *p; p++) if (*p == L'\n') lines++;
    int lh = (int)(18 * g_diaScale);
    int ty = y + (h - lines * lh) / 2;

    wchar_t *p = tmp;
    for (int i = 0; i < lines; i++)
    {
        wchar_t *nl = wcschr(p, L'\n');
        if (nl) *nl = 0;
        RECT r = { x + 6, ty + i * lh, x + w - 6, ty + (i + 1) * lh };
        DrawTextW(dc, p, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        if (!nl) break;
        p = nl + 1;
    }
    SelectObject(dc, of);
}

static void DiaPaint(HDC dc, int w, int h)
{
    FillBox(dc, 0, 0, w, h, RGB(244, 246, 249));
    DiaCalcView(w, h);

    /* 工具栏 */
    FillBox(dc, 0, 0, w, DIA_BAR, RGB(251, 248, 241));
    FillBox(dc, 0, DIA_BAR - 1, w, 1, RGB(226, 220, 208));

    g_diaBtnN = 0;
    struct { int id; const wchar_t *t; } btn[] = {
        { 1, L"新建" }, { 2, L"打开" }, { 3, L"保存" },
        { 4, L"思维导图" }, { 5, L"流程图" },
        { 6, L"加子节点" }, { 7, L"加兄弟" }, { 8, L"改文字" }, { 9, L"删除节点" },
        { 10, L"PNG" }, { 11, L".mm" }, { 12, L"MD" }, { 13, L"PDF" }, { 14, L"导入" },
        { 15, L"转幻灯" }, { 16, L"插文档" }, { 17, L"插幻灯" },
        { 0, 0 }
    };
    int bx = 10, by = 7;
    HFONT f = DiaFont(14);
    HGDIOBJ of = SelectObject(dc, f);
    SetBkMode(dc, TRANSPARENT);

    for (int i = 0; btn[i].t; i++)
    {
        int bw = (int)(lstrlenW(btn[i].t) * 15 + 22);
        if (btn[i].id == 4 || btn[i].id == 5) bw += 6;
        if (bx + bw > w - 10) { bx = 10; by += 37; }   /* 一行放不下就换行 */
        RECT r = { bx, by, bx + bw, by + 32 };
        int on = (btn[i].id == 4 && g_dia.kind == 1) || (btn[i].id == 5 && g_dia.kind == 0);
        if (on) RoundFill(dc, r.left, r.top, bw, r.bottom - r.top, 5, RGB(74, 144, 217), RGB(74, 144, 217));
        else RoundFill(dc, r.left, r.top, bw, r.bottom - r.top, 5, RGB(240, 236, 227), RGB(219, 212, 199));
        SetTextColor(dc, on ? RGB(255, 255, 255) : RGB(58, 62, 68));
        DrawTextW(dc, btn[i].t, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        g_diaBtnR[g_diaBtnN] = r;
        g_diaBtnId[g_diaBtnN] = btn[i].id;
        g_diaBtnN++;
        bx += bw + 6;
        if ((btn[i].id == 3 || btn[i].id == 5) && bx < w - 60) { bx += 10; }
    }
    SelectObject(dc, of);

    /* 画布底板与网格 */
    int cx = DiaSX(0), cy = DiaSY(0);
    int cw = (int)(DIA_CANVAS_W * g_diaScale), chh = (int)(DIA_CANVAS_H * g_diaScale);
    FillBox(dc, cx, cy, cw, chh, RGB(255, 255, 255));
    HPEN gp = CreatePen(PS_SOLID, 1, RGB(235, 238, 242));
    HGDIOBJ og = SelectObject(dc, gp);
    for (int x = 0; x <= DIA_CANVAS_W; x += DIA_GRID * 2)
        { MoveToEx(dc, DiaSX(x), cy, NULL); LineTo(dc, DiaSX(x), cy + chh); }
    for (int y = 0; y <= DIA_CANVAS_H; y += DIA_GRID * 2)
        { MoveToEx(dc, cx, DiaSY(y), NULL); LineTo(dc, cx + cw, DiaSY(y)); }
    SelectObject(dc, og);
    DeleteObject(gp);
    Frame(dc, (RECT){ cx - 1, cy - 1, cx + cw + 1, cy + chh + 1 }, RGB(214, 219, 225));

    /* 连线先画，节点压在上头 */
    for (int i = 0; i < g_dia.en; i++)
        DiaEdge(dc, &g_dia.ed[i], RGB(150, 158, 168));

    for (int i = 0; i < g_dia.n; i++) DiaNode(dc, &g_dia.nd[i]);

    /* 选中框与编辑光标 */
    if (g_diaSel >= 0 && g_diaSel < g_dia.n)
    {
        QdNode *n = &g_dia.nd[g_diaSel];
        int x = DiaSX(n->x) - 3, y = DiaSY(n->y) - 3;
        int w2 = (int)(n->w * g_diaScale) + 6, h2 = (int)(n->h * g_diaScale) + 6;
        HPEN sp = CreatePen(PS_DOT, 1, RGB(64, 128, 200));
        HGDIOBJ op = SelectObject(dc, sp);
        HGDIOBJ ob = SelectObject(dc, GetStockObject(NULL_BRUSH));
        Rectangle(dc, x, y, x + w2, y + h2);
        SelectObject(dc, op);
        SelectObject(dc, ob);
        DeleteObject(sp);

        if (g_diaEdit)
        {
            int cxp = x + 8 + (int)(g_diaCaret * 7 * g_diaScale);
            int top = y + 4, bot = y + h2 - 4;
            if (cxp > x + w2 - 4) cxp = x + w2 - 4;
            HPEN cp = CreatePen(PS_SOLID, 1, RGB(40, 44, 52));
            HGDIOBJ o2 = SelectObject(dc, cp);
            MoveToEx(dc, cxp, top, NULL);
            LineTo(dc, cxp, bot);
            SelectObject(dc, o2);
            DeleteObject(cp);
        }
    }

    /* 状态栏 */
    FillBox(dc, 0, h - DIA_STATUS, w, DIA_STATUS, RGB(251, 248, 241));
    FillBox(dc, 0, h - DIA_STATUS, w, 1, RGB(226, 220, 208));
    wchar_t st[256];
    swprintf(st, 255, L"节点 %d · 连线 %d · %s · %d%%%s%s%s",
             g_dia.n, g_dia.en,
             g_dia.kind ? L"思维导图" : L"流程图",
             (int)(g_diaScale * 100),
             g_diaDirty ? L" · 未保存" : L"", g_diaNote[0] ? L" · " : L"", g_diaNote);
    st[255] = 0;
    DrawLabel(dc, g_fontUI, C_INK3, st, 12, h - DIA_STATUS, w - 24, DIA_STATUS,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE);
}

/* ---------- 命中与编辑 ---------- */

static int DiaHit(int mx, int my)
{
    for (int i = g_dia.n - 1; i >= 0; i--)
    {
        QdNode *n = &g_dia.nd[i];
        int x = DiaSX(n->x), y = DiaSY(n->y);
        int w = (int)(n->w * g_diaScale), h = (int)(n->h * g_diaScale);
        if (mx >= x && mx <= x + w && my >= y && my <= y + h) return i;
    }
    return -1;
}

static void DiaSay(const wchar_t *s)
{
    lstrcpynW(g_diaNote, s, 160);
    g_diaNote[159] = 0;
    if (g_diaWnd) InvalidateRect(g_diaWnd, NULL, FALSE);
}

static void DiaTitle(void)
{
    if (!g_diaWnd) return;
    const wchar_t *p = g_diaPath[0] ? g_diaPath : L"未命名.qrdm";
    const wchar_t *b = p;
    for (const wchar_t *q = p; *q; q++) if (*q == L'\\' || *q == L'/') b = q + 1;
    wchar_t t[400];
    swprintf(t, 399, L"%s%s - Quiddre Officer 图表", b, g_diaDirty ? L" *" : L"");
    t[399] = 0;
    SetWindowTextW(g_diaWnd, t);
}

static void DiaEnsure(void)
{
    if (!g_diaInit) { QdInit(&g_dia, 1); g_diaInit = 1; }
}

/* 改节点文字：走主程序的 PromptText（EDIT 控件，中文输入法能用） */
static void DiaRename(void)
{
    if (g_diaSel < 0 || g_diaSel >= g_dia.n) return;
    wchar_t buf[QD_MAXTEXT];
    wcscpy_s(buf, QD_MAXTEXT, g_dia.nd[g_diaSel].text);
    if (!PromptText(L"节点文字", L"文字（要换行就写两个字符 \\n）", buf, buf, QD_MAXTEXT - 1))
        return;
    int n = 0;
    for (const wchar_t *p = buf; *p; p++)
    {
        if (p[0] == L'\\' && p[1] == L'n') { g_dia.nd[g_diaSel].text[n++] = L'\n'; p++; }
        else g_dia.nd[g_diaSel].text[n++] = *p;
        if (n >= QD_MAXTEXT - 1) break;
    }
    g_dia.nd[g_diaSel].text[n] = 0;
    g_diaDirty = 1;
    InvalidateRect(g_diaWnd, NULL, FALSE);
    DiaTitle();
}

static void DiaFit(void)
{
    if (g_dia.n <= 0) return;
    int minx = 1 << 20, miny = 1 << 20, maxx = -(1 << 20), maxy = -(1 << 20);
    for (int i = 0; i < g_dia.n; i++)
    {
        QdNode *n = &g_dia.nd[i];
        if (n->x < minx) minx = n->x;
        if (n->y < miny) miny = n->y;
        if (n->x + n->w > maxx) maxx = n->x + n->w;
        if (n->y + n->h > maxy) maxy = n->y + n->h;
    }
    int dx = 40 - minx, dy = 40 - miny;
    if (minx >= 0 && miny >= 0 && maxx <= DIA_CANVAS_W - 20 && maxy <= DIA_CANVAS_H - 20) dx = dy = 0;
    for (int i = 0; i < g_dia.n; i++) { g_dia.nd[i].x += dx; g_dia.nd[i].y += dy; }
    g_diaDirty = 1;
}

/* 补一条父子连线：导图靠布局补，流程图得自己补 */
static void DiaEnsureEdge(int from, int to)
{
    if (!from || !to || from == to) return;
    for (int j = 0; j < g_dia.en; j++)
        if (g_dia.ed[j].from == from && g_dia.ed[j].to == to) return;
    QdAddEdge(&g_dia, from, to, g_dia.kind ? 1 : 0, L"");
}

/* 按当前模式重排 */
static void DiaRelayout(void)
{
    if (g_dia.kind) QdLayoutMind(&g_dia);
    else QdLayoutFlow(&g_dia);
}

static void DiaAddChild(void)
{
    DiaEnsure();
    if (g_dia.n == 0)
    {
        int id = QdAddNode(&g_dia, 0, L"中心主题", 1, 400, 240, 168, 56);
        g_diaSel = QdIndexById(&g_dia, id);
    }
    else
    {
        int si = g_diaSel >= 0 ? g_diaSel : 0;
        QdNode *p = &g_dia.nd[si];
        int px = g_dia.kind ? p->x + p->w + 72 : 0;
        int py = g_dia.kind ? p->y : 0;
        int id = QdAddNode(&g_dia, p->id, L"新节点", 1, px, py, 140, 48);
        DiaEnsureEdge(p->id, id);
        g_diaSel = QdIndexById(&g_dia, id);
    }
    DiaRelayout();
    g_diaDirty = 1;
    InvalidateRect(g_diaWnd, NULL, FALSE);
    DiaTitle();
}

static void DiaAddSibling(void)
{
    DiaEnsure();
    if (g_dia.n == 0) { DiaAddChild(); return; }
    int si = g_diaSel >= 0 ? g_diaSel : 0;
    QdNode *n = &g_dia.nd[si];
    if (n->parent == 0) { DiaAddChild(); return; }   /* 根没有兄弟，按子节点处理 */
    int oy = g_dia.kind ? n->y + n->h + 16 : 0;
    int id = QdAddNode(&g_dia, n->parent, L"新节点", 1, n->x, oy, n->w, n->h);
    DiaEnsureEdge(n->parent, id);
    g_diaSel = QdIndexById(&g_dia, id);
    DiaRelayout();
    g_diaDirty = 1;
    InvalidateRect(g_diaWnd, NULL, FALSE);
    DiaTitle();
}

static void DiaDelNode(void)
{
    if (g_diaSel < 0 || g_diaSel >= g_dia.n) return;
    int id = g_dia.nd[g_diaSel].id;
    for (int i = 0; i < g_dia.n; i++) if (g_dia.nd[i].parent == id) g_dia.nd[i].parent = 0;
    for (int i = 0; i < g_dia.en; )
    {
        if (g_dia.ed[i].from == id || g_dia.ed[i].to == id)
        {
            for (int j = i; j + 1 < g_dia.en; j++) g_dia.ed[j] = g_dia.ed[j + 1];
            g_dia.en--;
        }
        else i++;
    }
    for (int i = g_diaSel; i + 1 < g_dia.n; i++) g_dia.nd[i] = g_dia.nd[i + 1];
    g_dia.n--;
    g_diaSel = -1;
    g_diaEdit = 0;
    g_diaDirty = 1;
    InvalidateRect(g_diaWnd, NULL, FALSE);
    DiaTitle();
}

static void DiaLayout(void)
{
    DiaEnsure();
    if (g_dia.kind == 1) QdLayoutMind(&g_dia);
    else QdLayoutFlow(&g_dia);
    DiaFit();
    g_diaDirty = 1;
    InvalidateRect(g_diaWnd, NULL, FALSE);
    DiaTitle();
}

static void DiaSetKind(int kind)
{
    DiaEnsure();
    g_dia.kind = kind;
    if (kind == 1 && g_dia.n == 0) DiaAddChild();
    /* 换模式就把坐标清零重排，免得看着还像上一个模式 */
    for (int i = 0; i < g_dia.n; i++) { g_dia.nd[i].x = 0; g_dia.nd[i].y = 0; }
    DiaRelayout();
    g_diaDirty = 1;
    InvalidateRect(g_diaWnd, NULL, FALSE);
}

/* ---------- 文件 ---------- */

static void DiaSaveTo(const wchar_t *path)
{
    DiaEnsure();
    if (QdSave(&g_dia, path))
    {
        lstrcpynW(g_diaPath, path, MAX_PATH);
        g_diaDirty = 0;
        DiaTitle();
    }
    else MessageBoxW(g_diaWnd, L"存盘失败。", APP_NAME, MB_ICONWARNING);
}

static void DiaSave(void)
{
    if (g_diaPath[0]) { DiaSaveTo(g_diaPath); return; }
    wchar_t path[MAX_PATH] = L"未命名.qrdm";
    if (!PickPath(TRUE, L"QRDM 图表 (*.qrdm)\0*.qrdm\0所有文件 (*.*)\0*.*\0", L"qrdm", path)) return;
    DiaSaveTo(path);
}

static void DiaOpenDlg(void)
{
    wchar_t path[MAX_PATH] = L"";
    if (!PickPath(FALSE, L"QRDM 图表 (*.qrdm)\0*.qrdm\0导图 (*.mm;*.opml;*.drawio)\0*.mm;*.opml;*.drawio\0所有文件 (*.*)\0*.*\0", L"qrdm", path)) return;
    DiaOpenPath(path);
}

/* 导出 PNG：把画布按 960×540 直接画到 32 位 DIB，再交给 pngenc */
static void DiaExportPng(void)
{
    DiaEnsure();
    wchar_t path[MAX_PATH] = L"图表.png";
    if (!PickPath(TRUE, L"PNG 图片 (*.png)\0*.png\0所有文件 (*.*)\0*.*\0", L"png", path)) return;

    BITMAPINFO bi;
    memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = DIA_CANVAS_W;
    bi.bmiHeader.biHeight = -DIA_CANVAS_H;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    void *bits = NULL;
    HDC mem = CreateCompatibleDC(NULL);
    HBITMAP bmp = CreateDIBSection(mem, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!bmp || !bits) { if (bmp) DeleteObject(bmp); DeleteDC(mem); return; }
    HGDIOBJ ob = SelectObject(mem, bmp);

    /* 用真实缩放画，导出按 1:1 */
    double keepS = g_diaScale;
    int kox = g_diaOx, koy = g_diaOy;
    g_diaScale = 1.0;
    g_diaOx = 0;
    g_diaOy = 0;
    FillBox(mem, 0, 0, DIA_CANVAS_W, DIA_CANVAS_H, RGB(255, 255, 255));
    for (int i = 0; i < g_dia.en; i++) DiaEdge(mem, &g_dia.ed[i], RGB(150, 158, 168));
    for (int i = 0; i < g_dia.n; i++) DiaNode(mem, &g_dia.nd[i]);
    g_diaScale = keepS;
    g_diaOx = kox;
    g_diaOy = koy;

    SelectObject(mem, ob);

    unsigned char *rgba = (unsigned char *)malloc((size_t)DIA_CANVAS_W * DIA_CANVAS_H * 4);
    if (rgba)
    {
        unsigned char *s = (unsigned char *)bits;
        for (int i = 0; i < DIA_CANVAS_W * DIA_CANVAS_H; i++)
        {
            rgba[i * 4 + 0] = s[i * 4 + 2];
            rgba[i * 4 + 1] = s[i * 4 + 1];
            rgba[i * 4 + 2] = s[i * 4 + 0];
            rgba[i * 4 + 3] = 255;
        }
        unsigned char *out = NULL;
        int outN = 0;
        if (PngEncodeRGBA(rgba, DIA_CANVAS_W, DIA_CANVAS_H, &out, &outN) && out)
        {
            HANDLE h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
            if (h != INVALID_HANDLE_VALUE)
            {
                DWORD w = 0;
                WriteFile(h, out, (DWORD)outN, &w, NULL);
                CloseHandle(h);
            }
            free(out);
        }
        free(rgba);
    }
    DeleteObject(bmp);
    DeleteDC(mem);
}

/* ---------- 窗口 ---------- */

/* 2.5：导出 .mm / Markdown / PDF（PDF 用一页位图包进去，跟 PNG 同一套画法） */
static HBITMAP DiaRenderToDib(void **bitsOut, int W, int H)
{
    HDC mem = CreateCompatibleDC(NULL);
    BITMAPINFO bi;
    memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = W;
    bi.bmiHeader.biHeight = -H;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void *bits = NULL;
    HBITMAP bmp = CreateDIBSection(mem, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!bmp || !bits) { if (bmp) DeleteObject(bmp); DeleteDC(mem); return NULL; }
    HGDIOBJ ob = SelectObject(mem, bmp);

    double keepS = g_diaScale;
    int kox = g_diaOx, koy = g_diaOy;
    g_diaScale = 1.0; g_diaOx = 0; g_diaOy = 0;
    FillBox(mem, 0, 0, W, H, RGB(255, 255, 255));
    for (int i = 0; i < g_dia.en; i++) DiaEdge(mem, &g_dia.ed[i], RGB(150, 158, 168));
    for (int i = 0; i < g_dia.n; i++) DiaNode(mem, &g_dia.nd[i]);
    g_diaScale = keepS; g_diaOx = kox; g_diaOy = koy;

    SelectObject(mem, ob);
    DeleteDC(mem);
    *bitsOut = bits;
    return bmp;   /* 位图由调用方用完再删（像素内存归它） */
}

/* ---------- 2.6 图表往外用：导图转大纲 / 插进文档 / 插进幻灯片 ---------- */

/* 画布按 1:1 渲成 PNG 字节，调用方 free */
static unsigned char *DiaRenderPng(int *outN)
{
    *outN = 0;
    void *bits = NULL;
    HBITMAP bmp = DiaRenderToDib(&bits, DIA_CANVAS_W, DIA_CANVAS_H);
    if (!bmp || !bits) return NULL;
    unsigned char *rgba = (unsigned char *)malloc((size_t)DIA_CANVAS_W * DIA_CANVAS_H * 4);
    unsigned char *out = NULL;
    if (rgba)
    {
        unsigned char *s = (unsigned char *)bits;
        for (int i = 0; i < DIA_CANVAS_W * DIA_CANVAS_H; i++)
        {
            rgba[i * 4 + 0] = s[i * 4 + 2];
            rgba[i * 4 + 1] = s[i * 4 + 1];
            rgba[i * 4 + 2] = s[i * 4 + 0];
            rgba[i * 4 + 3] = 255;
        }
        int n = 0;
        if (!PngEncodeRGBA(rgba, DIA_CANVAS_W, DIA_CANVAS_H, &out, &n)) out = NULL;
        else *outN = n;
        free(rgba);
    }
    DeleteObject(bmp);
    return out;
}

/* 把临时大纲里的页追加到当前幻灯片末尾（页里只有标题框与正文框） */
static int DiaDeckAppend(const QSl *src, int p)
{
    if (!g_deckInit) { QSlInit(&g_deck); g_deckInit = 1; }
    int into = QSlAddPage(&g_deck, g_deck.np - 1);
    if (into < 0) return -1;
    QSlPage *dst = &g_deck.p[into];
    const QSlPage *sp = &src->p[p];
    for (int b = 0; b < sp->nb && b < dst->nb; b++)
        QSlSetText(&g_deck, into, b, sp->b[b].t ? sp->b[b].t : L"");
    return into;
}

static void DiaToSlides(void)
{
    QSl tmp;
    int np = QdOutlineSlides(&g_dia, &tmp);
    if (np <= 0)
    {
        MessageBoxW(g_diaWnd, L"流程图还不能转大纲，先点「思维导图」再转。", APP_NAME, MB_ICONINFORMATION);
        return;
    }
    if (!g_deckInit) { QSlInit(&g_deck); g_deckInit = 1; }
    /* 幻灯片还是初始那一页（标题框写着「幻灯片标题」）就先当空白处理，转完顶掉 */
    int fresh = (g_deck.np == 1 && lstrcmpW(QSlBoxText(&g_deck, 0, 0), L"幻灯片标题") == 0);
    int base = g_deck.np, ok = 0;
    for (int p = 0; p < tmp.np; p++)
    {
        if (DiaDeckAppend(&tmp, p) < 0) break;
        ok++;
    }
    QSlFree(&tmp);
    if (!ok)
    {
        MessageBoxW(g_diaWnd, L"幻灯片页数满了，先删几页再转。", APP_NAME, MB_ICONWARNING);
        return;
    }
    if (fresh && g_deck.np > ok) QSlDelPage(&g_deck, 0);   /* 空白的初始页不要 */
    g_deck.cur = fresh ? 0 : base;
    g_deck.dirty = 1;
    SlideMode(1);
    wchar_t msg[200];
    wsprintfW(msg, L"已转成 %d 页大纲，追加到幻灯片末尾。", ok);
    DiaSay(msg);
}

/* 按版心宽度自适应：宽度铺满版心（留 12px 呼吸），高度按画布比例，超出就反过来按高度缩 */
static void DiaCanvasToDocSize(int *ow, int *oh)
{
    int cw = QDocCW(&g_doc), ch = QDocCH(&g_doc);
    if (cw < 200) cw = CONTENT_W;
    if (ch < 200) ch = CONTENT_H;
    int w = cw - 12, h = (int)((double)w * DIA_CANVAS_H / DIA_CANVAS_W);
    int maxh = ch - 12;
    if (h > maxh) { h = maxh; w = (int)((double)h * DIA_CANVAS_W / DIA_CANVAS_H); }
    if (w < 120) w = 120;
    if (h < 90) h = 90;
    *ow = w;
    *oh = h;
}

static void DiaInsertDoc(void)
{
    int pn = 0;
    unsigned char *png = DiaRenderPng(&pn);
    if (!png)
    {
        MessageBoxW(g_diaWnd, L"渲不出这张图。", APP_NAME, MB_ICONWARNING);
        return;
    }
    int nw = 0, nh = 0;
    DiaCanvasToDocSize(&nw, &nh);          /* 2.7：按版心自适应，不再是死板 700×420 */
    UndoPush();
    int ok = QDocInsertImageBytes(&g_doc, png, pn, nw, nh);
    free(png);
    if (!ok)
    {
        MessageBoxW(g_diaWnd, L"这张图插不进文档。", APP_NAME, MB_ICONERROR);
        return;
    }
    ImgCacheClear();
    if (g_pageTab != 0) SheetMode(0);
    AfterEdit();
    wchar_t m[160];
    wsprintfW(m, L"图已经插到文档光标处（%d×%d，按版心自适应）。", nw, nh);
    DiaSay(m);
}

static void DiaInsertSlide(void)
{
    int pn = 0;
    unsigned char *png = DiaRenderPng(&pn);
    if (!png)
    {
        MessageBoxW(g_diaWnd, L"渲不出这张图。", APP_NAME, MB_ICONWARNING);
        return;
    }
    if (!g_deckInit) { QSlInit(&g_deck); g_deckInit = 1; }
    /* 当前页已经有字，就在后面新起一页放图，免得图压住正文 */
    if (g_deck.cur >= 0)
    {
        int has = 0;
        for (int i = 0; i < g_deck.p[g_deck.cur].nb; i++)
            if (!QSlBoxIsImage(&g_deck, g_deck.cur, i) && QSlBoxLen(&g_deck, g_deck.cur, i) > 0) { has = 1; break; }
        if (has)
        {
            int np2 = QSlAddPage(&g_deck, g_deck.cur);
            if (np2 >= 0)
            {
                g_deck.cur = np2;
                QSlSetText(&g_deck, np2, 0, L"");
                if (g_deck.p[np2].nb > 1) QSlSetText(&g_deck, np2, 1, L"");
            }
        }
    }
    /* 空白页上那两个占位框先清空，免得图压着「幻灯片标题」 */
    if (g_deck.np == 1 && lstrcmpW(QSlBoxText(&g_deck, 0, 0), L"幻灯片标题") == 0)
    {
        QSlSetText(&g_deck, 0, 0, L"");
        if (g_deck.p[0].nb > 1) QSlSetText(&g_deck, 0, 1, L"");
    }
    int fill = (GetKeyState(VK_CONTROL) & 0x8000) ? 1 : 0;   /* 2.7：按住 Ctrl 点「插幻灯」= 铺满画布档 */
    int bw, bh;
    if (fill)
    {
        bw = g_deck.w;
        bh = (int)((double)bw * DIA_CANVAS_H / DIA_CANVAS_W);
    }
    else
    {
        bw = (int)(g_deck.w * 0.84);
        bh = (int)(DIA_CANVAS_H * (double)bw / DIA_CANVAS_W);
        if (bh > g_deck.h * 0.78) { bh = (int)(g_deck.h * 0.78); bw = (int)(DIA_CANVAS_W * (double)bh / DIA_CANVAS_H); }
    }
    int bx = (g_deck.w - bw) / 2, by = (g_deck.h - bh) / 2;
    int k = QSlAddImageBox(&g_deck, g_deck.cur, png, pn, bx, by, bw, bh);
    free(png);
    if (k < 0)
    {
        MessageBoxW(g_diaWnd, L"这一页放不下更多框了。", APP_NAME, MB_ICONWARNING);
        return;
    }
    g_deck.cb = k;
    g_deck.dirty = 1;
    SlideMode(1);
    DiaSay(fill ? L"图已经铺满当前幻灯片（铺满画布档）。" : L"图已经放进当前幻灯片（按住 Ctrl 点这个键可铺满画布）。");
}

static void DiaExportMm(void)
{
    DiaEnsure();
    wchar_t path[MAX_PATH] = L"图表.mm";
    if (!PickPath(TRUE, L"FreeMind 导图 (*.mm)\0*.mm\0所有文件 (*.*)\0*.*\0", L"mm", path)) return;
    if (QdExportMm(&g_dia, path)) MessageBoxW(g_diaWnd, L"已导出 .mm，FreeMind / XMind 都能直接开。", APP_NAME, MB_ICONINFORMATION);
    else MessageBoxW(g_diaWnd, L"导出 .mm 失败，看看目录能不能写。", APP_NAME, MB_ICONWARNING);
}

static void DiaExportMd(void)
{
    DiaEnsure();
    wchar_t path[MAX_PATH] = L"图表.md";
    if (!PickPath(TRUE, L"Markdown (*.md)\0*.md\0所有文件 (*.*)\0*.*\0", L"md", path)) return;
    if (QdExportMd(&g_dia, path)) MessageBoxW(g_diaWnd, L"已导出 Markdown。", APP_NAME, MB_ICONINFORMATION);
    else MessageBoxW(g_diaWnd, L"导出 Markdown 失败，看看目录能不能写。", APP_NAME, MB_ICONWARNING);
}

static void DiaExportPdf(void)
{
    DiaEnsure();
    wchar_t path[MAX_PATH] = L"图表.pdf";
    if (!PickPath(TRUE, L"PDF 文件 (*.pdf)\0*.pdf\0所有文件 (*.*)\0*.*\0", L"pdf", path)) return;

    void *bits = NULL;
    HBITMAP bmp = DiaRenderToDib(&bits, DIA_CANVAS_W, DIA_CANVAS_H);
    if (!bmp || !bits) { MessageBoxW(g_diaWnd, L"导出 PDF 失败：建不了位图。", APP_NAME, MB_ICONWARNING); return; }

    unsigned char *rgb = (unsigned char *)malloc((size_t)DIA_CANVAS_W * DIA_CANVAS_H * 3);
    int ok = 0;
    if (rgb)
    {
        unsigned char *s = (unsigned char *)bits;
        for (int i = 0; i < DIA_CANVAS_W * DIA_CANVAS_H; i++)
        {
            rgb[i * 3 + 0] = s[i * 4 + 2];
            rgb[i * 3 + 1] = s[i * 4 + 1];
            rgb[i * 3 + 2] = s[i * 4 + 0];
        }
        ok = QdWritePdfImage(rgb, DIA_CANVAS_W, DIA_CANVAS_H, path);
        free(rgb);
    }
    DeleteObject(bmp);
    if (ok) MessageBoxW(g_diaWnd, L"已导出 PDF（一页，按画布 960×540 出图）。", APP_NAME, MB_ICONINFORMATION);
    else MessageBoxW(g_diaWnd, L"PDF 写盘失败，看看目录能不能写。", APP_NAME, MB_ICONWARNING);
}

static void DiaDoBtn(int id)
{
    switch (id)
    {
    case 1: /* 新建 */
        DiaEnsure();
        QdFree(&g_dia);
        QdInit(&g_dia, g_dia.kind);
        g_dia.n = 0; g_dia.en = 0;
        g_diaPath[0] = 0;
        g_diaSel = -1; g_diaEdit = 0; g_diaDirty = 0;
        DiaAddChild();
        InvalidateRect(g_diaWnd, NULL, FALSE);
        DiaTitle();
        break;
    case 2: DiaOpenDlg(); break;
    case 3: DiaSave(); break;
    case 4: DiaSetKind(1); break;
    case 5: DiaSetKind(0); break;
    case 6: DiaAddChild(); break;
    case 7: DiaAddSibling(); break;
    case 8: DiaRename(); break;
    case 9: DiaDelNode(); break;
    case 10: DiaExportPng(); break;
    case 11: DiaExportMm(); break;
    case 12: DiaExportMd(); break;
    case 13: DiaExportPdf(); break;
    case 14: DiaOpenDlg(); break;
    case 15: DiaToSlides(); break;
    case 16: DiaInsertDoc(); break;
    case 17: DiaInsertSlide(); break;
    }
}

static LRESULT CALLBACK DiaProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg)
    {
    case WM_PAINT:
    {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        HDC mem = CreateCompatibleDC(dc);
        HBITMAP bmp = CreateCompatibleBitmap(dc, rc.right, rc.bottom);
        HGDIOBJ ob = SelectObject(mem, bmp);
        DiaPaint(mem, rc.right, rc.bottom);
        BitBlt(dc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
        SelectObject(mem, ob);
        DeleteObject(bmp);
        DeleteDC(mem);
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_SIZE:
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;

    case WM_LBUTTONDOWN:
    {
        int mx = (int)(short)LOWORD(lp), my = (int)(short)HIWORD(lp);
        if (my < DIA_BAR)
        {
            for (int i = 0; i < g_diaBtnN; i++)
                if (mx >= g_diaBtnR[i].left && mx <= g_diaBtnR[i].right &&
                    my >= g_diaBtnR[i].top && my <= g_diaBtnR[i].bottom)   /* 2.6：两行按钮要连 y 一起判 */
                { DiaDoBtn(g_diaBtnId[i]); return 0; }
            return 0;
        }
        int hit = DiaHit(mx, my);
        if (hit != g_diaSel) g_diaEdit = 0;
        g_diaSel = hit;
        if (hit >= 0)
        {
            g_diaDrag = 1;
            g_diaGrab.x = mx; g_diaGrab.y = my;
            g_diaGrabX = g_dia.nd[hit].x;
            g_diaGrabY = g_dia.nd[hit].y;
            SetCapture(hwnd);
        }
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }

    case WM_MOUSEMOVE:
    {
        if (g_diaDrag && g_diaSel >= 0)
        {
            int mx = (int)(short)LOWORD(lp), my = (int)(short)HIWORD(lp);
            g_dia.nd[g_diaSel].x = g_diaGrabX + DiaUX(mx) - DiaUX(g_diaGrab.x);
            g_dia.nd[g_diaSel].y = g_diaGrabY + DiaUY(my) - DiaUY(g_diaGrab.y);
            {   /* 2.5：落点吸附——4 px 网格 + 别的节点左中右/上中下对齐 */
                QdNode *sn = &g_dia.nd[g_diaSel];
                int nx = sn->x, ny = sn->y;
                QdSnap(&g_dia, g_diaSel, &nx, &ny, sn->w, sn->h);
                sn->x = nx; sn->y = ny;
            }
            g_diaDirty = 1;
            InvalidateRect(hwnd, NULL, FALSE);
            DiaTitle();
        }
        else
        {
            int mx = (int)(short)LOWORD(lp), my = (int)(short)HIWORD(lp);
            int hv = (my >= DIA_BAR) ? DiaHit(mx, my) : -1;
            if (hv != g_diaHover) { g_diaHover = hv; }
        }
        return 0;
    }

    case WM_LBUTTONUP:
        if (g_diaDrag) { g_diaDrag = 0; ReleaseCapture(); }
        return 0;

    case WM_LBUTTONDBLCLK:
    {
        int mx = (int)(short)LOWORD(lp), my = (int)(short)HIWORD(lp);
        if (my < DIA_BAR) { DiaDoBtn(0); return 0; }
        int hit = DiaHit(mx, my);
        if (hit >= 0)
        {
            g_diaSel = hit;
            g_diaEdit = 0;
            DiaRename();
        }
        return 0;
    }

    case WM_CHAR:
        return 0;

    case WM_KEYDOWN:
    {
        int vk = (int)wp;
        int ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        if (ctrl && (vk == 'S')) { DiaSave(); return 0; }

        switch (vk)
        {
        case VK_TAB:    /* 2.5：Tab 在节点间走，Shift+Tab 往回 */
            if (g_dia.n > 0)
            {
                int sh = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
                if (g_diaSel < 0) g_diaSel = 0;
                else if (sh) g_diaSel = (g_diaSel <= 0) ? g_dia.n - 1 : g_diaSel - 1;
                else g_diaSel = (g_diaSel + 1 >= g_dia.n) ? 0 : g_diaSel + 1;
            }
            break;
        case VK_RETURN:
            if (ctrl) DiaAddChild();          /* Ctrl+回车 快速加子节点 */
            else if (g_diaSel >= 0) DiaRename();   /* 回车 改这个节点的字 */
            else DiaAddChild();
            break;
        case VK_DELETE: DiaDelNode(); break;
        case VK_F2:     DiaRename(); break;
        case VK_F5:     DiaLayout(); break;
        case VK_LEFT:   if (g_diaSel > 0) g_diaSel--; break;
        case VK_RIGHT:  if (g_diaSel + 1 < g_dia.n) g_diaSel++; break;
        }
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }

    case WM_MOUSEWHEEL:
    {
        int d = GET_WHEEL_DELTA_WPARAM(wp);
        double s = g_diaScale * (d > 0 ? 1.1 : 0.9);
        if (s < 0.3) s = 0.3;
        if (s > 2.0) s = 2.0;
        g_diaScale = s;
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }

    case WM_CLOSE:
        ShowWindow(hwnd, SW_HIDE);
        return 0;

    case WM_GETMINMAXINFO:
    {
        MINMAXINFO *mi = (MINMAXINFO *)lp;
        mi->ptMinTrackSize.x = 720;
        mi->ptMinTrackSize.y = 480;
        return 0;
    }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void DiaCreateWindow(void)
{
    if (g_diaWnd && IsWindow(g_diaWnd)) return;

    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    wc.lpfnWndProc = DiaProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.lpszClassName = L"QuiddreDiagram";
    wc.hIcon = LoadIconW(wc.hInstance, MAKEINTRESOURCEW(2));
    RegisterClassExW(&wc);

    g_diaWnd = CreateWindowExW(0, L"QuiddreDiagram", L"Quiddre Officer 图表",
                               WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                               1080, 720, NULL, NULL, wc.hInstance, NULL);
    if (g_diaWnd) ShowWindow(g_diaWnd, SW_SHOW);
}

/* 打开一个 .qrdm；path 为空就起一个空白导图 */
static BOOL DiaOpenPath(const wchar_t *path)
{
    DiaEnsure();
    DiaCreateWindow();

    if (path && path[0])
    {
        Qd tmp;
        int L = (int)lstrlenW(path);
        int imp = 0, isDrawio = 0;
        if (L > 7 && (path[L - 7] == L'.') && (path[L - 6] == L'd' || path[L - 6] == L'D'))
            isDrawio = 1;
        /* 先按目标类型初始化：导入函数按 d->kind 决定 .mm/.opml 的重排方式 */
        QdInit(&tmp, isDrawio ? 0 : 1);   /* 0=流程图，1=思维导图 */
        if (L > 3 && (path[L - 3] == L'.') && (path[L - 2] == L'm' || path[L - 2] == L'M') && (path[L - 1] == L'm' || path[L - 1] == L'M'))
            imp = QdImportMm(&tmp, path) ? 1 : -1;
        else if (L > 5 && (path[L - 5] == L'.') && (path[L - 4] == L'o' || path[L - 4] == L'O'))
            imp = QdImportOpml(&tmp, path) ? 1 : -1;
        else if (isDrawio)
            imp = QdImportDrawio(&tmp, path) ? 1 : -1;

        if (imp > 0)
        {
            QdFree(&g_dia);
            g_dia = tmp;
            g_diaInit = 1;
            /* .drawio 当流程图看，.mm / .opml 当思维导图看 */
            if (g_dia.kind)   /* 导图的父子线要靠连线画出来，补一遍 */
                for (int q = 0; q < g_dia.n; q++)
                    if (g_dia.nd[q].parent) DiaEnsureEdge(g_dia.nd[q].parent, g_dia.nd[q].id);
            g_diaPath[0] = 0;          /* 导入是只读的，存盘另存 .qrdm */
            g_diaDirty = 1;
            g_diaSel = -1;
            g_diaEdit = 0;
            DiaTitle();
            if (g_diaWnd) { ShowWindow(g_diaWnd, SW_SHOW); SetForegroundWindow(g_diaWnd); InvalidateRect(g_diaWnd, NULL, FALSE); }
            DiaSay(L"已把外部图导进来（只读），改完请另存 .qrdm。");
            return TRUE;
        }
        if (imp < 0)
        {
            QdFree(&tmp);
            MessageBoxW(g_diaWnd, L"这个文件读不出来：只认 FreeMind .mm、OPML、draw.io .drawio。", APP_NAME, MB_ICONWARNING);
            return FALSE;
        }

        if (!QdLoad(&tmp, path))
        {
            QdFree(&tmp);
            return FALSE;
        }
        QdFree(&g_dia);
        g_dia = tmp;
        g_diaInit = 1;
        lstrcpynW(g_diaPath, path, MAX_PATH);
        g_diaDirty = 0;
        g_diaSel = -1;
        g_diaEdit = 0;
        if (g_dia.n == 0)
        {
            QdInit(&g_dia, g_dia.kind);
            int id = QdAddNode(&g_dia, 0, L"中心主题", 1, 400, 240, 168, 56);
            g_diaSel = QdIndexById(&g_dia, id);
            g_diaDirty = 0;
        }
        if (g_dia.kind == 1 && g_dia.n > 0) QdLayoutMind(&g_dia);
    }
    else
    {
        QdFree(&g_dia);
        QdInit(&g_dia, 1);
        g_diaInit = 1;
        g_diaPath[0] = 0;
        int id = QdAddNode(&g_dia, 0, L"中心主题", 1, 400, 240, 168, 56);
        g_diaSel = QdIndexById(&g_dia, id);
        g_diaDirty = 0;
    }

    DiaTitle();
    if (g_diaWnd)
    {
        ShowWindow(g_diaWnd, SW_SHOW);
        SetForegroundWindow(g_diaWnd);
        InvalidateRect(g_diaWnd, NULL, FALSE);
    }
    return TRUE;
}

#endif /* DIAWIN_H */
