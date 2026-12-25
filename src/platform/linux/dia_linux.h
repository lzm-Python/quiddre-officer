/*
 * dia_linux.h - Quiddre Officer Linux 端图表窗口（QRDM，2.3）
 *
 * 与 Windows 的 diawin.h 同一套行为：独立 X11 窗口、自己的工具栏、画布按窗口
 * 等比缩放。这里由 main_linux.c 包含，借用外壳的 W2U / U2W / FillR / RoundR /
 * UiText / UiTextW，事件在主循环里按窗口号转进来（DiaWinEvent）。
 */
#ifndef DIA_LINUX_H
#define DIA_LINUX_H

#include "qrdm.h"

#define DCAN_W   960
#define DCAN_H   540
#define DGRID    20
#define DBAR     82   /* 2.6：按钮多了，排两行 */
#define DSTAT    24

static Qd      g_dia;
static int     g_diaInit = 0;
static Window  g_diaWin = 0;
static cairo_surface_t *g_diaSurf = NULL;
static cairo_t *g_diaCr = NULL;
static int     g_diaW = 1080, g_diaH = 720;
static int     g_diaSel = -1;
static int     g_diaDirty = 0;
static char    g_diaPath[1024] = "";
static double  g_diaS = 1.0;
static double  g_diaOx = 0, g_diaOy = 0;
static int     g_diaDrag = 0;
static int     g_diaGX = 0, g_diaGY = 0;
static int     g_diaAsk = 0;                 /* 改名输入框开着 */
static wchar_t g_diaAskBuf[QD_MAXTEXT];
static int     g_diaAskLen = 0;
static XIC     g_diaIc = NULL;
static Atom    g_diaDelAtom = 0;
static int     g_diaLastClickT = 0;

/* 按钮栏：每个按钮的 x 区间与 id 在绘制时记下来 */
static struct { int x, y, w, id; } g_diaBtn[20];
static int g_diaBtnN = 0;

static void DiaPaint(void);
static void DiaOpenPath(const char *path);
static int  DiaIsPath(const char *path);
static int  DiaWinEvent(XEvent *ev);
static void DiaAct(int id);

/* ---------------- 小工具 ---------------- */

static void DiaCol(int col, double *r, double *g, double *b)
{
    static const double c[6][3] = {
        { 0.29, 0.565, 0.851 }, { 0.263, 0.627, 0.278 }, { 0.984, 0.549, 0.0 },
        { 0.898, 0.224, 0.208 }, { 0.557, 0.141, 0.667 }, { 0.376, 0.490, 0.545 }
    };
    if (col < 0) col = 0;
    *r = c[col % 6][0]; *g = c[col % 6][1]; *b = c[col % 6][2];
}

/* COLORREF(0x00BBGGRR) → cairo 的 0..1 三通道 */
static void DiaRef(unsigned int cref, double *r, double *g, double *b)
{
    *r = (cref & 0xFF) / 255.0;
    *g = ((cref >> 8) & 0xFF) / 255.0;
    *b = ((cref >> 16) & 0xFF) / 255.0;
}

static void DiaView(void)
{
    double cw = g_diaW - 40.0, ch = g_diaH - DBAR - DSTAT - 32.0;
    if (cw < 100) cw = 100;
    if (ch < 100) ch = 100;
    double sx = cw / DCAN_W, sy = ch / DCAN_H;
    g_diaS = sx < sy ? sx : sy;
    if (g_diaS > 2.0) g_diaS = 2.0;
    g_diaOx = (g_diaW - DCAN_W * g_diaS) / 2.0;
    g_diaOy = DBAR + 16.0 + (ch - DCAN_H * g_diaS) / 2.0;
}

static double DiaX(double x) { return g_diaOx + x * g_diaS; }
static double DiaY(double y) { return g_diaOy + y * g_diaS; }
static double DiaUX(double x) { return (x - g_diaOx) / g_diaS; }
static double DiaUY(double y) { return (y - g_diaOy) / g_diaS; }

/* 节点文字：按 \n 分行居中 */
static void DiaNodeText(cairo_t *cr, const QdNode *n)
{
    char u8[QD_MAXTEXT * 4];
    wchar_t tmp[QD_MAXTEXT];
    wcscpy(tmp, n->text);
    int lines = 1;
    for (const wchar_t *p = tmp; *p; p++) if (*p == L'\n') lines++;
    int px = (int)(15 * g_diaS);
    if (px < 8) px = 8;
    double lh = 18 * g_diaS;
    double top = DiaY(n->y) + ((n->h * g_diaS) - lines * lh) / 2.0;
    wchar_t *p = tmp;
    cairo_set_source_rgb(cr, 0.15, 0.165, 0.19);
    for (int i = 0; i < lines; i++)
    {
        wchar_t *nl = wcschr(p, L'\n');
        if (nl) *nl = 0;
        if (W2U(p, u8, sizeof(u8) / 4) >= 0)
        {
            double tw = UiTextW(cr, px, 0, u8);
            UiText(cr, DiaX(n->x) + (n->w * g_diaS - tw) / 2.0, top + i * lh, px, 0, u8);
        }
        if (!nl) break;
        p = nl + 1;
    }
}

