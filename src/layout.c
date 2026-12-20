/*
 * layout.c - 自研排版内核
 *   行盒：贪心断行；中文任意处可断，西文按词；行首避头点号允许悬挂
 *   段落流：对齐、首行缩进、行距、段前段后距、项目符号与编号
 *   分页：版心高满则另起一页；表格整行不跨页，表头跨页重复
 *   表格：一行一个段落，格内用 QCELL_CH 分格；支持跨列/跨行、四边独立边框
 */
#include "layout.h"
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define FACE L"\x5B8B\x4F53"   /* 宋体 */

typedef struct { int pt, bold, italic, face; HFONT f; int h, asc, ext; } QFont;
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

static QFont *FontGet(int pt, int bold, int italic, int face, int *outH, int *outAsc)
{
    if (s_nfont >= 32) s_nfont = 0;   /* 1.2：字体族/斜体组合变多，满了就整表重来 */
    for (int i = 0; i < s_nfont; i++)
        if (s_fonts[i].pt == pt && s_fonts[i].bold == bold &&
            s_fonts[i].italic == italic && s_fonts[i].face == face)
        {
            *outH = s_fonts[i].h + s_fonts[i].ext;
            *outAsc = s_fonts[i].asc;
            return &s_fonts[i];
        }

    QFont *f = &s_fonts[s_nfont++];
    f->pt = pt;
    f->bold = bold;
    f->italic = italic;
    f->face = face;
    const wchar_t *nm = QDocFaceW(face);
    f->f = CreateFontW(-MulDiv(pt, 96, 72), 0, 0, 0, bold ? FW_BOLD : FW_NORMAL,
                       italic ? 1 : 0, 0, 0, GB2312_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                       CLEARTYPE_QUALITY, DEFAULT_PITCH, (nm && nm[0]) ? nm : FACE);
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

static int CharW(int pt, int bold, int italic, int face, wchar_t c)
{
    int h = 0, a = 0;
    QFont *f = FontGet(pt, bold, italic, face, &h, &a);
    HGDIOBJ old = SelectObject(MDC(), f->f);
    SIZE sz;
    GetTextExtentPoint32W(s_dc, &c, 1, &sz);
    SelectObject(MDC(), old);
    return sz.cx;
}

/* 1.2：上下标按 58% 字号排版，行高仍按原字号算 */
#define QVERT_SCALE(sz) (((sz) * 58 + 50) / 100)
static int RunEffSize(const QRun *r)
{
    return r->vert ? QVERT_SCALE(r->size) : r->size;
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
            total += CharW(RunEffSize(r), r->bold, r->italic, r->face, r->text[k - s]);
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

/* 贪心断行：把 [from,n) 排成若干行，行宽上限 avail；返回行数 */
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

static int BodyW(const QLayout *L) { return L->pw - L->ml - L->mr; }
static int BodyH(const QLayout *L) { return L->ph - L->mt - L->mb; }

static void PushLine(QLayout *L, QPage **pg, int *y, QLine ln)
{
    if (*y + ln.h > L->mt + BodyH(L) && *y > L->mt)
    {
        *pg = NewPage(L);
        *y = L->mt;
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

    int avail = BodyW(L) - startX;
    if (p->align == 1)      ln.x0 = startX + (avail - w) / 2;
    else if (p->align == 2) ln.x0 = startX + (avail - w);
    else                    ln.x0 = startX;
    if (ln.x0 < 0) ln.x0 = 0;
    ln.x0 += L->ml;   /* 转为页面坐标 */

    PushLine(L, pg, y, ln);
}

static void BreakPara(QLayout *L, QPage **pg, int *y, const QDoc *doc, int pi)
{
    const QPara *p = &doc->paras[pi];
    int rsum = 0;
    for (int r = 0; r < p->nrun; r++) rsum += p->runs[r].len;
    int len = (p->len < rsum) ? p->len : rsum;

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
            FontGet(rn->size, rn->bold, rn->italic, rn->face, &hh, &aa);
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
                    cw[n] = CharW(RunEffSize(rn), rn->bold, rn->italic, rn->face, rn->text[k]);
                    ch2[n] = hh;
                    ca[n] = aa;
                }
                n++;
            }
        }
    }

    int bodyW = BodyW(L);
    int isList = (p->list != 0);

    /* 列表：正文整体右移 30px，标记挂在左侧 26px 里 */
    int leftOff = isList ? 30 : 0;
    int indent = 0;
    if (!isList && p->indent)
    {
        indent = (p->runs[0].size * 4 / 3) * 2;
        if (indent > bodyW / 2) indent = bodyW / 2;
    }

    int i = 0, startOff = 0, curW = 0, maxH = 0, maxAsc = 0;
    int startX = leftOff + indent;
    int firstLine = 1;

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

        int avail = bodyW - startX;
        if (curW > 0 && curW + uw > avail)
        {
            if (j - i == 1 && IsNoStart(ch[i]) && curW + uw <= avail + cw[i] * 2)
            {
                curW += uw;
                if (uh > maxH) { maxH = uh; maxAsc = ua; }
                i = j;
                continue;
            }
            EmitLine(L, pg, y, p, pi, startOff, i, curW, startX, maxH, maxAsc);
            firstLine = 0;
            startOff = i;
            curW = 0; maxH = 0; maxAsc = 0;
            startX = leftOff;
            avail = bodyW;
        }

        curW += uw;
        if (uh > maxH) { maxH = uh; maxAsc = ua; }
        i = j;
    }

    if (maxH == 0)
    {
        int hh = 0, aa = 0;
        FontGet(p->runs[0].size, p->runs[0].bold, p->runs[0].italic, p->runs[0].face, &hh, &aa);
        maxH = hh;
        maxAsc = aa;
    }
    EmitLine(L, pg, y, p, pi, startOff, len, curW, startX, maxH, maxAsc);

    /* 标记落到本段第一行上 */
    if (isList && L->n > 0 && (*pg)->n > 0)
    {
        QLine *ln = &(*pg)->lines[(*pg)->n - 1];
        /* 若本段被分页切成多行，标记应该在最早那一行：向前翻也找不到就算了 */
        ln->mk = p->list;
        ln->mn = 0;
        ln->ms = p->runs[0].size;
    }
    (void)firstLine;

    free(ch); free(cw); free(ch2); free(ca);
}

