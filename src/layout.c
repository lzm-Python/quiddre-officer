/*
 * layout.c - 自研排版内核第一层
 *   行盒：贪心断行；中文任意处可断，西文按词；行首避头点号允许悬挂
 *   段落流：对齐、首行缩进、行距
 *   分页：内容高 931px 满则另起一页
 */
#include "layout.h"
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define FACE L"\x5B8B\x4F53"   /* 宋体 */

typedef struct { int pt, bold; HFONT f; int h, asc, ext; } QFont;
static QFont s_fonts[32];
static int   s_nfont = 0;
static HDC   s_dc = NULL;

static HDC MDC(void)
{
    if (!s_dc)
    {
        s_dc = CreateCompatibleDC(NULL);
        SetBkMode(s_dc, TRANSPARENT);
    }
    return s_dc;
}

static QFont *FontGet(int pt, int bold, int *outH, int *outAsc)
{
    for (int i = 0; i < s_nfont; i++)
        if (s_fonts[i].pt == pt && s_fonts[i].bold == bold)
        {
            *outH = s_fonts[i].h + s_fonts[i].ext;
            *outAsc = s_fonts[i].asc;
            return &s_fonts[i];
        }

    QFont *f = &s_fonts[s_nfont++];
    f->pt = pt;
    f->bold = bold;
    f->f = CreateFontW(-MulDiv(pt, 96, 72), 0, 0, 0, bold ? FW_BOLD : FW_NORMAL,
                       0, 0, 0, GB2312_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                       CLEARTYPE_QUALITY, DEFAULT_PITCH, FACE);
    HGDIOBJ old = SelectObject(MDC(), f->f);
    TEXTMETRICW tm;
    GetTextMetricsW(s_dc, &tm);
    f->h = tm.tmHeight;
    f->asc = tm.tmAscent;
    f->ext = tm.tmExternalLeading;
    SelectObject(MDC(), old);
    *outH = f->h + f->ext;
    *outAsc = f->asc;
    return f;
}

static int CharW(int pt, int bold, wchar_t c)
{
    int h = 0, a = 0;
    QFont *f = FontGet(pt, bold, &h, &a);
    HGDIOBJ old = SelectObject(MDC(), f->f);
    SIZE sz;
    GetTextExtentPoint32W(s_dc, &c, 1, &sz);
    SelectObject(MDC(), old);
    return sz.cx;
}

static int RangeW(const QPara *p, int from, int to)
{
    int acc = 0, total = 0;
    for (int i = 0; i < p->nrun; i++)
    {
        const QRun *r = &p->runs[i];
        int s = acc, e = acc + r->len;
        acc = e;
        if (e <= from) continue;
        if (s >= to) break;
        int a = from > s ? from : s;
        int b = to < e ? to : e;
        if (r->kind == 1) { total += r->imgW * (b - a); continue; }
        for (int k = a; k < b; k++)
        {
            if (r->text[k - s] == QCELL_CH) continue;   /* 单元格分隔符零宽 */
            total += CharW(r->size, r->bold, r->text[k - s]);
        }
    }
    return total;
}

static int IsAlnum(wchar_t c)
{
    return (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'z') ||
           (c >= L'A' && c <= L'Z') || c == L'-' || c == L'\'' || c == L'_';
}

static int IsNoStart(wchar_t c)
{
    static const wchar_t *s = L"\x3002\xFF0C\x3001\xFF1B\xFF1A\xFF1F\xFF01\xFF09\x300B\x300D\x300F\x3011\x201D\x2019.,;:?!)]}%";
    return wcschr(s, c) != NULL;
}

static QPage *NewPage(QLayout *L)
{
    if (L->n + 1 > L->cap)
    {
        L->cap = L->cap * 2 + 8;
        L->pages = (QPage *)realloc(L->pages, (size_t)L->cap * sizeof(QPage));
    }
    QPage *p = &L->pages[L->n++];
    memset(p, 0, sizeof(*p));
    return p;
}