static void DiaShape(cairo_t *cr, double x, double y, double w, double h, int shape,
                     double fr, double fg, double fb, double lr, double lg, double lb)
{
    cairo_new_path(cr);
    switch (shape)
    {
    case 1: /* 圆角 */
        RoundR(cr, x, y, w, h, 8, fr, fg, fb, 1);
        RoundR(cr, x, y, w, h, 8, lr, lg, lb, 0);
        return;
    case 2: /* 菱形 */
        cairo_move_to(cr, x + w / 2, y); cairo_line_to(cr, x + w, y + h / 2);
        cairo_line_to(cr, x + w / 2, y + h); cairo_line_to(cr, x, y + h / 2);
        cairo_close_path(cr);
        break;
    case 3: /* 椭圆 */
        cairo_save(cr);
        cairo_translate(cr, x + w / 2, y + h / 2);
        cairo_scale(cr, w / 2, h / 2);
        cairo_arc(cr, 0, 0, 1, 0, 2 * M_PI);
        cairo_restore(cr);
        break;
    case 4: /* 平行四边形 */
    {
        double k = h / 3;
        cairo_move_to(cr, x + k, y); cairo_line_to(cr, x + w, y);
        cairo_line_to(cr, x + w - k, y + h); cairo_line_to(cr, x, y + h);
        cairo_close_path(cr);
        break;
    }
    case 5: /* 文档形 */
    {
        double k = h / 6;
        cairo_move_to(cr, x, y); cairo_line_to(cr, x + w, y);
        cairo_line_to(cr, x + w, y + h - k);
        cairo_curve_to(cr, x + w * 0.62, y + h - k * 2.2, x + w * 0.38, y + h - k * 0.2,
                       x, y + h - k);
        cairo_close_path(cr);
        break;
    }
    case 6: /* 数据库柱 */
        RoundR(cr, x, y, w, h, w / 2, fr, fg, fb, 1);
        RoundR(cr, x, y, w, h, w / 2, lr, lg, lb, 0);
        return;
    case 7: /* 注释框 */
    {
        double k = h / 6;
        cairo_move_to(cr, x, y); cairo_line_to(cr, x + w, y);
        cairo_line_to(cr, x + w, y + h - k);
        cairo_line_to(cr, x + w / 3, y + h - k);
        cairo_line_to(cr, x + w / 3, y + h);
        cairo_line_to(cr, x + w / 12, y + h - k);
        cairo_line_to(cr, x, y + h - k);
        cairo_close_path(cr);
        break;
    }
    default:
        cairo_rectangle(cr, x, y, w, h);
        break;
    }
    cairo_set_source_rgb(cr, fr, fg, fb);
    cairo_fill_preserve(cr);
    cairo_set_source_rgb(cr, lr, lg, lb);
    cairo_set_line_width(cr, 1.6);
    cairo_stroke(cr);
}

static void DiaArrow(cairo_t *cr, double x1, double y1, double x2, double y2,
                     double r, double g, double b)
{
    double dx = x2 - x1, dy = y2 - y1;
    double len = sqrt(dx * dx + dy * dy);
    if (len < 2) return;
    dx /= len; dy /= len;
    double a = 9 * g_diaS / (g_diaS > 0 ? g_diaS : 1) * g_diaS, bb = 4.5 * g_diaS;
    a = 9 * g_diaS; bb = 4.5 * g_diaS;
    cairo_new_path(cr);
    cairo_move_to(cr, x2, y2);
    cairo_line_to(cr, x2 - dx * a - dy * bb, y2 - dy * a + dx * bb);
    cairo_line_to(cr, x2 - dx * a + dy * bb, y2 - dy * a - dx * bb);
    cairo_close_path(cr);
    cairo_set_source_rgb(cr, r, g, b);
    cairo_fill(cr);
}

static void DiaEdge(cairo_t *cr, const QdEdge *e)
{
    int fi = QdIndexById(&g_dia, e->from), ti = QdIndexById(&g_dia, e->to);
    if (fi < 0 || ti < 0) return;
    QdNode *a = &g_dia.nd[fi], *b = &g_dia.nd[ti];

    cairo_set_source_rgb(cr, 0.588, 0.62, 0.659);
    cairo_set_line_width(cr, 2);

    /* 2.5：正交线交给模型绕开中间节点 */
    if (e->kind == 0)
    {
        QdPath pt;
        int ei = (int)(e - g_dia.ed);
        if (QdRouteOrtho(&g_dia, ei, &pt) && pt.n >= 2)
        {
            cairo_move_to(cr, DiaX(pt.x[0]), DiaY(pt.y[0]));
            for (int k = 1; k < pt.n; k++)
                cairo_line_to(cr, DiaX(pt.x[k]), DiaY(pt.y[k]));
            cairo_stroke(cr);
            DiaArrow(cr, DiaX(pt.x[pt.n - 2]), DiaY(pt.y[pt.n - 2]),
                     DiaX(pt.x[pt.n - 1]), DiaY(pt.y[pt.n - 1]), 0.588, 0.62, 0.659);
            return;
        }
    }

    double ax, bx;
    if (b->x + b->w / 2 >= a->x + a->w / 2) { ax = a->x + a->w; bx = b->x; }
    else { ax = a->x; bx = b->x + b->w; }
    double x1 = DiaX(ax), y1 = DiaY(a->y + a->h / 2.0);
    double x2 = DiaX(bx), y2 = DiaY(b->y + b->h / 2.0);

    if (e->kind == 1)
    {
        double k = fabs(x2 - x1) / 2 + 12;
        double c1 = x1 + (x2 >= x1 ? k : -k), c2 = x2 + (x2 >= x1 ? -k : k);
        cairo_move_to(cr, x1, y1);
        cairo_curve_to(cr, c1, y1, c2, y2, x2, y2);
    }
    else
    {
        cairo_move_to(cr, x1, y1);
        cairo_line_to(cr, x2, y2);
    }
    cairo_stroke(cr);
    DiaArrow(cr, x2 - (x2 >= x1 ? 8 : -8), y2, x2, y2, 0.588, 0.62, 0.659);
}