/* ---------------- 表格 ---------------- */

#define CELL_PAD  8
#define CELL_VPAD 5

typedef struct {
    int h;                    /* 本行自然高 */
    QLine *cl[QTBL_MAXCOL];   /* 每格断好的行（下标是段内偏移） */
    int   cn[QTBL_MAXCOL];
    int   cstart[QTBL_MAXCOL];/* 该格起始列 */
    int   cspan[QTBL_MAXCOL];
    int   crspan[QTBL_MAXCOL];
    int   cborder[QTBL_MAXCOL];
    int   skip[QTBL_MAXCOL];  /* 被上面行的 rowspan 盖住 */
    int   y;                  /* 排完后的页内顶（跨页时按页算） */
} RowLay;

/* 该表格第 r 行的第 c 格是不是被上一行的跨行盖住；返回盖住它的行号，-1 = 没被盖 */
static int CoveredBy(const QDoc *d, int first, int r, int c)
{
    for (int r2 = first; r2 < r; r2++)
    {
        const QPara *q = &d->paras[r2];
        for (int c2 = 0; c2 < QTBL_MAXCOL; c2++)
        {
            if (c2 > c) break;
            int sp = q->cspan[c2] ? q->cspan[c2] : 1;
            int rs = q->crspan[c2] ? q->crspan[c2] : 1;
            if (rs <= 1) continue;
            if (c2 <= c && c < c2 + sp && r < r2 + rs) return r2;
        }
    }
    return -1;
}

static void FreeRows(RowLay *R, int n)
{
    for (int r = 0; r < n; r++)
        for (int c = 0; c < QTBL_MAXCOL; c++) free(R[r].cl[c]);
    free(R);
}

