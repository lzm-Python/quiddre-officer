/*
 * qstyle.c - 3.1 段落样式与目录
 *
 *   样式是"一套具体格式"：套用时把字号/加粗/字体/对齐/段距/缩进直接写进
 *   段落与 run，排版层不必认样式，导出 PDF / 打印 / DOCX 的路径都不用改。
 *   标题级别记在 p->sty 上，目录就是按它扫出来的。
 */
#include "qstyle.h"
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#define TOC_MAXENT 256

static void StySet(QStyle *s, const wchar_t *name, int size, int bold, int italic,
                   int face, int align, int line, int indent, int sb, int sa)
{
    memset(s, 0, sizeof(*s));
    wcsncpy(s->name, name, 15);
    s->name[15] = 0;
    s->size = size; s->bold = bold; s->italic = italic; s->face = face;
    s->align = align; s->line = line; s->indent = indent;
    s->sb = sb; s->sa = sa;
    s->color = 0;
}

void QDocStylesDefault(QDoc *d)
{
    StySet(&d->stys[QSTY_BODY], L"正文",   12, 0, 0, 0, 0, 0, 1,  0,  0);
    StySet(&d->stys[QSTY_H1],   L"标题 1", 18, 1, 0, 2, 0, 0, 0, 18, 12);
    StySet(&d->stys[QSTY_H2],   L"标题 2", 16, 1, 0, 2, 0, 0, 0, 14,  8);
    StySet(&d->stys[QSTY_H3],   L"标题 3", 14, 1, 0, 2, 0, 0, 0, 12,  6);
    StySet(&d->stys[QSTY_TOCH], L"目录",   16, 1, 0, 2, 1, 0, 0, 12, 12);
    StySet(&d->stys[QSTY_TOC],  L"目录条目", 12, 0, 0, 0, 0, 0, 0, 2, 2);
}

int QDocStyAt(const QDoc *d, int pos)
{
    int par = 0, off = 0;
    if (d->npar < 1) return QSTY_BODY;
    QDocLocate(d, pos, &par, &off);
    return d->paras[par].sty;
}

void QDocApplyStyOne(QDoc *d, int par, int sty)
{
    if (par < 0 || par >= d->npar) return;
    if (sty < 0 || sty >= QSTY_COUNT) return;
    QPara *p = &d->paras[par];
    const QStyle *s = &d->stys[sty];

    p->sty = sty;
    p->align = s->align;
    p->line = s->line;
    p->indent = s->indent;
    p->sb = s->sb;
    p->sa = s->sa;
    if (sty == QSTY_H1 || sty == QSTY_H2 || sty == QSTY_H3 || sty == QSTY_TOCH) p->list = 0;
    if (sty == QSTY_TOC) p->tocSrc = -1;

    for (int j = 0; j < p->nrun; j++)
    {
        QRun *r = &p->runs[j];
        if (r->kind != 0) continue;
        r->size = s->size;
        r->bold = s->bold;
        r->italic = s->italic;
        r->face = s->face;
        r->color = s->color;
    }

    /* 光标落在这段里时把输入格式也跟着换掉，接着打字才对 */
    int total = QDocTotal(d);
    int s0 = QDocOffset(d, par, 0);
    int e0 = s0 + p->len;
    if (d->pos <= e0 && d->pos >= s0 && d->anchor == d->pos && (d->pos == total || sty <= QSTY_H3))
    {
        d->curSize = s->size;
        d->curBold = s->bold;
        d->curItalic = s->italic;
        d->curFace = s->face;
        d->curColor = s->color;
    }
}

void QDocApplyStyRange(QDoc *d, int from, int to, int sty)
{
    if (d->npar < 1) return;
    if (from > to) { int t = from; from = to; to = t; }
    int p1 = 0, o1 = 0, p2 = 0, o2 = 0;
    QDocLocate(d, from, &p1, &o1);
    QDocLocate(d, to, &p2, &o2);
    /* 选区正好落在段首时不要多带下一段 */
    if (p2 > p1 && o2 == 0) p2--;
    for (int i = p1; i <= p2 && i < d->npar; i++) QDocApplyStyOne(d, i, sty);
}

/* 段落里可进目录的文字（不取图片与单元格分隔符） */
static int ParaPlainText(const QPara *p, wchar_t *out, int cap)
{
    int n = 0;
    for (int j = 0; j < p->nrun && n < cap - 1; j++)
    {
        const QRun *r = &p->runs[j];
        if (r->kind != 0) continue;
        for (int k = 0; k < r->len && n < cap - 1; k++)
        {
            if (r->text[k] == QCELL_CH) continue;
            out[n++] = r->text[k];
        }
    }
    out[n] = 0;
    return n;
}