static void DiaPaint(void)
{
    if (!g_diaWin) return;
    if (!g_diaSurf || !g_diaCr)
    {
        XWindowAttributes wa;
        if (!XGetWindowAttributes(g_dpy, g_diaWin, &wa)) return;
        g_diaW = wa.width;
        g_diaH = wa.height;
        g_diaSurf = cairo_xlib_surface_create(g_dpy, g_diaWin, DefaultVisual(g_dpy, 0),
                                             g_diaW, g_diaH);
        g_diaCr = cairo_create(g_diaSurf);
    }
    cairo_t *cr = g_diaCr;
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    FillR(cr, 0, 0, g_diaW, g_diaH, 0.957, 0.965, 0.976);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
    DiaView();

    /* 工具栏 */
    FillR(cr, 0, 0, g_diaW, DBAR, 0.984, 0.973, 0.945);
    HLine(cr, 0, DBAR - 1, g_diaW, 0.886, 0.863, 0.816);

    static const struct { int id; const char *t; } B[] = {
        { 1, "新建" }, { 2, "打开" }, { 3, "保存" }, { 4, "思维导图" },
        { 5, "流程图" }, { 6, "加子节点" }, { 7, "加兄弟" }, { 8, "改文字" },
        { 9, "删除节点" }, { 10, "PNG" }, { 11, ".mm" },
        { 12, "MD" }, { 13, "PDF" }, { 14, "导入" },
        { 15, "转幻灯" }, { 16, "插文档" }, { 17, "插幻灯" }, { 0, NULL }
    };
    g_diaBtnN = 0;
    double bx = 10, by = 7;
    for (int i = 0; B[i].t; i++)
    {
        double bw = UiTextW(cr, 14, 0, B[i].t) + 16;
        if (bx + bw > g_diaW - 10) { bx = 10; by += 37; }   /* 一行放不下就换行 */
        int on = (B[i].id == 4 && g_dia.kind == 1) || (B[i].id == 5 && g_dia.kind == 0);
        if (on) RoundR(cr, bx, by, bw, 32, 5, 0.29, 0.565, 0.851, 1);
        else
        {
            RoundR(cr, bx, by, bw, 32, 5, 0.941, 0.925, 0.89, 1);
            RoundR(cr, bx, by, bw, 32, 5, 0.859, 0.831, 0.78, 0);
        }
        if (on) cairo_set_source_rgb(cr, 1, 1, 1);
        else cairo_set_source_rgb(cr, 0.227, 0.243, 0.267);
        UiText(cr, bx + 9, by + 9, 14, 0, B[i].t);
        g_diaBtn[g_diaBtnN].x = (int)bx;
        g_diaBtn[g_diaBtnN].y = (int)by;
        g_diaBtn[g_diaBtnN].w = (int)bw;
        g_diaBtn[g_diaBtnN].id = B[i].id;
        g_diaBtnN++;
        bx += bw + 6;
        if ((B[i].id == 3 || B[i].id == 5) && bx < g_diaW - 60) bx += 10;
    }

    /* 画布 */
    double cx = DiaX(0), cy = DiaY(0), cw = DCAN_W * g_diaS, chh = DCAN_H * g_diaS;
    FillR(cr, cx, cy, cw, chh, 1, 1, 1);
    cairo_set_source_rgb(cr, 0.925, 0.933, 0.949);
    cairo_set_line_width(cr, 1);
    for (int x = 0; x <= DCAN_W; x += DGRID * 2)
    {
        cairo_move_to(cr, DiaX(x) + 0.5, cy);
        cairo_line_to(cr, DiaX(x) + 0.5, cy + chh);
    }
    for (int y = 0; y <= DCAN_H; y += DGRID * 2)
    {
        cairo_move_to(cr, cx, DiaY(y) + 0.5);
        cairo_line_to(cr, cx + cw, DiaY(y) + 0.5);
    }
    cairo_stroke(cr);
    cairo_set_source_rgb(cr, 0.839, 0.859, 0.882);
    cairo_rectangle(cr, cx, cy, cw, chh);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);

    for (int i = 0; i < g_dia.en; i++) DiaEdge(cr, &g_dia.ed[i]);

    for (int i = 0; i < g_dia.n; i++)
    {
        QdNode *n = &g_dia.nd[i];
        double fr, fg, fb, lr, lg, lb;
        if (n->fill) DiaRef(n->fill, &fr, &fg, &fb);
        else { fr = 1; fg = 1; fb = 1; }
        if (n->ln) DiaRef(n->ln, &lr, &lg, &lb);
        else DiaCol(n->col, &lr, &lg, &lb);
        DiaShape(cr, DiaX(n->x), DiaY(n->y), n->w * g_diaS, n->h * g_diaS,
                 n->shape, fr, fg, fb, lr, lg, lb);
        DiaNodeText(cr, n);
    }

    if (g_diaSel >= 0 && g_diaSel < g_dia.n)
    {
        QdNode *n = &g_dia.nd[g_diaSel];
        cairo_set_source_rgba(cr, 0.25, 0.5, 0.78, 0.9);
        cairo_set_line_width(cr, 1);
        cairo_set_dash(cr, (double[]){ 4, 3 }, 2, 0);
        cairo_rectangle(cr, DiaX(n->x) - 3, DiaY(n->y) - 3,
                        n->w * g_diaS + 6, n->h * g_diaS + 6);
        cairo_stroke(cr);
        cairo_set_dash(cr, NULL, 0, 0);
    }

    /* 状态栏 */
    FillR(cr, 0, g_diaH - DSTAT, g_diaW, DSTAT, 0.984, 0.973, 0.945);
    HLine(cr, 0, g_diaH - DSTAT, g_diaW, 0.886, 0.863, 0.816);
    char st[256];
    snprintf(st, sizeof(st), "节点 %d · 连线 %d · %s · %d%%%s",
             g_dia.n, g_dia.en, g_dia.kind ? "思维导图" : "流程图",
             (int)(g_diaS * 100), g_diaDirty ? " · 未保存" : "");
    cairo_set_source_rgb(cr, 0.478, 0.502, 0.537);
    UiText(cr, 12, g_diaH - DSTAT + 5, 12, 0, st);

    /* 改名输入框 */
    if (g_diaAsk)
    {
        cairo_set_source_rgba(cr, 0, 0, 0, 0.35);
        cairo_rectangle(cr, 0, 0, g_diaW, g_diaH);
        cairo_fill(cr);
        int w = 520, h = 150;
        int x = (g_diaW - w) / 2, y = (g_diaH - h) / 2;
        FillR(cr, x, y, w, h, 1, 1, 1);
        cairo_set_source_rgb(cr, 0.55, 0.58, 0.64);
        cairo_rectangle(cr, x, y, w, h);
        cairo_stroke(cr);
        cairo_set_source_rgb(cr, 0.13, 0.16, 0.24);
        UiText(cr, x + 20, y + 14, 15, 1, "节点文字");
        cairo_set_source_rgb(cr, 0.42, 0.45, 0.50);
        UiText(cr, x + 20, y + 40, 12, 0, "要换行就写两个字符 \\n；回车确定，Esc 取消");
        FillR(cr, x + 20, y + 64, w - 40, 30, 0.98, 0.98, 0.99);
        cairo_set_source_rgb(cr, 0.70, 0.74, 0.82);
        cairo_rectangle(cr, x + 20, y + 64, w - 40, 30);
        cairo_stroke(cr);
        char u8[QD_MAXTEXT * 4];
        W2U(g_diaAskBuf, u8, sizeof(u8) / 4);
        cairo_set_source_rgb(cr, 0.10, 0.11, 0.13);
        UiText(cr, x + 26, y + 69, 13, 0, u8);
        double tw = UiTextW(cr, 13, 0, u8);
        cairo_rectangle(cr, x + 26 + tw + 1, y + 68, 1.4, 20);
        cairo_fill(cr);
        FillR(cr, x + w - 94, y + 106, 74, 26, 0.16, 0.38, 0.72);
        cairo_set_source_rgb(cr, 1, 1, 1);
        UiText(cr, x + w - 94 + 22, y + 111, 13, 0, "确定");
    }

    cairo_surface_flush(g_diaSurf);
    XFlush(g_dpy);
}