static QLine *NewLine(QPage *pg)
{
    if (pg->n + 1 > pg->cap)
    {
        pg->cap = pg->cap * 2 + 32;
        pg->lines = (QLine *)realloc(pg->lines, (size_t)pg->cap * sizeof(QLine));
    }
    return &pg->lines[pg->n++];
}

static int LineSpacing(int h, int rule)
{
    if (rule == 1) return h * 3 / 2;
    if (rule == 2) return h * 2;
    return h;
}

void LayoutFree(QLayout *L)
{
    for (int i = 0; i < L->n; i++) free(L->pages[i].lines);
    free(L->pages);
    free(L->frags);
    memset(L, 0, sizeof(*L));
}

static QTableFrag *NewFrag(QLayout *L)
{
    if (L->nfrag + 1 > L->capfrag)
    {
        L->capfrag = L->capfrag * 2 + 16;
        L->frags = (QTableFrag *)realloc(L->frags, (size_t)L->capfrag * sizeof(QTableFrag));
    }
    QTableFrag *f = &L->frags[L->nfrag++];
    memset(f, 0, sizeof(*f));
    return f;
}

/* 贪心断行：把 [from,n) 排成若干行，行宽上限 avail；返回行数
   out[i].s/.e 是数组下标（不是段落偏移） */
static int GreedyLines(const wchar_t *ch, const int *cw, const int *ch2, const int *ca,
                       int from, int n, int avail, QLine *out, int outcap)
{
    int count = 0, i = from, startOff = from, curW = 0, maxH = 0, maxAsc = 0;

    while (i < n)
    {
        int j = i + 1;
        if (IsAlnum(ch[i]))
            while (j < n && IsAlnum(ch[j])) j++;

        int uw = 0, uh = 0, ua = 0;
        for (int k = i; k < j; k++)
        {
            uw += cw[k];
            if (ch2[k] > uh) { uh = ch2[k]; ua = ca[k]; }
        }

        if (curW > 0 && curW + uw > avail)
        {
            if (j - i == 1 && IsNoStart(ch[i]) && curW + uw <= avail + cw[i] * 2)
            {
                curW += uw;
                if (uh > maxH) { maxH = uh; maxAsc = ua; }
                i = j;
                continue;
            }
            if (count < outcap)
            {
                out[count].s = startOff;
                out[count].e = i;
                out[count].w = curW;
                out[count].h = maxH ? maxH : 16;
                out[count].base = maxAsc;
                count++;
            }
            startOff = i;
            curW = 0; maxH = 0; maxAsc = 0;
        }

        curW += uw;
        if (uh > maxH) { maxH = uh; maxAsc = ua; }
        i = j;
    }

    if (count < outcap)
    {
        out[count].s = startOff;
        out[count].e = n;
        out[count].w = curW;
        out[count].h = maxH ? maxH : 16;
        out[count].base = maxAsc;
        count++;
    }
    return count;
}

static void PushLine(QLayout *L, QPage **pg, int *y, QLine ln)
{
    if (*y + ln.h > PAGE_H - MARGIN && *y > MARGIN)
    {
        *pg = NewPage(L);
        *y = MARGIN;
    }
    ln.y = *y;
    *y += ln.h;
    QLine *d = NewLine(*pg);
    *d = ln;
}

static void EmitLine(QLayout *L, QPage **pg, int *y, const QPara *p, int pi,
                     int s, int e, int w, int startX, int h, int base)
{
    QLine ln;
    memset(&ln, 0, sizeof(ln));
    ln.par = pi;
    ln.s = s;
    ln.e = e;
    ln.w = w;
    ln.h = LineSpacing(h, p->line);
    ln.base = base;

    int avail = CONTENT_W - startX;
    if (p->align == 1)      ln.x0 = startX + (avail - w) / 2;
    else if (p->align == 2) ln.x0 = startX + (avail - w);
    else                    ln.x0 = startX;
    if (ln.x0 < 0) ln.x0 = 0;
    ln.x0 += MARGIN;   /* 转为页面坐标 */

    PushLine(L, pg, y, ln);
}

