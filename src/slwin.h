/*
 * slwin.h - Quiddre Officer Windows 端幻灯片视图（QRSL）
 *
 * 由 main.c 包含，直接用主程序里的字体、配色与绘图小工具。
 * 画布是 960×540 的 QRSL 坐标，按窗口大小等比缩放到中间那块。
 */
#ifndef SLWIN_H
#define SLWIN_H

#define SL_LEFT  150
#define SL_RIGHT 200

static double g_slScale = 1.0;
static int    g_slOx = 0, g_slOy = 0;
static RECT   g_slRbR[8];
static int    g_slRbId[8];
static int    g_nslRb = 0;
static RECT   g_slThR[QSL_MAXPAGE];
static int    g_nslTh = 0;
static HFONT  g_slFont = NULL;
static int    g_slFontPt = -1, g_slFontBold = -1;

static void SlEnsure(void);

static HFONT SlFont(int pt, int bold)
{
    if (pt < 6) pt = 6;
    if (pt > 200) pt = 200;
    if (g_slFont && pt == g_slFontPt && bold == g_slFontBold) return g_slFont;
    if (g_slFont) DeleteObject(g_slFont);
    g_slFont = CreateFontW(-MulDiv(pt, 96, 72), 0, 0, 0,
                           bold ? FW_BOLD : FW_NORMAL, 0, 0, 0,
                           DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                           CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
                           L"Microsoft YaHei");
    g_slFontPt = pt;
    g_slFontBold = bold;
    return g_slFont;
}

static int SlTextW(HDC dc, HFONT hf, const wchar_t *t, int n)
{
    SIZE sz;
    if (n <= 0) return 0;
    HGDIOBJ o = SelectObject(dc, hf);
    SetBkMode(dc, TRANSPARENT);
    GetTextExtentPoint32W(dc, t, n, &sz);
    SelectObject(dc, o);
    return sz.cx;
}

static double SlFpx(int pt) { return pt * (96.0 / 72.0) * g_slScale; }

/* ---------- 图片框：解码缓存 ---------- */

typedef struct {
    const QSlBox *b;
    const unsigned char *p;
    int n;
    IWICBitmapSource *src;
    int w, h;
} SlImgSlot;

static SlImgSlot g_slImg[12];
static int       g_slImgn = 0;

static void SlImgClear(void)
{
    for (int i = 0; i < g_slImgn; i++)
        if (g_slImg[i].src) g_slImg[i].src->lpVtbl->Release(g_slImg[i].src);
    g_slImgn = 0;
}

static IWICBitmapSource *SlImgGet(const QSlBox *b, int *w, int *h)
{
    if (!b || b->kind != 1 || !b->img || b->imgLen <= 0) return NULL;
    for (int i = 0; i < g_slImgn; i++)
        if (g_slImg[i].b == b && g_slImg[i].p == b->img && g_slImg[i].n == b->imgLen)
        {
            if (w) *w = g_slImg[i].w;
            if (h) *h = g_slImg[i].h;
            return g_slImg[i].src;
        }
    if (g_slImgn == (int)(sizeof(g_slImg) / sizeof(g_slImg[0]))) SlImgClear();
    int iw = 0, ih = 0;
    IWICBitmapSource *src = ImgDecode(b->img, b->imgLen, &iw, &ih);
    if (!src) return NULL;
    g_slImg[g_slImgn].b = b;
    g_slImg[g_slImgn].p = b->img;
    g_slImg[g_slImgn].n = b->imgLen;
    g_slImg[g_slImgn].src = src;
    g_slImg[g_slImgn].w = iw;
    g_slImg[g_slImgn].h = ih;
    g_slImgn++;
    if (w) *w = iw;
    if (h) *h = ih;
    return src;
}