static int DiaHit(int mx, int my)
{
    for (int i = g_dia.n - 1; i >= 0; i--)
    {
        QdNode *n = &g_dia.nd[i];
        double x = DiaX(n->x), y = DiaY(n->y);
        double w = n->w * g_diaS, h = n->h * g_diaS;
        if (mx >= x && mx <= x + w && my >= y && my <= y + h) return i;
    }
    return -1;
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
    if (minx >= 0 && miny >= 0 && maxx <= DCAN_W - 20 && maxy <= DCAN_H - 20) return;
    int dx = 40 - minx, dy = 40 - miny;
    for (int i = 0; i < g_dia.n; i++) { g_dia.nd[i].x += dx; g_dia.nd[i].y += dy; }
    g_diaDirty = 1;
}

static void DiaSaveTo(const char *path)
{
    wchar_t wp[1024];
    U2W(path, wp, 1024);
    if (!g_diaInit) { QdInit(&g_dia, 1); g_diaInit = 1; }
    if (QdSave(&g_dia, wp))
    {
        snprintf(g_diaPath, sizeof(g_diaPath), "%s", path);
        g_diaDirty = 0;
    }
    else Say("图表存盘失败，看看目录能不能写");
}

static void DiaSave(void)
{
    if (g_diaPath[0]) { DiaSaveTo(g_diaPath); return; }
    char p[1024];
    const char *h = getenv("HOME");
    if (!h) h = ".";
    snprintf(p, sizeof(p), "%s/文档/未命名.qrdm", h);
    DiaSaveTo(p);
}

static void DiaOpenDlg(void)
{
    Say("在文件管理器里双击 .qrdm 就会开在这里；想开别的用「打开」按钮挑文件也行");
}

/* 补一条父子连线：导图靠布局补，流程图得自己补 */
static void DiaEnsureEdge(int from, int to)
{
    if (!from || !to || from == to) return;
    for (int j = 0; j < g_dia.en; j++)
        if (g_dia.ed[j].from == from && g_dia.ed[j].to == to) return;
    QdAddEdge(&g_dia, from, to, g_dia.kind ? 1 : 0, L"");
}

static void DiaRelayout(void)
{
    if (g_dia.kind) QdLayoutMind(&g_dia);
    else QdLayoutFlow(&g_dia);
}

static void DiaAddChild(void)
{
    if (!g_diaInit) { QdInit(&g_dia, 1); g_diaInit = 1; }
    if (g_dia.n == 0)
    {
        int id = QdAddNode(&g_dia, 0, L"中心主题", 1, 400, 240, 168, 56);
        g_diaSel = QdIndexById(&g_dia, id);
    }
    else
    {
        int si = g_diaSel >= 0 ? g_diaSel : 0;
        QdNode *p = &g_dia.nd[si];
        /* 导图：先按父节点右侧摆个临时位置，布局会再算；流程图：交给网格摊开 */
        int px = g_dia.kind ? p->x + p->w + 72 : 0;
        int py = g_dia.kind ? p->y : 0;
        int id = QdAddNode(&g_dia, p->id, L"新节点", 1, px, py, 140, 48);
        DiaEnsureEdge(p->id, id);
        g_diaSel = QdIndexById(&g_dia, id);
    }
    DiaRelayout();
    DiaFit();
    g_diaDirty = 1;
}

static void DiaAddSibling(void)
{
    if (g_dia.n == 0) { DiaAddChild(); return; }
    int si = g_diaSel >= 0 ? g_diaSel : 0;
    QdNode *n = &g_dia.nd[si];
    if (n->parent == 0) { DiaAddChild(); return; }   /* 根没有兄弟，按子节点处理 */
    int oy = g_dia.kind ? n->y + n->h + 16 : 0;
    int id = QdAddNode(&g_dia, n->parent, L"新节点", 1, n->x, oy, n->w, n->h);
    DiaEnsureEdge(n->parent, id);
    g_diaSel = QdIndexById(&g_dia, id);
    DiaRelayout();
    DiaFit();
    g_diaDirty = 1;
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
    g_diaDirty = 1;
}

/* ---------- 2.6 图表往外用：导图转大纲 / 插进文档 / 插进幻灯片 ---------- */

typedef struct { unsigned char *p; int n, cap; } DiaPngBuf;

static cairo_status_t DiaPngChunk(void *cl, const unsigned char *data, unsigned int len)
{
    DiaPngBuf *b = (DiaPngBuf *)cl;
    if (b->n + (int)len > b->cap)
    {
        int cap = b->cap ? b->cap : 65536;
        while (cap < b->n + (int)len) cap *= 2;
        unsigned char *np = (unsigned char *)realloc(b->p, (size_t)cap);
        if (!np) return CAIRO_STATUS_WRITE_ERROR;
        b->p = np;
        b->cap = cap;
    }
    memcpy(b->p + b->n, data, len);
    b->n += (int)len;
    return CAIRO_STATUS_SUCCESS;
}

/* 画布按 1:1 渲成 PNG 字节，调用方 free */
static unsigned char *DiaRenderPng(int *outN)
{
    *outN = 0;
    if (!g_diaSurf) return NULL;
    cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, DCAN_W, DCAN_H);
    cairo_t *cr = cairo_create(s);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_rectangle(cr, 0, 0, DCAN_W, DCAN_H);
    cairo_fill(cr);
    PangoLayout *saveLay = g_uiLay;
    g_uiLay = NULL;
    double ks = g_diaS, kx = g_diaOx, ky = g_diaOy;
    g_diaS = 1.0; g_diaOx = 0; g_diaOy = 0;
    for (int i = 0; i < g_dia.en; i++) DiaEdge(cr, &g_dia.ed[i]);
    for (int i = 0; i < g_dia.n; i++)
    {
        QdNode *n = &g_dia.nd[i];
        double fr, fg, fb, lr, lg, lb;
        if (n->fill) DiaRef(n->fill, &fr, &fg, &fb); else { fr = 1; fg = 1; fb = 1; }
        if (n->ln) DiaRef(n->ln, &lr, &lg, &lb); else DiaCol(n->col, &lr, &lg, &lb);
        DiaShape(cr, n->x, n->y, n->w, n->h, n->shape, fr, fg, fb, lr, lg, lb);
        DiaNodeText(cr, n);
    }
    g_diaS = ks; g_diaOx = kx; g_diaOy = ky;
    if (g_uiLay) { g_object_unref(g_uiLay); g_uiLay = NULL; }
    g_uiLay = saveLay;
    cairo_destroy(cr);

    DiaPngBuf b = { NULL, 0, 0 };
    cairo_surface_write_to_png_stream(s, DiaPngChunk, &b);
    cairo_surface_destroy(s);
    if (!b.n) { free(b.p); return NULL; }
    *outN = b.n;
    return b.p;
}