static void BreakPara(QLayout *L, QPage **pg, int *y, const QDoc *doc, int pi)
{
    const QPara *p = &doc->paras[pi];
    int len = p->len;

    wchar_t *ch = NULL;
    int *cw = NULL, *ch2 = NULL, *ca = NULL;
    if (len > 0)
    {
        ch  = (wchar_t *)malloc((size_t)len * sizeof(wchar_t));
        cw  = (int *)malloc((size_t)len * sizeof(int));
        ch2 = (int *)malloc((size_t)len * sizeof(int));
        ca  = (int *)malloc((size_t)len * sizeof(int));
        int n = 0;
        for (int r = 0; r < p->nrun; r++)
        {
            const QRun *rn = &p->runs[r];
            int hh = 0, aa = 0;
            FontGet(rn->size, rn->bold, &hh, &aa);
            for (int k = 0; k < rn->len; k++)
            {
                ch[n] = rn->text[k];
                if (rn->kind == 1)
                {
                    cw[n] = rn->imgW;
                    ch2[n] = rn->imgH;
                    ca[n] = rn->imgH;
                }
                else if (rn->text[k] == QCELL_CH)
                {
                    cw[n] = 0;
                    ch2[n] = hh;
                    ca[n] = aa;
                }
                else
                {
                    cw[n] = CharW(rn->size, rn->bold, rn->text[k]);
                    ch2[n] = hh;
                    ca[n] = aa;
                }
                n++;
            }
        }
    }

    int indent = p->indent ? (p->runs[0].size * 4 / 3) * 2 : 0;
    if (indent > CONTENT_W / 2) indent = CONTENT_W / 2;

    int i = 0, startOff = 0, curW = 0, maxH = 0, maxAsc = 0;
    int startX = indent;

    while (i < len)
    {
        int j = i + 1;
        if (IsAlnum(ch[i]))
            while (j < len && IsAlnum(ch[j])) j++;

        int uw = 0, uh = 0, ua = 0;
        for (int k = i; k < j; k++)
        {
            uw += cw[k];
            if (ch2[k] > uh) { uh = ch2[k]; ua = ca[k]; }
        }

        int avail = CONTENT_W - startX;
        if (curW > 0 && curW + uw > avail)
        {
            /* 行首避头点：点号挂在上一行末尾，不另起一行 */
            if (j - i == 1 && IsNoStart(ch[i]) && curW + uw <= avail + cw[i] * 2)
            {
                curW += uw;
                if (uh > maxH) { maxH = uh; maxAsc = ua; }
                i = j;
                continue;
            }
            EmitLine(L, pg, y, p, pi, startOff, i, curW, startX, maxH, maxAsc);
            startOff = i;
            curW = 0; maxH = 0; maxAsc = 0;
            startX = 0;
            avail = CONTENT_W;
        }

        curW += uw;
        if (uh > maxH) { maxH = uh; maxAsc = ua; }
        i = j;
    }

    if (maxH == 0)
    {
        int hh = 0, aa = 0;
        FontGet(p->runs[0].size, p->runs[0].bold, &hh, &aa);
        maxH = hh;
        maxAsc = aa;
    }
    EmitLine(L, pg, y, p, pi, startOff, len, curW, startX, maxH, maxAsc);

    free(ch); free(cw); free(ch2); free(ca);
}

/* 表格：一行一个段落，行内用 QCELL_CH 分格；行高 = 最高单元格内容高 + 上下留白，
   整行不跨页（放不下就整行挪到下一页） */
#define CELL_PAD  8
#define CELL_VPAD 5