/* 把图片等比塞进给定的屏幕矩形，居中画 */
/* 形状：矩形 / 圆角矩形 / 椭圆 / 右箭头 / 直线 */
static void SlDrawShapeW(HDC dc, int x, int y, int w, int h, int kind, unsigned int fill, unsigned int lns)
{
    unsigned int fv = fill ? (fill & 0xFFFFFF) : 0x4A90D9;
    unsigned int lv = lns ? (lns & 0xFFFFFF) : 0x1F5C99;
    COLORREF fl = RGB((int)((fv >> 16) & 255), (int)((fv >> 8) & 255), (int)(fv & 255));
    COLORREF ln = RGB((int)((lv >> 16) & 255), (int)((lv >> 8) & 255), (int)(lv & 255));
    if (w < 2) w = 2;
    if (h < 2) h = 2;
    if (kind == 6)
    {
        HPEN p6 = CreatePen(PS_SOLID, 2, ln);
        HGDIOBJ o6 = SelectObject(dc, p6);
        MoveToEx(dc, x, y + h, NULL);
        LineTo(dc, x + w, y);
        SelectObject(dc, o6);
        DeleteObject(p6);
        return;
    }
    HBRUSH br = CreateSolidBrush(fl);
    HPEN pn = CreatePen(PS_SOLID, 2, ln);
    HGDIOBJ ob = SelectObject(dc, br);
    HGDIOBJ op = SelectObject(dc, pn);
    if (kind == 2) Rectangle(dc, x, y, x + w, y + h);
    else if (kind == 3)
    {
        int r = (w < h ? w : h) / 7;
        if (r > 18) r = 18;
        if (r < 3) r = 3;
        RoundRect(dc, x, y, x + w, y + h, r * 2, r * 2);
    }
    else if (kind == 4) Ellipse(dc, x, y, x + w, y + h);
    else if (kind == 5)
    {
        int sh = (int)(h * 0.30), tw = (int)(w * 0.32);
        int y0 = y + (h - sh) / 2;
        POINT pt[7];
        pt[0].x = x; pt[0].y = y0;
        pt[1].x = x + w - tw; pt[1].y = y0;
        pt[2].x = x + w - tw; pt[2].y = y;
        pt[3].x = x + w; pt[3].y = y + h / 2;
        pt[4].x = x + w - tw; pt[4].y = y + h;
        pt[5].x = x + w - tw; pt[5].y = y0 + sh;
        pt[6].x = x; pt[6].y = y0 + sh;
        Polygon(dc, pt, 7);
    }
    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(br);
    DeleteObject(pn);
}
static void SlDrawPic(HDC dc, const QSlBox *b, int x, int y, int w, int h)
{
    int iw = 0, ih = 0;
    IWICBitmapSource *src = SlImgGet(b, &iw, &ih);
    if (!src || iw <= 0 || ih <= 0)
    {
        FillBox(dc, x + 1, y + 1, w - 2, h - 2, RGB(243, 241, 235));
        DrawLabel(dc, g_fontTiny, C_INK3, L"[图片]", x, y, w, h,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        return;
    }
    double s = (double)w / iw;
    double sy = (double)h / ih;
    if (sy < s) s = sy;
    int dw = (int)(iw * s), dh = (int)(ih * s);
    if (dw < 1) dw = 1;
    if (dh < 1) dh = 1;
    ImgBlit(dc, x + (w - dw) / 2, y + (h - dh) / 2, dw, dh, src, iw, ih);
}

static void SlLayout(int width, int bottom)
{
    int aw = width - SL_LEFT - SL_RIGHT - 24;
    int ah = bottom - STATUS_H - TOP_H - 24;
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

static int SlLineWidth(HDC dc, HFONT hf, const QSlBox *b, int line)
{
    int s, e;
    QSlLineRange(b->t, b->len, line, &s, &e);
    return SlTextW(dc, hf, b->t + s, e - s);
}

static void DrawSlides(HDC dc, int width, int bottom)
{
    SlLayout(width, bottom);
    FillBox(dc, 0, TOP_H, width, bottom - STATUS_H - TOP_H, RGB(240, 237, 229));
    int mid = bottom - STATUS_H;

    if (!g_deckInit) return;

    /* 左：页面列表 */
    FillBox(dc, 0, TOP_H, SL_LEFT, mid - TOP_H, RGB(247, 244, 236));
    FillBox(dc, SL_LEFT - 1, TOP_H, 1, mid - TOP_H, C_LINE);
    DrawLabel(dc, g_fontTiny, C_INK3, L"页面", 14, TOP_H + 10, SL_LEFT - 20, 16,
              DT_LEFT | DT_TOP | DT_SINGLELINE);
    g_nslTh = 0;
    for (int i = 0; i < g_deck.np; i++)
    {
        int x = 14, y = TOP_H + 34 + i * 92, w = 120, h = 68;
        if (y + h + 16 > mid) break;
        g_slThR[g_nslTh].left = x; g_slThR[g_nslTh].top = y;
        g_slThR[g_nslTh].right = x + w; g_slThR[g_nslTh].bottom = y + h;
        g_nslTh++;

        FillBox(dc, x, y, w, h, C_WHITE);
        RECT r = { x, y, x + w, y + h };
        Frame(dc, r, i == g_deck.cur ? C_BLUE : C_LINE);
        if (i == g_deck.cur) Frame(dc, (RECT){ x - 1, y - 1, x + w + 1, y + h + 1 }, C_BLUE);

        /* 缩略：把每个框画成浅块，再压第一行字 */
        const QSlPage *pg = &g_deck.p[i];
        double sc = (double)(w - 12) / g_deck.w;
        for (int k = 0; k < pg->nb; k++)
        {
            const QSlBox *b = &pg->b[k];
            int tx = x + 6 + (int)(b->x * sc), ty = y + 6 + (int)(b->y * sc);
            int tw = (int)(b->w * sc), th = (int)(b->h * sc);
            if (tw < 1) tw = 1;
            if (th < 1) th = 1;
            if (b->kind == 1) SlDrawPic(dc, b, tx, ty, tw, th);
            else FillBox(dc, tx, ty, tw, th, RGB(244, 242, 236));
        }
        wchar_t nm[16];
        wsprintfW(nm, L"%d", i + 1);
        DrawLabel(dc, g_fontTiny, i == g_deck.cur ? C_BLUE : C_INK3, nm,
                  x, y + h + 2, w, 16, DT_CENTER | DT_TOP | DT_SINGLELINE);
    }

    /* 中：画布 */
    int pw = (int)(g_deck.w * g_slScale), ph = (int)(g_deck.h * g_slScale);
    FillBox(dc, g_slOx + 3, g_slOy + 4, pw, ph, RGB(228, 223, 211));
    FillBox(dc, g_slOx, g_slOy, pw, ph, C_WHITE);
    RECT pr = { g_slOx, g_slOy, g_slOx + pw, g_slOy + ph };
    Frame(dc, pr, RGB(199, 197, 191));

    if (g_deck.cur >= g_deck.np) g_deck.cur = g_deck.np - 1;
    const QSlPage *pg = &g_deck.p[g_deck.cur];
    if (g_deck.cb >= pg->nb) g_deck.cb = pg->nb - 1;

    for (int k = 0; k < pg->nb; k++)
    {
        const QSlBox *b = &pg->b[k];
        int bx = g_slOx + (int)(b->x * g_slScale);
        int by = g_slOy + (int)(b->y * g_slScale);
        int bw = (int)(b->w * g_slScale), bh = (int)(b->h * g_slScale);
        if (bw < 1) bw = 1;
        if (bh < 1) bh = 1;

        if (b->kind == 1)
        {
            SlDrawPic(dc, b, bx, by, bw, bh);
            if (k == g_deck.cb)
            {
                HPEN pen = CreatePen(PS_DOT, 1, C_BLUE);
                HGDIOBJ op = SelectObject(dc, pen);
                HGDIOBJ ob = SelectObject(dc, GetStockObject(NULL_BRUSH));
                Rectangle(dc, bx, by, bx + bw, by + bh);
                SelectObject(dc, ob);
                SelectObject(dc, op);
                DeleteObject(pen);
            }
            continue;
        }

        if (b->kind >= 2 && b->kind <= 6)
        {
            SlDrawShapeW(dc, bx, by, bw, bh, b->kind, b->fill, b->ln);
            if (k == g_deck.cb)
            {
                HPEN pen2 = CreatePen(PS_DOT, 1, C_BLUE);
                HGDIOBJ op2 = SelectObject(dc, pen2);
                HGDIOBJ ob2 = SelectObject(dc, GetStockObject(NULL_BRUSH));
                Rectangle(dc, bx, by, bx + bw, by + bh);
                SelectObject(dc, ob2);
                SelectObject(dc, op2);
                DeleteObject(pen2);
            }
            if (b->len < 1) continue;
        }

        int px = (int)SlFpx(b->pt);
        if (px < 6) px = 6;
        int lh = (int)(px * 1.32);
        HFONT hf = SlFont(px, b->bold);
        int nl = QSlLineCount(b->t, b->len);

        int sv = SaveDC(dc);
        IntersectClipRect(dc, bx, by, bx + bw, by + bh);
        for (int ln = 0; ln < nl; ln++)
        {
            int s, e;
            QSlLineRange(b->t, b->len, ln, &s, &e);
            if (e > s)
            {
                wchar_t tmp[1024];
                int m = e - s;
                if (m > 1000) m = 1000;
                memcpy(tmp, b->t + s, (size_t)m * sizeof(wchar_t));
                tmp[m] = 0;
                UINT fl = DT_TOP | DT_SINGLELINE | DT_NOPREFIX;
                fl |= (b->align == 1) ? DT_CENTER : (b->align == 2) ? DT_RIGHT : DT_LEFT;
                /* 行框给足高度，否则 Q 这类带尾巴的字会被切掉一截 */
                int lhDraw = lh + (px * 3) / 5;
                DrawLabel(dc, hf, C_INK, tmp,
                          bx + (int)(10 * g_slScale), by + (int)(8 * g_slScale) + ln * lh,
                          bw - (int)(20 * g_slScale), lhDraw, fl);
            }
        }

        /* 光标 */
        if (k == g_deck.cb && GetFocus() == g_main && g_caretOn)
        {
            int col = 0;
            int line = SlLineOf(b, g_deck.care, &col);
            int s, e;
            QSlLineRange(b->t, b->len, line, &s, &e);
            if (g_deck.care > e) col = e - s;
            int w = SlTextW(dc, hf, b->t + s, col);
            int fw = SlLineWidth(dc, hf, b, line);
            int off = 0;
            if (b->align == 1) off = (bw - 2 * (int)(10 * g_slScale) - fw) / 2;
            else if (b->align == 2) off = bw - 2 * (int)(10 * g_slScale) - fw;
            if (off < 0) off = 0;
            int cx = bx + (int)(10 * g_slScale) + off + w;
            int cy = by + (int)(8 * g_slScale) + line * lh;
            FillBox(dc, cx, cy + 1, 1, lh - 2, C_BLUE);
        }
        RestoreDC(dc, sv);

        if (k == g_deck.cb)
        {
            HPEN pen = CreatePen(PS_DOT, 1, C_BLUE);
            HGDIOBJ op = SelectObject(dc, pen);
            HGDIOBJ ob = SelectObject(dc, GetStockObject(NULL_BRUSH));
            Rectangle(dc, bx, by, bx + bw, by + bh);
            SelectObject(dc, ob);
            SelectObject(dc, op);
            DeleteObject(pen);
        }
    }

    /* 右：属性 */
    int rx = width - SL_RIGHT;
    FillBox(dc, rx, TOP_H, SL_RIGHT, mid - TOP_H, RGB(252, 250, 245));
    FillBox(dc, rx, TOP_H, 1, mid - TOP_H, C_LINE);

    const QSlBox *cb = &pg->b[g_deck.cb];
    int isPic = (cb->kind == 1);
    DrawLabel(dc, g_fontUI, C_INK, isPic ? L"图片" : L"文本框",
              rx + 16, TOP_H + 12, SL_RIGHT - 32, 22,
              DT_LEFT | DT_TOP | DT_SINGLELINE);
    wchar_t info[96];
    wsprintfW(info, L"第 %d 页 / 共 %d 页 · 第 %d 个框", g_deck.cur + 1, g_deck.np, g_deck.cb + 1);
    DrawLabel(dc, g_fontTiny, C_INK3, info, rx + 16, TOP_H + 34, SL_RIGHT - 32, 16,
              DT_LEFT | DT_TOP | DT_SINGLELINE);
    g_nslRb = 0;

    if (isPic)
    {
        int iw = 0, ih = 0;
        SlImgGet(cb, &iw, &ih);
        wchar_t sz[64];
        wsprintfW(sz, L"%d × %d px", iw, ih);
        DrawLabel(dc, g_fontTiny, C_INK3, sz, rx + 16, TOP_H + 60, SL_RIGHT - 32, 16,
                  DT_LEFT | DT_TOP | DT_SINGLELINE);
        wsprintfW(sz, L"框大小 %d × %d", cb->w, cb->h);
        DrawLabel(dc, g_fontTiny, C_INK3, sz, rx + 16, TOP_H + 78, SL_RIGHT - 32, 16,
                  DT_LEFT | DT_TOP | DT_SINGLELINE);

        g_slRbId[g_nslRb] = ID_SL_FIT;
        g_slRbR[g_nslRb] = (RECT){ rx + 16, TOP_H + 104, rx + 186, TOP_H + 130 };
        g_nslRb++;
        RoundFill(dc, rx + 16, TOP_H + 104, 170, 26, 5, RGB(237, 232, 220), RGB(237, 232, 220));
        DrawLabel(dc, g_fontSmall, C_INK2, L"铺满画布",
                  rx + 16, TOP_H + 104, 170, 26, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

        g_slRbId[g_nslRb] = ID_SL_IMGBIG;
        g_slRbR[g_nslRb] = (RECT){ rx + 16, TOP_H + 140, rx + 98, TOP_H + 166 };
        g_nslRb++;
        RoundFill(dc, rx + 16, TOP_H + 140, 82, 26, 5, RGB(237, 232, 220), RGB(237, 232, 220));
        DrawLabel(dc, g_fontSmall, C_INK2, L"放大 10%",
                  rx + 16, TOP_H + 140, 82, 26, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

        g_slRbId[g_nslRb] = ID_SL_IMGSML;
        g_slRbR[g_nslRb] = (RECT){ rx + 104, TOP_H + 140, rx + 186, TOP_H + 166 };
        g_nslRb++;
        RoundFill(dc, rx + 104, TOP_H + 140, 82, 26, 5, RGB(237, 232, 220), RGB(237, 232, 220));
        DrawLabel(dc, g_fontSmall, C_INK2, L"缩小 10%",
                  rx + 104, TOP_H + 140, 82, 26, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

        g_slRbId[g_nslRb] = ID_SL_DELIMG;
        g_slRbR[g_nslRb] = (RECT){ rx + 16, TOP_H + 252, rx + 186, TOP_H + 282 };
        g_nslRb++;
        RoundFill(dc, rx + 16, TOP_H + 252, 170, 30, 5, RGB(237, 232, 220), RGB(237, 232, 220));
        DrawLabel(dc, g_fontSmall, C_INK2, L"删除这张图片",
                  rx + 16, TOP_H + 252, 170, 30, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        return;
    }

    DrawLabel(dc, g_fontTiny, C_INK3, L"字号", rx + 16, TOP_H + 62, 50, 16,
              DT_LEFT | DT_TOP | DT_SINGLELINE);
    RoundFill(dc, rx + 16, TOP_H + 80, 92, 26, 5, RGB(237, 232, 220), RGB(237, 232, 220));
    wchar_t sz[24];
    wsprintfW(sz, L"%d pt", cb->pt);
    DrawLabel(dc, g_fontSmall, C_INK, sz, rx + 16, TOP_H + 80, 92, 26,
              DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    g_slRbId[g_nslRb] = ID_SL_SZDN;
    g_slRbR[g_nslRb] = (RECT){ rx + 114, TOP_H + 80, rx + 144, TOP_H + 106 };
    g_nslRb++;
    RoundFill(dc, rx + 114, TOP_H + 80, 30, 26, 5, RGB(237, 232, 220), RGB(237, 232, 220));
    DrawLabel(dc, g_fontUI, C_INK2, L"-", rx + 114, TOP_H + 80, 30, 26,
              DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    g_slRbId[g_nslRb] = ID_SL_SZUP;
    g_slRbR[g_nslRb] = (RECT){ rx + 150, TOP_H + 80, rx + 180, TOP_H + 106 };
    g_nslRb++;
    RoundFill(dc, rx + 150, TOP_H + 80, 30, 26, 5, RGB(237, 232, 220), RGB(237, 232, 220));
    DrawLabel(dc, g_fontUI, C_INK2, L"+", rx + 150, TOP_H + 80, 30, 26,
              DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    DrawLabel(dc, g_fontTiny, C_INK3, L"字重", rx + 16, TOP_H + 120, 50, 16,
              DT_LEFT | DT_TOP | DT_SINGLELINE);
    g_slRbId[g_nslRb] = ID_SL_BOLD;
    g_slRbR[g_nslRb] = (RECT){ rx + 16, TOP_H + 138, rx + 84, TOP_H + 164 };
    g_nslRb++;
    RoundFill(dc, rx + 16, TOP_H + 138, 68, 26, 5,
              cb->bold ? C_BLUE : RGB(237, 232, 220),
              cb->bold ? C_BLUE : RGB(237, 232, 220));
    DrawLabel(dc, g_fontSmall, cb->bold ? C_WHITE : C_INK2, L"B 加粗",
              rx + 16, TOP_H + 138, 68, 26, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    DrawLabel(dc, g_fontTiny, C_INK3, L"对齐", rx + 16, TOP_H + 178, 50, 16,
              DT_LEFT | DT_TOP | DT_SINGLELINE);
    for (int i = 0; i < 3; i++)
    {
        int bx2 = rx + 16 + i * 56;
        g_slRbId[g_nslRb] = (i == 0) ? ID_SL_AL : (i == 1) ? ID_SL_AC : ID_SL_AR;
        g_slRbR[g_nslRb] = (RECT){ bx2, TOP_H + 196, bx2 + 48, TOP_H + 224 };
        g_nslRb++;
        BOOL on = (cb->align == i);
        RoundFill(dc, bx2, TOP_H + 196, 48, 28, 5,
                  on ? C_BLUE : RGB(237, 232, 220),
                  on ? C_BLUE : RGB(237, 232, 220));
        DrawLabel(dc, g_fontTiny, on ? C_WHITE : C_INK2,
                  i == 0 ? L"左" : i == 1 ? L"中" : L"右",
                  bx2, TOP_H + 196, 48, 28, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }

    g_slRbId[g_nslRb] = ID_SL_DELBOX;
    g_slRbR[g_nslRb] = (RECT){ rx + 16, TOP_H + 252, rx + 186, TOP_H + 282 };
    g_nslRb++;
    RoundFill(dc, rx + 16, TOP_H + 252, 170, 30, 5, RGB(237, 232, 220), RGB(237, 232, 220));
    DrawLabel(dc, g_fontSmall, C_INK2, L"删除这个文本框", rx + 16, TOP_H + 252, 170, 30,
              DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}

/* 点在哪一页缩略图上；返回 -1 = 不在 */
static int SlThumbHit(int mx, int my)
{
    for (int i = 0; i < g_nslTh; i++)
        if (mx >= g_slThR[i].left && mx < g_slThR[i].right &&
            my >= g_slThR[i].top && my < g_slThR[i].bottom)
            return i;
    return -1;
}

/* 点右侧属性按钮；返回命中的 id，0 = 没有 */
static int SlPanelHit(int mx, int my)
{
    for (int i = 0; i < g_nslRb; i++)
        if (mx >= g_slRbR[i].left && mx < g_slRbR[i].right &&
            my >= g_slRbR[i].top && my < g_slRbR[i].bottom)
            return g_slRbId[i];
    return 0;
}

/* 画布坐标 → 点中的框；返回 -1 */
static int SlBoxAt(int mx, int my)
{
    int dx = (int)((mx - g_slOx) / g_slScale);
    int dy = (int)((my - g_slOy) / g_slScale);
    if (mx < g_slOx || my < g_slOy) return -1;
    if (dx < 0 || dy < 0 || dx > g_deck.w || dy > g_deck.h) return -1;
    const QSlPage *pg = &g_deck.p[g_deck.cur];
    for (int k = pg->nb - 1; k >= 0; k--)
    {
        const QSlBox *b = &pg->b[k];
        if (dx >= b->x && dx <= b->x + b->w && dy >= b->y && dy <= b->y + b->h)
        {
            if (b->kind == 1) { g_deck.cb = k; g_deck.care = 0; return k; }
            if (b->kind >= 2 && b->kind <= 6 && b->len < 1) { g_deck.cb = k; g_deck.care = 0; return k; }
            int px = (int)SlFpx(b->pt);
            if (px < 6) px = 6;
            int lh = (int)(px * 1.32);
            int nl = QSlLineCount(b->t, b->len);
            int line = (int)((dy - b->y - 8) / (px * 1.32));
            if (line < 0) line = 0;
            if (line >= nl) line = nl - 1;
            int s, e;
            QSlLineRange(b->t, b->len, line, &s, &e);
            int fw = SlLineWidth(GetDC(g_main), SlFont(px, b->bold), b, line);
            int off = 0;
            if (b->align == 1) off = (b->w - 20 - fw) / 2;
            else if (b->align == 2) off = b->w - 20 - fw;
            if (off < 0) off = 0;
            double rel = dx - b->x - 10 - off;
            int best = 0, bestd = 1 << 30;
            for (int k2 = 0; k2 <= e - s; k2++)
            {
                int w = SlTextW(GetDC(g_main), SlFont(px, b->bold), b->t + s, k2);
                int d = (int)rel - w;
                if (d < 0) d = -d;
                if (d < bestd) { bestd = d; best = k2; }
            }
            g_deck.cb = k;
            g_deck.care = s + best;
            (void)lh;
            return k;
        }
    }
    return -1;
}

/* ---------- 图片框：插入 / 调整 / 删除 ---------- */

static unsigned char *SlReadFileBytes(const wchar_t *path, int *outLen)
{
    *outLen = 0;
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    DWORD sz = GetFileSize(h, NULL);
    if (sz == INVALID_FILE_SIZE || sz == 0 || sz > 40u * 1024 * 1024)
    {
        CloseHandle(h);
        return NULL;
    }
    unsigned char *b = (unsigned char *)malloc(sz);
    if (!b) { CloseHandle(h); return NULL; }
    DWORD got = 0;
    BOOL ok = ReadFile(h, b, sz, &got, NULL);
    CloseHandle(h);
    if (!ok || got != sz) { free(b); return NULL; }
    *outLen = (int)sz;
    return b;
}

/* 按画布大小算一个合适的框：等比、最大 84% 宽 / 78% 高、居中 */
static void SlFitSize(int iw, int ih, int *ow, int *oh)
{
    if (iw <= 0 || ih <= 0) { *ow = 480; *oh = 270; return; }
    double maxw = g_deck.w * 0.84, maxh = g_deck.h * 0.78;
    double s = maxw / iw;
    double sy = maxh / ih;
    if (sy < s) s = sy;
    if (s > 1.0) s = 1.0;              /* 小图不放大，保持清晰 */
    *ow = (int)(iw * s);
    *oh = (int)(ih * s);
    if (*ow < 16) *ow = 16;
    if (*oh < 16) *oh = 16;
}

static void SlInsertImageFile(const wchar_t *path)
{
    int n = 0;
    unsigned char *raw = SlReadFileBytes(path, &n);
    if (!raw)
    {
        MessageBoxW(g_main, L"这张图片读不进来（文件太大或格式不支持）。",
                    L"Quiddre Officer", MB_ICONWARNING);
        return;
    }
    int iw = 0, ih = 0;
    IWICBitmapSource *src = ImgDecode(raw, n, &iw, &ih);
    if (src) src->lpVtbl->Release(src);
    int bw = 0, bh = 0;
    SlFitSize(iw, ih, &bw, &bh);
    int bx = (g_deck.w - bw) / 2, by = (g_deck.h - bh) / 2;
    int k = QSlAddImageBox(&g_deck, g_deck.cur, raw, n, bx, by, bw, bh);
    free(raw);
    if (k < 0)
    {
        MessageBoxW(g_main, L"这一页放不下更多框了。", L"Quiddre Officer", MB_ICONWARNING);
        return;
    }
    g_deck.cb = k;
    g_deck.care = 0;
    g_deck.dirty = 1;
    SlImgClear();
    InvalidateRect(g_main, NULL, FALSE);
}

static void SlInsertImage(void)
{
    wchar_t path[MAX_PATH];
    if (!PickPath(FALSE,
                  L"图片 (*.png;*.jpg;*.jpeg;*.bmp;*.gif)\0*.png;*.jpg;*.jpeg;*.bmp;*.gif\0所有文件\0*.*\0",
                  L"png", path))
        return;
    SlInsertImageFile(path);
}

static void SlDelImage(void)
{
    if (g_deck.cur < 0 || g_deck.cur >= g_deck.np) return;
    QSlPage *pg = &g_deck.p[g_deck.cur];
    if (g_deck.cb < 0 || g_deck.cb >= pg->nb) return;
    if (pg->b[g_deck.cb].kind != 1)
    {
        MessageBoxW(g_main, L"当前选中的是文本框，不是图片。", L"Quiddre Officer",
                    MB_ICONINFORMATION);
        return;
    }
    QSlDelBox(&g_deck, g_deck.cur, g_deck.cb);
    SlImgClear();
    SlEnsure();
    InvalidateRect(g_main, NULL, FALSE);
}

static void SlFitImage(void)
{
    if (g_deck.cur < 0 || g_deck.cur >= g_deck.np) return;
    QSlPage *pg = &g_deck.p[g_deck.cur];
    if (g_deck.cb < 0 || g_deck.cb >= pg->nb) return;
    QSlBox *b = &pg->b[g_deck.cb];
    if (b->kind != 1) return;
    int iw = 0, ih = 0;
    SlImgGet(b, &iw, &ih);
    if (iw <= 0 || ih <= 0) return;
    /* 铺满画布：等比放到画布能放下的最大，居中 */
    double s = (double)g_deck.w / iw;
    double sy = (double)g_deck.h / ih;
    if (sy < s) s = sy;
    b->w = (int)(iw * s);
    b->h = (int)(ih * s);
    if (b->w > g_deck.w) b->w = g_deck.w;
    if (b->h > g_deck.h) b->h = g_deck.h;
    b->x = (g_deck.w - b->w) / 2;
    b->y = (g_deck.h - b->h) / 2;
    g_deck.dirty = 1;
    InvalidateRect(g_main, NULL, FALSE);
}

static void SlScaleImage(int up)
{
    if (g_deck.cur < 0 || g_deck.cur >= g_deck.np) return;
    QSlPage *pg = &g_deck.p[g_deck.cur];
    if (g_deck.cb < 0 || g_deck.cb >= pg->nb) return;
    QSlBox *b = &pg->b[g_deck.cb];
    if (b->kind != 1) return;
    int nw = up ? (int)(b->w * 1.1) : (int)(b->w * 0.9);
    int nh = up ? (int)(b->h * 1.1) : (int)(b->h * 0.9);
    if (nw < 24) nw = 24;
    if (nh < 24) nh = 24;
    if (nw > g_deck.w) nw = g_deck.w;
    if (nh > g_deck.h) nh = g_deck.h;
    /* 以中心为基准缩放 */
    b->x += (b->w - nw) / 2;
    b->y += (b->h - nh) / 2;
    b->w = nw;
    b->h = nh;
    if (b->x < 0) b->x = 0;
    if (b->y < 0) b->y = 0;
    if (b->x + b->w > g_deck.w) b->x = g_deck.w - b->w;
    if (b->y + b->h > g_deck.h) b->y = g_deck.h - b->h;
    g_deck.dirty = 1;
    InvalidateRect(g_main, NULL, FALSE);
}

/* ---------- 编辑 ---------- */

static void SlEnsure(void)
{
    if (g_deck.np <= 0) return;
    if (g_deck.cur < 0) g_deck.cur = 0;
    if (g_deck.cur >= g_deck.np) g_deck.cur = g_deck.np - 1;
    int nb = g_deck.p[g_deck.cur].nb;
    if (nb <= 0) return;
    if (g_deck.cb < 0) g_deck.cb = 0;
    if (g_deck.cb >= nb) g_deck.cb = nb - 1;
    int L = QSlBoxLen(&g_deck, g_deck.cur, g_deck.cb);
    if (g_deck.care > L) g_deck.care = L;
    if (g_deck.care < 0) g_deck.care = 0;
}

static void SlChar(wchar_t ch)
{
    if (QSlBoxIsImage(&g_deck, g_deck.cur, g_deck.cb)) return;   /* 图片框不收字 */
    wchar_t s2[2] = { ch, 0 };
    QSlInsert(&g_deck, g_deck.cur, g_deck.cb, g_deck.care, s2, 1);
    g_deck.care++;
    g_deck.dirty = 1;
    g_caretOn = 1;
    SlEnsure();
}

static void SlBack(void)
{
    if (QSlBoxIsImage(&g_deck, g_deck.cur, g_deck.cb)) return;
    if (g_deck.care > 0)
    {
        QSlErase(&g_deck, g_deck.cur, g_deck.cb, g_deck.care - 1, 1);
        g_deck.care--;
        g_deck.dirty = 1;
        g_caretOn = 1;
    }
}

static void SlDelete(void)
{
    if (QSlBoxIsImage(&g_deck, g_deck.cur, g_deck.cb)) return;
    if (g_deck.care < QSlBoxLen(&g_deck, g_deck.cur, g_deck.cb))
    {
        QSlErase(&g_deck, g_deck.cur, g_deck.cb, g_deck.care, 1);
        g_deck.dirty = 1;
        g_caretOn = 1;
    }
}

static void SlMoveH(int dir)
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
        int nb = g_deck.p[g_deck.cur].nb;
        int k = g_deck.cb + dir;
        if (k >= 0 && k < nb) { g_deck.cb = k; g_deck.care = 0; g_caretOn = 1; }
        return;
    }
    int s, e;
    QSlLineRange(b->t, b->len, to, &s, &e);
    int c = col;
    if (c > e - s) c = e - s;
    g_deck.care = s + c;
    g_caretOn = 1;
}

static void SlHomeEnd(int end)
{
    const QSlBox *b = &g_deck.p[g_deck.cur].b[g_deck.cb];
    int col;
    int line = SlLineOf(b, g_deck.care, &col);
    int s, e;
    QSlLineRange(b->t, b->len, line, &s, &e);
    g_deck.care = end ? e : s;
    g_caretOn = 1;
}

/* ---------- 文件 ---------- */

static BOOL QslPath(const wchar_t *path)
{
    int L = lstrlenW(path);
    return L > 5 && path[L - 5] == L'.' &&
           (path[L - 4] == L'q' || path[L - 4] == L'Q') &&
           (path[L - 3] == L'r' || path[L - 3] == L'R') &&
           (path[L - 2] == L's' || path[L - 2] == L'S') &&
           (path[L - 1] == L'l' || path[L - 1] == L'L');
}

static void SlideMode(int on)
{
    if (!g_deckInit) { QSlInit(&g_deck); g_deckInit = 1; }
    if (on)
    {
        g_pageTab = 2;
        if (!TabEnabled(g_activeTab)) g_activeTab = TAB_TBL;
        SlEnsure();
    }
    else
    {
        g_pageTab = 0;
        g_activeTab = TAB_HOME;
        ShowScrollBar(g_main, SB_VERT, TRUE);
    }
    LayoutRibbon();
    InvalidateRect(g_main, NULL, FALSE);
}

static void SlideNew(void)
{
    QSlFree(&g_deck);
    QSlInit(&g_deck);
    g_deckInit = 1;
    g_deckFile[0] = 0;
    WpsForgetDeck();   /* 2.9.5：新建演示，另存为 .dpt/.dps 时按 PPT 97 写 */
    SlEnsure();
    SlideMode(1);
}

static void SlideOpen(void)
{
    wchar_t path[MAX_PATH];
    if (!PickPath(FALSE, L"QRSL 幻灯片 (*.qrsl)\0*.qrsl\0所有文件\0*.*\0", L"qrsl", path))
        return;
    QSl tmp;
    QSlInit(&tmp);
    if (!QSlLoad(&tmp, path))
    {
        QSlFree(&tmp);
        MessageBoxW(g_main, L"这个文件不是 QRSL 幻灯片，打不开。", L"Quiddre Officer", MB_ICONWARNING);
        return;
    }
    QSlFree(&g_deck);
    g_deck = tmp;
    g_deckInit = 1;
    wcscpy_s(g_deckFile, MAX_PATH, path);
    g_deck.cur = 0;
    g_deck.cb = 0;
    g_deck.care = 0;
    SlideMode(1);
}

static void SlideSave(void)
{
    wchar_t path[MAX_PATH];
    if (g_deckFile[0]) wcscpy_s(path, MAX_PATH, g_deckFile);
    else
    {
        if (!PickPath(TRUE, FILTER_DECK_SAVE, L"", path)) return;
        ApplyPickExt(path, FILTER_DECK_SAVE, g_pickIdx);   /* 2.9.5：后缀跟着选中的过滤器走 */
        if (!PathHasExt(path)) wcscat_s(path, MAX_PATH, L".qrsl");
    }
    if (EndsEx(path, L".dps") || EndsEx(path, L".dpt"))   /* 2.9：WPS 演示存回原容器 */
    {
        BakUpW(path);
        if (!WpsDeckSave(&g_deck, path))
        {
            MessageBoxW(g_main, L"写不回 .dps：要么文件被 WPS 占着，要么里面是 WPS 私有二进制包（只读）。改完请「另存为」.pptx 或 .qrsl。", L"Quiddre Officer", MB_ICONWARNING);
            return;
        }
        wcscpy_s(g_deckFile, MAX_PATH, path);
        g_deck.dirty = 0;
        InvalidateRect(g_main, NULL, FALSE);
        return;
    }
    if (EndsWithI(path, L".ppt"))
    {
        BakUpW(path);
        {   /* 1.6：先走编辑式回写，原文件的母版/图片/色块/坐标一律不动，只替换文字 */
            int pr = PptPatchSave(path, &g_deck);
            if (pr != 0)
            {
                if (!PptWrite(&g_deck, path))
                {
                    MessageBoxW(g_main, L"写回 .ppt 失败，看看文件是不是被 PowerPoint 占着。", L"Quiddre Officer", MB_ICONERROR);
                    return;
                }
            }
        }
        wcscpy_s(g_deckFile, MAX_PATH, path);
        g_deck.dirty = 0;
        InvalidateRect(g_main, NULL, FALSE);
        return;
    }
    if (!QSlSave(&g_deck, path))
    {
        MessageBoxW(g_main, L"保存失败，看看路径。", L"Quiddre Officer", MB_ICONWARNING);
        return;
    }
    wcscpy_s(g_deckFile, MAX_PATH, path);
    g_deck.dirty = 0;
    InvalidateRect(g_main, NULL, FALSE);
}

/* ---------- 键鼠 ---------- */

static void SlEnter(void) { SlChar(L'\n'); }

static void SlTabNext(int dir)
{
    int nb = g_deck.p[g_deck.cur].nb;
    int k = g_deck.cb + dir;
    if (k >= 0 && k < nb) { g_deck.cb = k; g_deck.care = 0; g_caretOn = 1; }
}

static int SlHit(int mx, int my)
{
    int t = SlThumbHit(mx, my);
    if (t >= 0)
    {
        g_deck.cur = t;
        g_deck.cb = 0;
        g_deck.care = 0;
        SlEnsure();
        InvalidateRect(g_main, NULL, FALSE);
        return 1;
    }
    int id = SlPanelHit(mx, my);
    if (id) { DoItem(id); return 1; }
    if (mx >= SL_LEFT && my >= TOP_H)
    {
        if (SlBoxAt(mx, my) >= 0) { InvalidateRect(g_main, NULL, FALSE); return 1; }
        return (mx < SL_LEFT + 30) ? 0 : 1;
    }
    return 0;
}

static int SlWheel(int delta) { (void)delta; return 1; }

static int SlKey(WPARAM vk, BOOL shift, BOOL ctrl)
{
    (void)shift;
    if (ctrl)
    {
        if (vk == 'S') { SlideSave(); return 1; }
        if (vk == 'O') { SlideOpen(); return 1; }
        if (vk == 'N') { SlideNew(); return 1; }
        return 0;
    }
    switch (vk)
    {
    case VK_LEFT:
        if (g_deck.care == 0) { SlTabNext(-1); SlHomeEnd(1); }
        else SlMoveH(-1);
        return 1;
    case VK_RIGHT:
        if (g_deck.care >= QSlBoxLen(&g_deck, g_deck.cur, g_deck.cb))
        { SlTabNext(1); SlHomeEnd(0); }
        else SlMoveH(1);
        return 1;
    case VK_UP:    SlMoveV(-1); return 1;
    case VK_DOWN:  SlMoveV(1); return 1;
    case VK_HOME:  SlHomeEnd(0); return 1;
    case VK_END:   SlHomeEnd(1); return 1;
    case VK_BACK:  SlBack(); return 1;
    case VK_DELETE: SlDelete(); return 1;
    case VK_RETURN: SlEnter(); return 1;
    case VK_TAB:   SlTabNext(shift ? -1 : 1); return 1;
    case VK_PRIOR: if (g_deck.cur > 0) { g_deck.cur--; g_deck.cb = 0; g_deck.care = 0; SlEnsure(); } return 1;
    case VK_NEXT:  if (g_deck.cur + 1 < g_deck.np) { g_deck.cur++; g_deck.cb = 0; g_deck.care = 0; SlEnsure(); } return 1;
    }
    return 0;
}

#endif /* SLWIN_H */