/* 把临时大纲里的页追加到当前幻灯片末尾；页里只有标题框与正文框 */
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
    if (np <= 0) { Say("流程图还不能转大纲，先点「思维导图」再转"); return; }
    if (!g_deckInit) { QSlInit(&g_deck); g_deckInit = 1; }
    /* 幻灯片还是初始那一页（标题框写着「幻灯片标题」）就先当空白处理，转完顶掉 */
    int fresh = (g_deck.np == 1 && wcscmp(QSlBoxText(&g_deck, 0, 0), L"幻灯片标题") == 0);
    int base = g_deck.np;
    int ok = 0;
    for (int p = 0; p < tmp.np; p++)
    {
        int into = DiaDeckAppend(&tmp, p);
        if (into < 0) break;
        ok++;
    }
    QSlFree(&tmp);
    if (!ok) { Say("这一页加不下了，先删几页再转"); return; }
    if (fresh && g_deck.np > ok) QSlDelPage(&g_deck, 0);   /* 空白的初始页不要 */
    base = fresh ? 0 : base;
    g_deck.cur = base;
    g_deck.dirty = 1;
    SlEnsure();
    SlideMode(1);
    char msg[200];
    snprintf(msg, sizeof(msg), "已转成 %d 页大纲，追加到幻灯片末尾", ok);
    Say(msg);
}

/* 按版心自适应：宽度铺满版心，高度按画布比例，超出就反过来按高度缩 */
static void DiaCanvasToDocSize(int *ow, int *oh)
{
    int cw = QDocCW(&g_doc), ch = QDocCH(&g_doc);
    if (cw < 200) cw = CONTENT_W;
    if (ch < 200) ch = CONTENT_H;
    int w = cw - 12, h = (int)((double)w * DCAN_H / DCAN_W);
    int maxh = ch - 12;
    if (h > maxh) { h = maxh; w = (int)((double)h * DCAN_W / DCAN_H); }
    if (w < 120) w = 120;
    if (h < 90) h = 90;
    *ow = w;
    *oh = h;
}

/* Ctrl 是否按着（用于「插幻灯」的铺满画布档） */
static int DiaCtrlDown(void)
{
    char keys[32];
    if (!g_dpy) return 0;
    XQueryKeymap(g_dpy, keys);
    KeyCode kc = XKeysymToKeycode(g_dpy, XK_Control_L);
    if (!kc) return 0;
    return (keys[kc / 8] & (1 << (kc % 8))) ? 1 : 0;
}

static void DiaInsertDoc(void)
{
    int pn = 0;
    unsigned char *png = DiaRenderPng(&pn);
    if (!png) { Say("渲不出这张图"); return; }
    int nw = 0, nh = 0;
    DiaCanvasToDocSize(&nw, &nh);       /* 2.7：按版心自适应 */
    UndoPush();
    int ok = QDocInsertImageBytes(&g_doc, png, pn, nw, nh);
    free(png);
    if (!ok) { Say("这张图插不进文档"); return; }
    if (g_pageTab != 0) SlideMode(0);
    Relayout();
    char m2[200];
    snprintf(m2, sizeof(m2), "图已经插到文档里（光标处，%d×%d 按版心自适应）", nw, nh);
    Say(m2);
}

static void DiaInsertSlide(void)
{
    int pn = 0;
    unsigned char *png = DiaRenderPng(&pn);
    if (!png) { Say("渲不出这张图"); return; }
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
    if (g_deck.np == 1 && wcscmp(QSlBoxText(&g_deck, 0, 0), L"幻灯片标题") == 0)
    {
        QSlSetText(&g_deck, 0, 0, L"");
        if (g_deck.p[0].nb > 1) QSlSetText(&g_deck, 0, 1, L"");
    }
    int bw = 0, bh = 0;
    int fill = DiaCtrlDown();       /* 2.7：按住 Ctrl 点「插幻灯」= 铺满画布 */
    if (fill)
    {
        bw = g_deck.w;
        bh = (int)((double)bw * DCAN_H / DCAN_W);
        if (bh > g_deck.h) { bh = g_deck.h; bw = (int)((double)bh * DCAN_W / DCAN_H); }
    }
    else SlFitSize(DCAN_W, DCAN_H, &bw, &bh);
    int bx = (g_deck.w - bw) / 2, by = (g_deck.h - bh) / 2;
    int k = QSlAddImageBox(&g_deck, g_deck.cur, png, pn, bx, by, bw, bh);
    free(png);
    if (k < 0) { Say("这一页放不下更多框了"); return; }
    g_deck.cb = k;
    g_deck.dirty = 1;
    SlEnsure();
    SlideMode(1);
    Say(fill ? "图已经铺满当前幻灯片（铺满画布档）" : "图已经放进当前幻灯片（按住 Ctrl 点这个键可铺满画布）");
}

static void DiaExportPng(void)
{
    if (!g_diaSurf) return;
    char p[1024];
    const char *h = getenv("HOME");
    if (!h) h = ".";
    snprintf(p, sizeof(p), "%s/文档/图表.png", h);
    cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, DCAN_W, DCAN_H);
    cairo_t *cr = cairo_create(s);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_rectangle(cr, 0, 0, DCAN_W, DCAN_H);
    cairo_fill(cr);
    /* 导出按 1:1、原点归零画，避免把当前缩放带进图片；
       pango 的 layout 是绑在屏幕 surface 上的，换 surface 前先摘开，免得字体缓存串味 */
    PangoLayout *saveLay = g_uiLay;
    g_uiLay = NULL;
    double ks = g_diaS, kx = g_diaOx, ky = g_diaOy;
    g_diaS = 1.0; g_diaOx = 0; g_diaOy = 0;
    for (int i = 0; i < g_dia.en; i++) DiaEdge(cr, &g_dia.ed[i]);
    for (int i = 0; i < g_dia.n; i++)
    {
        QdNode *n = &g_dia.nd[i];
        double fr, fg, fb, lr, lg, lb;
        if (n->fill) DiaRef(n->fill, &fr, &fg, &fb); else { fr = 1; fg = 1; fb = 1; }
        if (n->ln) DiaRef(n->ln, &lr, &lg, &lb); else DiaCol(n->col, &lr, &lg, &lb);
        DiaShape(cr, n->x, n->y, n->w, n->h, n->shape, fr, fg, fb, lr, lg, lb);
        DiaNodeText(cr, n);
    }
    g_diaS = ks; g_diaOx = kx; g_diaOy = ky;
    if (g_uiLay) { g_object_unref(g_uiLay); g_uiLay = NULL; }
    g_uiLay = saveLay;
    cairo_destroy(cr);
    cairo_surface_write_to_png(s, p);
    cairo_surface_destroy(s);
    char msg[1200];
    snprintf(msg, sizeof(msg), "已导出 %s", p);
    Say(msg);
}

