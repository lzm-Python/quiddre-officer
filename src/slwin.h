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
            FillBox(dc, x + 6 + (int)(b->x * sc), y + 6 + (int)(b->y * sc),
                    (int)(b->w * sc), (int)(b->h * sc), RGB(244, 242, 236));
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
    DrawLabel(dc, g_fontUI, C_INK, L"文本框", rx + 16, TOP_H + 12, SL_RIGHT - 32, 22,
              DT_LEFT | DT_TOP | DT_SINGLELINE);
    wchar_t info[96];
    wsprintfW(info, L"第 %d 页 / 共 %d 页 · 第 %d 个框", g_deck.cur + 1, g_deck.np, g_deck.cb + 1);
    DrawLabel(dc, g_fontTiny, C_INK3, info, rx + 16, TOP_H + 34, SL_RIGHT - 32, 16,
              DT_LEFT | DT_TOP | DT_SINGLELINE);

    const QSlBox *cb = &pg->b[g_deck.cb];
    g_nslRb = 0;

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
    wchar_t s2[2] = { ch, 0 };
    QSlInsert(&g_deck, g_deck.cur, g_deck.cb, g_deck.care, s2, 1);
    g_deck.care++;
    g_deck.dirty = 1;
    g_caretOn = 1;
    SlEnsure();
}

static void SlBack(void)
{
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
        MessageBoxW(g_main, L"这个文件不是 QRSL 1，打不开。", L"Quiddre Officer", MB_ICONWARNING);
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
        if (!PickPath(TRUE, L"QRSL 幻灯片 (*.qrsl)\0*.qrsl\0", L"qrsl", path)) return;
        int L = lstrlenW(path);
        if (L < 5 || !QslPath(path)) wcscat_s(path, MAX_PATH, L".qrsl");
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
