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
        for (int k = a; k < b; k++) total += CharW(r->size, r->bold, r->text[k - s]);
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
    memset(L, 0, sizeof(*L));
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

void LayoutBuild(QLayout *L, const QDoc *d)
{
    LayoutFree(L);
    if (!d->npar) return;

    QPage *pg = NewPage(L);
    int y = MARGIN;
    for (int i = 0; i < d->npar; i++)
        BreakPara(L, &pg, &y, d, i);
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