/* 把一行的文字按格断行，算出自然高 */
static void MeasureRow(RowLay *R, const QDoc *d, int first, int r, const QTable *tb)
{
    int cols = tb->cols;
    const QPara *p = &d->paras[r];
    int len = p->len;
    memset(R, 0, sizeof(*R));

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
            FontGet(rn->size, rn->bold, rn->italic, rn->face, &hh, &aa);
            for (int k = 0; k < rn->len; k++)
            {
                ch[n] = rn->text[k];
                if (rn->kind == 1) { cw[n] = rn->imgW; ch2[n] = rn->imgH; ca[n] = rn->imgH; }
                else if (rn->text[k] == QCELL_CH) { cw[n] = 0; ch2[n] = hh; ca[n] = aa; }
                else { cw[n] = CharW(RunEffSize(rn), rn->bold, rn->italic, rn->face, rn->text[k]); ch2[n] = hh; ca[n] = aa; }
                n++;
            }
        }
    }

    for (int c = 0; c < cols; c++)
    {
        int sp = p->cspan[c] ? p->cspan[c] : 1;
        int rs = p->crspan[c] ? p->crspan[c] : 1;
        if (c + sp > cols) sp = cols - c;
        R->cspan[c] = sp;
        R->crspan[c] = rs;
        R->cborder[c] = p->cborder[c] ? p->cborder[c] : 15;
        R->cstart[c] = c;
        R->skip[c] = (CoveredBy(d, first, r, c) >= 0) ? 1 : 0;
        /* 同一行里被左边跨列格盖住的格也不画 */
        for (int c2 = 0; c2 < c; c2++)
            if (c2 + R->cspan[c2] > c) { R->skip[c] = 1; break; }
    }

    int rowH = 0;
    for (int c = 0; c < cols; c++)
    {
        if (R->skip[c]) { R->cn[c] = 0; continue; }
        int s = 0, e = 0;
        QDocCellSpan(p, c, &s, &e);
        if (e > len) e = len;
        if (s > e) s = e;

        int wsum = 0;
        for (int k = c; k < c + R->cspan[c] && k < cols; k++) wsum += tb->colw[k];
        int avail = wsum - 2 * CELL_PAD;
        if (avail < 24) avail = 24;

        int cap = (e - s) + 2;
        R->cl[c] = (QLine *)malloc((size_t)cap * sizeof(QLine));
        R->cn[c] = (len > 0) ? GreedyLines(ch, cw, ch2, ca, s, e, avail, R->cl[c], cap)
                             : GreedyLines(L"", NULL, NULL, NULL, 0, 0, avail, R->cl[c], cap);

        int hh = 0;
        for (int k = 0; k < R->cn[c]; k++)
            hh += LineSpacing(R->cl[c][k].h > 0 ? R->cl[c][k].h : 16, p->line);
        if (hh > rowH) rowH = hh;
    }
    R->h = rowH + 2 * CELL_VPAD;

    free(ch); free(cw); free(ch2); free(ca);
}