static int LayoutTable(QLayout *L, QPage **pg, int *y, const QDoc *d, int pi)
{
    const QPara *p0 = &d->paras[pi];
    int t = p0->tbl;
    if (t < 0 || t >= d->ntbl) return pi + 1;

    const QTable *tb = &d->tbls[t];
    int cols = tb->cols;
    if (cols < 1) cols = 1;
    if (cols > QTBL_MAXCOL) cols = QTBL_MAXCOL;
    int endp = QDocTableEnd(d, pi);

    for (int r = pi; r <= endp; r++)
    {
        const QPara *p = &d->paras[r];
        int len = p->len;

        wchar_t *ch = NULL;
        int *cw = NULL, *ch2 = NULL, *ca = NULL;
        if (len > 0)
        {
            ch  = (wchar_t *)malloc((size_t)len * sizeof(wchar_t));
            cw  = (int *)malloc((size_t)len * sizeof(int));
            ch2 = (int *)malloc((size_t)len * sizeof(int));
            ca  = (int *)malloc((size_t)len * sizeof(int));
            int n = 0;
            for (int ri = 0; ri < p->nrun; ri++)
            {
                const QRun *rn = &p->runs[ri];
                int hh = 0, aa = 0;
                FontGet(rn->size, rn->bold, &hh, &aa);
                for (int k = 0; k < rn->len; k++)
                {
                    ch[n] = rn->text[k];
                    if (rn->kind == 1) { cw[n] = rn->imgW; ch2[n] = rn->imgH; ca[n] = rn->imgH; }
                    else if (rn->text[k] == QCELL_CH) { cw[n] = 0; ch2[n] = hh; ca[n] = aa; }
                    else { cw[n] = CharW(rn->size, rn->bold, rn->text[k]); ch2[n] = hh; ca[n] = aa; }
                    n++;
                }
            }
        }

        QLine *cl[QTBL_MAXCOL];
        int cn[QTBL_MAXCOL];
        int rowH = 0;

        for (int c = 0; c < cols; c++)
        {
            int s = 0, e = 0;
            QDocCellSpan(p, c, &s, &e);
            if (e > len) e = len;
            if (s > e) s = e;
            int avail = tb->colw[c] - 2 * CELL_PAD;
            if (avail < 24) avail = 24;

            int cap = (e - s) + 2;
            cl[c] = (QLine *)malloc((size_t)cap * sizeof(QLine));
            cn[c] = (len > 0) ? GreedyLines(ch, cw, ch2, ca, s, e, avail, cl[c], cap)
                              : GreedyLines(L"", NULL, NULL, NULL, 0, 0, avail, cl[c], cap);

            int hh = 0;
            for (int k = 0; k < cn[c]; k++)
                hh += LineSpacing(cl[c][k].h > 0 ? cl[c][k].h : 16, p->line);
            if (hh > rowH) rowH = hh;
        }
        rowH += 2 * CELL_VPAD;

        if (*y + rowH > PAGE_H - MARGIN && *y > MARGIN)
        {
            *pg = NewPage(L);
            *y = MARGIN;
        }

        int rowY = *y;
        QTableFrag *fr = NewFrag(L);
        fr->page = L->n - 1;
        fr->par = r;
        fr->x = MARGIN;
        fr->y = rowY;
        fr->w = CONTENT_W;
        fr->h = rowH;
        fr->cols = cols;
        fr->first = (p->row == 0) ? 1 : 0;
        int cxp = MARGIN;
        for (int c = 0; c <= cols; c++)
        {
            fr->colx[c] = cxp;
            if (c < cols) cxp += tb->colw[c];
        }

        for (int c = 0; c < cols; c++)
        {
            int cellW = tb->colw[c] - 2 * CELL_PAD;
            int ly = rowY + CELL_VPAD;
            for (int k = 0; k < cn[c]; k++)
            {
                QLine ln;
                memset(&ln, 0, sizeof(ln));
                ln.par = r;
                ln.s = cl[c][k].s;
                ln.e = cl[c][k].e;
                ln.w = cl[c][k].w;
                ln.h = LineSpacing(cl[c][k].h > 0 ? cl[c][k].h : 16, p->line);
                ln.base = cl[c][k].base;

                int x0 = MARGIN + (fr->colx[c] - MARGIN) + CELL_PAD;
                if (p->align == 1) x0 += (cellW - ln.w) / 2;
                else if (p->align == 2) x0 += (cellW - ln.w);
                if (x0 < MARGIN) x0 = MARGIN;
                ln.x0 = x0;
                ln.y = ly;
                ly += ln.h;

                QLine *dst = NewLine(*pg);
                *dst = ln;
            }
            free(cl[c]);
        }

        *y = rowY + rowH;
        free(ch); free(cw); free(ch2); free(ca);
    }

    return endp + 1;
}