/* 2.5：导出 .mm / Markdown / PDF —— 都落到 ~/文档 下 */
static void DiaOutPath(char *out, int cap, const char *name)
{
    const char *h = getenv("HOME");
    if (!h) h = ".";
    snprintf(out, cap, "%s/文档/%s", h, name);
}

static void DiaExportMmFile(void)
{
    char p[1024];
    DiaOutPath(p, sizeof(p), "图表.mm");
    wchar_t wp[1024];
    U2W(p, wp, 1024);
    char msg[1200];
    if (QdExportMm(&g_dia, wp)) snprintf(msg, sizeof(msg), "已导出 %s（FreeMind 直接能开）", p);
    else snprintf(msg, sizeof(msg), "导出 .mm 失败，看看 ~/文档 在不在");
    Say(msg);
}

static void DiaExportMdFile(void)
{
    char p[1024];
    DiaOutPath(p, sizeof(p), "图表.md");
    wchar_t wp[1024];
    U2W(p, wp, 1024);
    char msg[1200];
    if (QdExportMd(&g_dia, wp)) snprintf(msg, sizeof(msg), "已导出 %s", p);
    else snprintf(msg, sizeof(msg), "导出 Markdown 失败，看看 ~/文档 在不在");
    Say(msg);
}

static void DiaExportPdf(void)
{
    char p[1024];
    DiaOutPath(p, sizeof(p), "图表.pdf");
    wchar_t wp[1024];
    U2W(p, wp, 1024);

    /* 先按 1:1 画成位图，再包成一页 PDF——跟 PNG 导出同一套画法，字形也稳 */
    cairo_surface_t *simg = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, DCAN_W, DCAN_H);
    if (cairo_surface_status(simg) != CAIRO_STATUS_SUCCESS)
    {
        cairo_surface_destroy(simg);
        Say("导出 PDF 失败：建不了位图");
        return;
    }
    cairo_t *cr = cairo_create(simg);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_rectangle(cr, 0, 0, DCAN_W, DCAN_H);
    cairo_fill(cr);

    PangoLayout *saveLay = g_uiLay;
    g_uiLay = NULL;
    double ks = g_diaS, kx = g_diaOx, ky = g_diaOy;
    g_diaS = 1.0; g_diaOx = 0; g_diaOy = 0;

    for (int i = 0; i < g_dia.en; i++) DiaEdge(cr, &g_dia.ed[i]);
    for (int i = 0; i < g_dia.n; i++)
    {
        QdNode *n = &g_dia.nd[i];
        double fr, fg, fb, lr, lg, lb;
        if (n->fill) DiaRef(n->fill, &fr, &fg, &fb); else { fr = 1; fg = 1; fb = 1; }
        if (n->ln) DiaRef(n->ln, &lr, &lg, &lb); else DiaCol(n->col, &lr, &lg, &lb);
        DiaShape(cr, n->x, n->y, n->w, n->h, n->shape, fr, fg, fb, lr, lg, lb);
        DiaNodeText(cr, n);
    }

    g_diaS = ks; g_diaOx = kx; g_diaOy = ky;
    if (g_uiLay) { g_object_unref(g_uiLay); g_uiLay = NULL; }
    g_uiLay = saveLay;
    cairo_destroy(cr);

    unsigned char *rgb = (unsigned char *)malloc((size_t)DCAN_W * DCAN_H * 3);
    int ok = 0;
    if (rgb)
    {
        const unsigned char *src = cairo_image_surface_get_data(simg);
        int stride = cairo_image_surface_get_stride(simg);
        for (int y = 0; y < DCAN_H; y++)
            for (int x = 0; x < DCAN_W; x++)
            {
                const unsigned char *px = src + y * stride + x * 4;
                unsigned char *o = rgb + ((size_t)y * DCAN_W + x) * 3;
                o[0] = (unsigned char)px[2];
                o[1] = (unsigned char)px[1];
                o[2] = (unsigned char)px[0];
            }
        ok = QdWritePdfImage(rgb, DCAN_W, DCAN_H, wp);
        free(rgb);
    }
    cairo_surface_destroy(simg);

    char msg[1200];
    if (ok) snprintf(msg, sizeof(msg), "已导出 %s", p);
    else snprintf(msg, sizeof(msg), "PDF 写盘失败：%s", p);
    Say(msg);
}


static void DiaAct(int id)
{
    if (!g_diaInit) { QdInit(&g_dia, 1); g_diaInit = 1; }
    switch (id)
    {
    case 1:
        QdFree(&g_dia);
        QdInit(&g_dia, g_dia.kind ? 1 : 0);
        g_diaInit = 1;
        g_diaPath[0] = 0;
        g_diaSel = -1; g_diaDirty = 0;
        DiaAddChild();
        break;
    case 2: Say("双击 .qrdm 文件即可打开；也可以用窗口里的「打开」按钮"); break;
    case 3: DiaSave(); break;
    case 4:   /* 思维导图：换模式就把坐标清零重排，免得看着还像上一个模式 */
        g_dia.kind = 1;
        if (g_dia.n == 0) DiaAddChild();
        for (int i = 0; i < g_dia.n; i++) { g_dia.nd[i].x = 0; g_dia.nd[i].y = 0; }
        QdLayoutMind(&g_dia); DiaFit(); g_diaDirty = 1; break;
    case 5:
        g_dia.kind = 0;
        for (int i = 0; i < g_dia.n; i++) { g_dia.nd[i].x = 0; g_dia.nd[i].y = 0; }
        QdLayoutFlow(&g_dia); DiaFit(); g_diaDirty = 1; break;
    case 6: DiaAddChild(); break;
    case 7: DiaAddSibling(); break;
    case 8:
        if (g_diaSel >= 0 && g_diaSel < g_dia.n)
        {
            wcscpy(g_diaAskBuf, g_dia.nd[g_diaSel].text);
            g_diaAskLen = (int)wcslen(g_diaAskBuf);
            g_diaAsk = 1;
        }
        break;
    case 9: DiaDelNode(); break;
    case 10: DiaExportPng(); break;
    case 11: DiaExportMmFile(); break;
    case 12: DiaExportMdFile(); break;
    case 13: DiaExportPdf(); break;
    case 14: Say("把 .mm / .opml / .drawio 双击打开就会导进这里（只读导入，改完另存 .qrdm）"); break;
    case 15: DiaToSlides(); break;
    case 16: DiaInsertDoc(); break;
    case 17: DiaInsertSlide(); break;
    }
    if (g_diaWin) DiaPaint();
}