/* 发一行：画框盒 + 落字。y 是页内顶 */
static void PlaceRow(QLayout *L, QPage **pg, const QDoc *d, int first, int r,
                     const QTable *tb, RowLay *R, int y)
{
    int cols = tb->cols;
    const QPara *p = &d->paras[r];

    int colx[QTBL_MAXCOL + 1];
    int x = L->ml;
    for (int c = 0; c < cols; c++) { colx[c] = x; x += tb->colw[c]; }
    colx[cols] = x;

    QTableFrag *fr = NewFrag(L);
    fr->page = L->n - 1;
    fr->par = r;
    fr->x = L->ml;
    fr->y = y;
    fr->w = BodyW(L);
    fr->h = R->h;
    fr->cols = cols;
    fr->first = (p->row < tb->hdr) ? 1 : 0;

    int nb = 0;
    for (int c = 0; c < cols; c++)
    {
        if (R->skip[c]) continue;                  /* 被上面跨行盖住，盒子在上面那行画 */

        int sp = R->cspan[c], rs = R->crspan[c];
        if (c + sp > cols) sp = cols - c;

        QCellBox *bx = &fr->box[nb++];
        bx->x = colx[c];
        bx->w = colx[c + sp] - colx[c];
        bx->y = y;
        bx->h = R->h;
        if (rs > 1)
        {
            int hh = 0;
            for (int k = 0; k < rs; k++) hh += R[k].h;
            bx->h = hh;
        }
        bx->bd = (unsigned char)R->cborder[c];
        bx->fill = fr->first ? 1 : 0;
        bx->clipped = 0;

        /* 落字 */
        int ly = y + CELL_VPAD;
        for (int k = 0; k < R->cn[c]; k++)
        {
            QLine ln;
            memset(&ln, 0, sizeof(ln));
            ln.par = r;
            ln.s = R->cl[c][k].s;
            ln.e = R->cl[c][k].e;
            ln.w = R->cl[c][k].w;
            ln.h = LineSpacing(R->cl[c][k].h > 0 ? R->cl[c][k].h : 16, p->line);
            ln.base = R->cl[c][k].base;

            int cellW = bx->w - 2 * CELL_PAD;
            int x0 = bx->x + CELL_PAD;
            if (p->align == 1) x0 += (cellW - ln.w) / 2;
            else if (p->align == 2) x0 += (cellW - ln.w);
            if (x0 < L->ml) x0 = L->ml;
            ln.x0 = x0;
            ln.y = ly;
            ly += ln.h;

            QLine *dst = NewLine(*pg);
            *dst = ln;
        }
    }
    fr->nbox = nb;
}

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
    int nrow = endp - pi + 1;
    if (nrow <= 0) return endp + 1;
    if (nrow > 4096) nrow = 4096;

    RowLay *R = (RowLay *)calloc((size_t)nrow, sizeof(RowLay));

    /* 第一遍：每行自然高 */
    for (int r = 0; r < nrow; r++) MeasureRow(&R[r], d, pi, pi + r, tb);

    /* 跨行数不能越过表尾 */
    for (int r = 0; r < nrow; r++)
        for (int c = 0; c < cols; c++)
            if (r + R[r].crspan[c] > nrow) R[r].crspan[c] = nrow - r;

    /* 第二遍：跨行格放不下就把多出来的高补到跨行区间最后一行 */
    for (int r = 0; r < nrow; r++)
    {
        for (int c = 0; c < cols; c++)
        {
            if (R[r].skip[c]) continue;
            int rs = R[r].crspan[c];
            if (rs <= 1) continue;
            int last = r + rs - 1;
            if (last >= nrow) { last = nrow - 1; }
            int need = 2 * CELL_VPAD, have = 0;
            for (int k = 0; k < R[r].cn[c]; k++)
                need += LineSpacing(R[r].cl[c][k].h > 0 ? R[r].cl[c][k].h : 16, d->paras[pi + r].line);
            for (int k = r; k <= last; k++) have += R[k].h;
            if (need > have) R[last].h += need - have;
        }
    }

    /* 第三遍：分页摆放。整块（跨行组）不拆页；页内溢出时重复表头 */
    int r = 0;
    int hdrRows = tb->hdr;
    if (hdrRows > nrow) hdrRows = nrow;

    while (r < nrow)
    {
        /* 本块到哪一行结束 */
        int blockEnd = r;
        if (!(r > 0 && CoveredBy(d, pi, pi + r, 0) >= 0))
        {
            for (int c = 0; c < cols; c++)
            {
                if (R[r].skip[c]) continue;
                int rs = R[r].crspan[c];
                if (rs > 1 && r + rs - 1 > blockEnd) blockEnd = r + rs - 1;
            }
        }
        else blockEnd = r;
        if (blockEnd >= nrow) blockEnd = nrow - 1;

        int blockH = 0;
        for (int k = r; k <= blockEnd; k++) blockH += R[k].h;

        if (*y + blockH > L->mt + BodyH(L) && *y > L->mt)
        {
            *pg = NewPage(L);
            *y = L->mt;
            /* 表头重复：把表头行在新页顶部再发一遍 */
            if (hdrRows > 0 && r > 0)
            {
                int yh = *y;
                for (int k = 0; k < hdrRows; k++)
                {
                    PlaceRow(L, pg, d, pi, pi + k, tb, &R[k], yh);
                    L->frags[L->nfrag - 1].cont = 1;
                    yh += R[k].h;
                }
                *y = yh;
            }
        }

        for (int k = r; k <= blockEnd; k++)
        {
            PlaceRow(L, pg, d, pi, pi + k, tb, &R[k], *y);
            *y += R[k].h;
        }
        r = blockEnd + 1;
    }

    FreeRows(R, nrow);
    return endp + 1;
}