void LayoutBuild(QLayout *L, const QDoc *d)
{
    LayoutFree(L);
    if (!d->npar) return;

    QPage *pg = NewPage(L);
    int y = MARGIN;
    for (int i = 0; i < d->npar; i++)
    {
        const QPara *p = &d->paras[i];
        if (p->inTable && QDocTableOf(d, i) >= 0 &&
            (i == 0 || !d->paras[i - 1].inTable || d->paras[i - 1].tbl != p->tbl))
        {
            i = LayoutTable(L, &pg, &y, d, i) - 1;
            continue;
        }
        if (p->inTable) continue;        /* 表格中段：已由 LayoutTable 处理 */
        BreakPara(L, &pg, &y, d, i);
    }
}

HFONT LayoutFont(int pt, int bold, int *h, int *asc)
{
    return FontGet(pt, bold, h, asc)->f;
}

int LayoutCharW(int pt, int bold, wchar_t c)
{
    return CharW(pt, bold, c);
}

int LayoutRangeW(const QPara *p, int from, int to)
{
    return RangeW(p, from, to);
}

int LayoutPageAtY(const QLayout *L, int docY)
{
    int p = docY / PAGE_H;
    if (p < 0) p = 0;
    if (p >= L->n) p = L->n - 1;
    return p;
}

int LayoutCaretRect(const QLayout *L, const QDoc *d, int pos, int *page, int *x, int *y, int *h)
{
    int par, off;
    QDocLocate(d, pos, &par, &off);

    for (int pi = 0; pi < L->n; pi++)
    {
        const QPage *pg = &L->pages[pi];
        for (int li = 0; li < pg->n; li++)
        {
            const QLine *ln = &pg->lines[li];
            if (ln->par != par) continue;
            if (off >= ln->s && off < ln->e)
            {
                *page = pi;
                *x = ln->x0 + RangeW(&d->paras[par], ln->s, off);
                *y = ln->y;
                *h = ln->h;
                return 1;
            }
            if (off == ln->e && (li + 1 >= pg->n || pg->lines[li + 1].par != par))
            {
                *page = pi;
                *x = ln->x0 + RangeW(&d->paras[par], ln->s, off);
                *y = ln->y;
                *h = ln->h;
                return 1;
            }
        }
    }
    return 0;
}

int LayoutHitTest(const QLayout *L, const QDoc *d, int page, int x, int y)
{
    if (page < 0 || page >= L->n) return 0;
    const QPage *pg = &L->pages[page];
    for (int li = 0; li < pg->n; li++)
    {
        const QLine *ln = &pg->lines[li];
        if (y < ln->y || y >= ln->y + ln->h) continue;

        const QPara *p = &d->paras[ln->par];
        int accX = ln->x0;
        int best = ln->s;
        for (int k = ln->s; k < ln->e; k++)
        {
            int w = 0, a = 0;
            for (int r = 0; r < p->nrun; r++)
            {
                if (k < a + p->runs[r].len) { w = CharW(p->runs[r].size, p->runs[r].bold, p->runs[r].text[k - a]); break; }
                a += p->runs[r].len;
            }
            if (x < accX + w / 2) { best = k; break; }
            accX += w;
            best = k + 1;
        }
        return QDocOffset(d, ln->par, best);
    }
    if (pg->n > 0)
    {
        const QLine *ln = &pg->lines[pg->n - 1];
        return QDocOffset(d, ln->par, ln->e);
    }
    return 0;
}