/* 按 L 取某段所在页（1 起）；取不到给 1 */
static int PageOf(const QLayout *L, int par)
{
    if (!L) return 1;
    int pg = LayoutTopLine(L, par);
    return pg >= 0 ? pg + 1 : 1;
}

int QDocDropToc(QDoc *d)
{
    if (d->tocPar < 0 || d->tocPar >= d->npar) { d->tocPar = -1; d->tocN = 0; return 0; }
    int n = 1 + d->tocN;
    if (d->tocPar + n > d->npar) n = d->npar - d->tocPar;
    QDocDelPara(d, d->tocPar, n);
    d->tocPar = -1;
    d->tocN = 0;
    return n;
}

int QDocHasToc(const QDoc *d)
{
    return d->tocPar >= 0 && d->tocPar < d->npar;
}

int QDocTocUpdate(QDoc *d, const QLayout *L)
{
    if (d->tocPar < 0 || d->tocPar >= d->npar) return 0;
    int lv = d->tocLv;
    if (lv < 1) lv = 1;
    if (lv > 3) lv = 3;

    /* 先把标题（连同页码）扫出来，再动目录，免得边改边算 */
    static int sPar[TOC_MAXENT];
    static int sLv[TOC_MAXENT];
    static int sPg[TOC_MAXENT];
    static wchar_t sTxt[TOC_MAXENT][256];
    int n = 0;

    for (int i = 0; i < d->npar && n < TOC_MAXENT; i++)
    {
        const QPara *p = &d->paras[i];
        if (p->inTable) continue;
        if (p->sty < QSTY_H1 || p->sty > lv) continue;
        int tn = ParaPlainText(p, sTxt[n], 256);
        if (tn <= 0) continue;
        sPar[n] = i;
        sLv[n] = p->sty;
        sPg[n] = PageOf(L, i);
        n++;
    }

    if (d->tocN > 0) QDocDelPara(d, d->tocPar + 1, d->tocN);
    d->tocN = 0;

    const QStyle *ts = &d->stys[QSTY_TOC];
    int dotW = LayoutCharWEx(ts->size, ts->bold, ts->italic, ts->face, L'·');
    if (dotW < 1) dotW = 4;
    int avail = QDocCW(d) - 8;
    if (avail < 40) avail = 40;

    for (int k = 0; k < n; k++)
    {
        int at = d->tocPar + 1 + k;
        QDocInsPara(d, at, ts->size);
        QPara *p = &d->paras[at];

        wchar_t buf[512];
        int m = 0;
        for (int s = 1; s < sLv[k] && m < 40; s++) { buf[m++] = L' '; buf[m++] = L' '; }
        for (int ci = 0; sTxt[k][ci] && m < 200; ci++) buf[m++] = sTxt[k][ci];
        buf[m] = 0;
        QDocRowSetText(d, at, buf, m);
        QDocApplyStyOne(d, at, QSTY_TOC);

        int leftW = LayoutRangeW(p, 0, p->len);
        wchar_t pg[16];
        swprintf(pg, 16, L"%d", sPg[k]);
        int pgW = 0;
        for (int ci = 0; pg[ci]; ci++) pgW += LayoutCharWEx(ts->size, ts->bold, ts->italic, ts->face, pg[ci]);
        int fill = (avail - leftW - pgW - 40) / dotW;
        if (fill < 0) fill = 0;
        if (fill > 200) fill = 200;

        for (int ci = 0; ci < fill && m < 400; ci++) buf[m++] = L'·';
        for (int ci = 0; pg[ci] && m < 460; ci++) buf[m++] = pg[ci];
        buf[m] = 0;
        QDocRowSetText(d, at, buf, m);
        QDocApplyStyOne(d, at, QSTY_TOC);
        p->tocSrc = sPar[k];
    }

    d->tocN = n;
    return n;
}

int QDocInsertToc(QDoc *d, int lv, const QLayout *L)
{
    if (lv < 1) lv = 1;
    if (lv > 3) lv = 3;

    if (QDocHasToc(d)) QDocDropToc(d);

    int cur = 0, off = 0;
    if (d->npar < 1) return -1;
    QDocLocate(d, d->pos, &cur, &off);

    int ph = QDocInsPara(d, cur + 1, d->stys[QSTY_TOCH].size);
    QDocRowSetText(d, ph, L"目录", 2);
    QDocApplyStyOne(d, ph, QSTY_TOCH);

    d->tocPar = ph;
    d->tocN = 0;
    d->tocLv = lv;

    return QDocTocUpdate(d, L);
}