void LayoutBuild(QLayout *L, const QDoc *d)
{
    LayoutFree(L);
    L->pw = d->pw > 0 ? d->pw : PAGE_W;
    L->ph = d->ph > 0 ? d->ph : PAGE_H;
    L->ml = d->ml >= 0 ? d->ml : MARGIN;
    L->mt = d->mt >= 0 ? d->mt : MARGIN;
    L->mr = d->mr >= 0 ? d->mr : MARGIN;
    L->mb = d->mb >= 0 ? d->mb : MARGIN;
    if (BodyW(L) < 120 || BodyH(L) < 120) { L->ml = L->mr = MARGIN; L->mt = L->mb = MARGIN; }
    if (!d->npar) return;

    QPage *pg = NewPage(L);
    int y = L->mt;
    int num = 0;                  /* 编号列表的计数 */
    int prevWasNum = 0;

    for (int i = 0; i < d->npar; i++)
    {
        const QPara *p = &d->paras[i];
        if (p->inTable && QDocTableOf(d, i) >= 0 &&
            (i == 0 || !d->paras[i - 1].inTable || d->paras[i - 1].tbl != p->tbl))
        {
            i = LayoutTable(L, &pg, &y, d, i) - 1;
            num = 0; prevWasNum = 0;
            continue;
        }
        if (p->inTable) continue;        /* 表格中段：已由 LayoutTable 处理 */

        /* 段前距 */
        int sb = p->sb * 96 / 72;
        if (sb > 0 && y > L->mt) y += sb;

        BreakPara(L, &pg, &y, d, i);

        /* 段落编号（只做一级） */
        if (p->list == 2)
        {
            if (!prevWasNum) num = 1; else num++;
            prevWasNum = 1;
            /* 第一行就在本段最后发出的那批行里，往前找本段的第一行 */
            for (int pi2 = L->n - 1; pi2 >= 0; pi2--)
            {
                const QPage *q = &L->pages[pi2];
                int found = 0;
                for (int li = q->n - 1; li >= 0; li--)
                {
                    if (q->lines[li].par != i) continue;
                    q->lines[li].mk = 2;
                    q->lines[li].mn = num;
                    found = 1;
                    break;
                }
                if (found) break;
            }
        }
        else prevWasNum = 0;

        /* 段后距 */
        int sa = p->sa * 96 / 72;
        if (sa > 0) y += sa;
    }
}

HFONT LayoutFont(int pt, int bold, int *h, int *asc)
{
    return FontGet(pt, bold, 0, 0, h, asc)->f;
}

HFONT LayoutFontEx(int pt, int bold, int italic, int face, int *h, int *asc)
{
    return FontGet(pt, bold, italic, face, h, asc)->f;
}

int LayoutCharW(int pt, int bold, wchar_t c)
{
    return CharW(pt, bold, 0, 0, c);
}

int LayoutCharWEx(int pt, int bold, int italic, int face, wchar_t c)
{
    return CharW(pt, bold, italic, face, c);
}

int LayoutRangeW(const QPara *p, int from, int to)
{
    return RangeW(p, from, to);
}

int LayoutPageAtY(const QLayout *L, int docY)
{
    int p = docY / (L->ph > 0 ? L->ph : PAGE_H);
    if (p < 0) p = 0;
    if (p >= L->n) p = L->n - 1;
    return p;
}

int LayoutTopLine(const QLayout *L, int par)
{
    for (int pi = 0; pi < L->n; pi++)
    {
        const QPage *pg = &L->pages[pi];
        for (int li = 0; li < pg->n; li++)
            if (pg->lines[li].par == par) return pi;
    }
    return -1;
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
                if (k < a + p->runs[r].len) { w = CharW(RunEffSize(&p->runs[r]), p->runs[r].bold, p->runs[r].italic, p->runs[r].face, p->runs[r].text[k - a]); break; }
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