/* ---------------- 窗口 ---------------- */

static int DiaIsPath(const char *path)
{
    int L = (int)strlen(path);
    if (L > 5 && strcmp(path + L - 5, ".qrdm") == 0) return 1;
    /* 2.5：导入格式也归图表窗口 */
    if (L > 3 && strcmp(path + L - 3, ".mm") == 0) return 1;
    if (L > 5 && strcmp(path + L - 5, ".opml") == 0) return 1;
    if (L > 7 && strcmp(path + L - 7, ".drawio") == 0) return 1;
    return 0;
}

static void DiaEnsureWin(void)
{
    if (g_diaWin) return;
    int scr = DefaultScreen(g_dpy);
    g_diaWin = XCreateSimpleWindow(g_dpy, RootWindow(g_dpy, scr), 40, 60, g_diaW, g_diaH,
                                   1, BlackPixel(g_dpy, scr), WhitePixel(g_dpy, scr));
    XSelectInput(g_dpy, g_diaWin,
                 ExposureMask | KeyPressMask | ButtonPressMask | ButtonReleaseMask |
                 PointerMotionMask | StructureNotifyMask);
    XStoreName(g_dpy, g_diaWin, APP_NAME " 图表");
    g_diaDelAtom = XInternAtom(g_dpy, "WM_DELETE_WINDOW", False);
    XSetWMProtocols(g_dpy, g_diaWin, &g_diaDelAtom, 1);
    XMapWindow(g_dpy, g_diaWin);
    if (g_im)
        g_diaIc = XCreateIC(g_im, XNInputStyle, XIMPreeditNothing | XIMStatusNothing,
                            XNClientWindow, g_diaWin, XNFocusWindow, g_diaWin, NULL);
    XFlush(g_dpy);
}

static void DiaOpenPath(const char *path)
{
    if (!g_diaInit) { QdInit(&g_dia, 1); g_diaInit = 1; }
    DiaEnsureWin();

    Qd tmp;
    int L = path ? (int)strlen(path) : 0;
    int isDrawio = (L > 7 && strcmp(path + L - 7, ".drawio") == 0);
    /* 先按目标类型初始化：导入函数按 kind 决定重排方式（0=流程图，1=思维导图） */
    QdInit(&tmp, isDrawio ? 0 : 1);
    wchar_t wp[1024];
    U2W(path, wp, 1024);

    /* 2.5：.mm / .opml / .drawio 只读导进模型，不绑原路径，改完另存 .qrdm */
    int imp = 0;
    if (L > 3 && strcmp(path + L - 3, ".mm") == 0)
        imp = QdImportMm(&tmp, wp) ? 1 : -1;
    else if (L > 5 && strcmp(path + L - 5, ".opml") == 0)
        imp = QdImportOpml(&tmp, wp) ? 1 : -1;
    else if (isDrawio)
        imp = QdImportDrawio(&tmp, wp) ? 1 : -1;

    if (imp > 0)
    {
        QdFree(&g_dia);
        g_dia = tmp;
        g_diaInit = 1;
        g_diaPath[0] = 0;
        g_diaDirty = 1;
        g_diaSel = -1;
        if (g_dia.kind)   /* 导图的父子线要靠连线画出来，补一遍 */
            for (int q = 0; q < g_dia.n; q++)
                if (g_dia.nd[q].parent) DiaEnsureEdge(g_dia.nd[q].parent, g_dia.nd[q].id);
        if (g_dia.n == 0) DiaAddChild();
        else DiaFit();
        char imsg[1200];
        snprintf(imsg, sizeof(imsg), "已导入 %s（只读导进，改完请另存 .qrdm）", path);
        Say(imsg);
        DiaPaint();
        return;
    }
    if (imp < 0)
    {
        QdFree(&tmp);
        Say("这个文件读不出来：只认 FreeMind .mm、OPML、draw.io .drawio");
        return;
    }

    if (path && path[0] && QdLoad(&tmp, wp))
    {
        QdFree(&g_dia);
        g_dia = tmp;
        g_diaInit = 1;
        snprintf(g_diaPath, sizeof(g_diaPath), "%s", path);
        g_diaDirty = 0;
        g_diaSel = -1;
        if (g_dia.n == 0) DiaAddChild();
        else if (g_dia.kind == 1) QdLayoutMind(&g_dia);
    }
    else
    {
        QdFree(&tmp);
        if (path && path[0]) { Say("这个 .qrdm 读不出来（不是 QRDM 1）"); return; }
        QdFree(&g_dia);
        QdInit(&g_dia, 1);
        g_diaInit = 1;
        g_diaPath[0] = 0;
        DiaAddChild();
    }

    char msg[1200];
    snprintf(msg, sizeof(msg), "已打开图表 %s（Ctrl+S 存回 .qrdm）", path && path[0] ? path : "新图");
    Say(msg);
    DiaPaint();
}

static int DiaWinEvent(XEvent *ev)
{
    if (!g_diaWin || ev->xany.window != g_diaWin) return 0;

    switch (ev->type)
    {
    case Expose:
        if (ev->xexpose.count == 0) DiaPaint();
        return 1;

    case ConfigureNotify:
        if (ev->xconfigure.width > 100 && ev->xconfigure.height > 100)
        {
            g_diaW = ev->xconfigure.width;
            g_diaH = ev->xconfigure.height;
            if (g_diaSurf) { cairo_surface_destroy(g_diaSurf); g_diaSurf = NULL; }
            if (g_diaCr) { cairo_destroy(g_diaCr); g_diaCr = NULL; }
            DiaPaint();
        }
        return 1;

    case ButtonPress:
        XSetInputFocus(g_dpy, g_diaWin, RevertToParent, CurrentTime);
        if (g_diaAsk)
        {
            int w = 520, h = 150, x = (g_diaW - w) / 2, y = (g_diaH - h) / 2;
            int mx = ev->xbutton.x, my = ev->xbutton.y;
            if (mx >= x + w - 94 && mx <= x + w - 20 && my >= y + 106 && my <= y + 132)
            {
                if (g_diaSel >= 0 && g_diaSel < g_dia.n)
                {
                    wcscpy(g_dia.nd[g_diaSel].text, g_diaAskBuf);
                    g_diaDirty = 1;
                }
                g_diaAsk = 0;
            }
            else if (mx < x || mx > x + w || my < y || my > y + h)
                g_diaAsk = 0;
            DiaPaint();
            return 1;
        }
        if (ev->xbutton.y < DBAR)
        {
            for (int i = 0; i < g_diaBtnN; i++)
                if (ev->xbutton.x >= g_diaBtn[i].x &&
                    ev->xbutton.x < g_diaBtn[i].x + g_diaBtn[i].w &&
                    ev->xbutton.y >= g_diaBtn[i].y &&
                    ev->xbutton.y < g_diaBtn[i].y + 32)
                { DiaAct(g_diaBtn[i].id); return 1; }
            return 1;
        }
        {
            int mx = ev->xbutton.x, my = ev->xbutton.y;
            int hit = DiaHit(mx, my);
            int dbl = (ev->xbutton.time - g_diaLastClickT < 400) && hit == g_diaSel && hit >= 0;
            g_diaLastClickT = ev->xbutton.time;
            g_diaSel = hit;
            if (hit < 0)
            {
                g_diaDrag = 0;
                DiaPaint();
                return 1;
            }
            if (dbl) { DiaAct(8); return 1; }
            g_diaDrag = 1;
            g_diaGX = DiaUX(mx) - g_dia.nd[hit].x;
            g_diaGY = DiaUY(my) - g_dia.nd[hit].y;
        }
        DiaPaint();
        return 1;

    case MotionNotify:
        if (g_diaDrag && g_diaSel >= 0)
        {
            g_dia.nd[g_diaSel].x = (int)DiaUX(ev->xmotion.x) - g_diaGX;
            g_dia.nd[g_diaSel].y = (int)DiaUY(ev->xmotion.y) - g_diaGY;
            {   /* 2.5：落点吸附——4 px 网格 + 跟别的节点左中右/上中下对齐 */
                QdNode *sn = &g_dia.nd[g_diaSel];
                int nx = sn->x, ny = sn->y;
                QdSnap(&g_dia, g_diaSel, &nx, &ny, sn->w, sn->h);
                sn->x = nx; sn->y = ny;
            }
            g_diaDirty = 1;
            DiaPaint();
        }
        return 1;

    case ButtonRelease:
        g_diaDrag = 0;
        return 1;

    case KeyPress:
    {
        char buf[64] = "";
        int n = 0;
        KeySym ks = XLookupKeysym(&ev->xkey, 0);
        if (g_diaIc)
            n = (int)Xutf8LookupString(g_diaIc, &ev->xkey, buf, sizeof(buf) - 1, NULL, NULL);
        else
            n = (int)XLookupString(&ev->xkey, buf, sizeof(buf) - 1, NULL, NULL);
        buf[n > 0 ? n : 0] = 0;

        if (g_diaAsk)
        {
            /* 输入框里：Backspace / 回车 / Esc 单独处理，其余按 UTF-8 追加 */
            if (ks == XK_BackSpace)
            {
                if (g_diaAskLen > 0) g_diaAskBuf[--g_diaAskLen] = 0;
            }
            else if (ks == XK_Return || ks == XK_KP_Enter)
            {
                /* \n 两个字符转成换行 */
                int k = 0;
                for (int i = 0; i < g_diaAskLen; i++)
                {
                    if (g_diaAskBuf[i] == L'\\' && g_diaAskBuf[i + 1] == L'n')
                    { g_diaAskBuf[k++] = L'\n'; i++; }
                    else g_diaAskBuf[k++] = g_diaAskBuf[i];
                }
                g_diaAskBuf[k] = 0;
                if (g_diaSel >= 0 && g_diaSel < g_dia.n)
                {
                    wcscpy(g_dia.nd[g_diaSel].text, g_diaAskBuf);
                    g_diaDirty = 1;
                }
                g_diaAsk = 0;
            }
            else if (ks == XK_Escape)
                g_diaAsk = 0;
            else if (n > 0 && buf[0] >= 32)
            {
                wchar_t wbuf[64];
                int wn = U2W(buf, wbuf, 63);
                for (int i = 0; i < wn && g_diaAskLen < QD_MAXTEXT - 2; i++)
                    g_diaAskBuf[g_diaAskLen++] = wbuf[i];
                g_diaAskBuf[g_diaAskLen] = 0;
            }
            DiaPaint();
            return 1;
        }

        if ((ev->xkey.state & ControlMask) && (ks == XK_s || ks == XK_S))
        { DiaSave(); DiaPaint(); return 1; }

        switch (ks)
        {
        case XK_Tab:    /* 2.5：Tab 在节点间走，Shift+Tab 往回 */
            if (g_dia.n > 0)
            {
                int sh = (ev->xkey.state & ShiftMask) ? 1 : 0;
                if (g_diaSel < 0) g_diaSel = 0;
                else if (sh) g_diaSel = (g_diaSel <= 0) ? g_dia.n - 1 : g_diaSel - 1;
                else g_diaSel = (g_diaSel + 1 >= g_dia.n) ? 0 : g_diaSel + 1;
            }
            DiaPaint();
            break;
        case XK_Return:
        case XK_KP_Enter:
            if (ev->xkey.state & ControlMask) DiaAct(6);   /* Ctrl+回车 快速加子节点 */
            else if (g_diaSel >= 0) DiaAct(8);             /* 回车 改这个节点的字 */
            else DiaAct(6);
            break;
        case XK_Delete:
        case XK_BackSpace: DiaAct(9); break;
        case XK_F2:     DiaAct(8); break;
        case XK_F5:     DiaFit(); DiaPaint(); break;
        case XK_Left:   if (g_diaSel > 0) g_diaSel--; DiaPaint(); break;
        case XK_Right:  if (g_diaSel + 1 < g_dia.n) g_diaSel++; DiaPaint(); break;
        }
        return 1;
    }

    case ClientMessage:
        if ((Atom)ev->xclient.data.l[0] == g_diaDelAtom)
        {
            XUnmapWindow(g_dpy, g_diaWin);
            return 1;
        }
        return 1;
    }
    return 1;
}

#endif /* DIA_LINUX_H */
