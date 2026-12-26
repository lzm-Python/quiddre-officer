/*
 * qdoc.c - 文档模型与 QROF 读写
 */
#include "qdoc.h"
#include "qstyle.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <wchar.h>

/* ---------- 基础 ---------- */

static wchar_t *WDupN(const wchar_t *s, int n)
{
    wchar_t *p = (wchar_t *)malloc((size_t)(n + 1) * sizeof(wchar_t));
    if (n > 0) memcpy(p, s, (size_t)n * sizeof(wchar_t));
    p[n] = 0;
    return p;
}

static void RunEnsure(QPara *p, int need)
{
    if (need > p->caprun)
    {
        int old = p->caprun;
        p->caprun = need * 2 + 4;
        p->runs = (QRun *)realloc(p->runs, (size_t)p->caprun * sizeof(QRun));
        /* 新扩出来的 run 必须清零：否则 kind / img 是野值，释放时会崩 */
        memset(&p->runs[old], 0, (size_t)(p->caprun - old) * sizeof(QRun));
    }
}

/* 1.2：当前"扩展格式"。size/bold/under 走参数，其余四项从这里取，
   这样 ParaInsertRun 的签名不用变，所有老的调用点都不用改。 */
typedef struct { int italic, vert, face; unsigned int color; } QExtFmt;
static QExtFmt g_ext;

static void RunInitEmpty(QRun *r, int size, int bold, int under)
{
    memset(r, 0, sizeof(*r));
    r->text = WDupN(L"", 0);
    r->len = 0;
    r->cap = 1;
    r->size = size;
    r->bold = bold;
    r->under = under;
    r->italic = g_ext.italic;
    r->vert = g_ext.vert;
    r->face = g_ext.face;
    r->color = g_ext.color;
}

static void ParaInit(QPara *p, int size)
{
    memset(p, 0, sizeof(*p));
    p->align = 0; p->line = 0; p->indent = 0;
    p->sty = 0; p->tocSrc = -1;
    for (int i = 0; i < QTBL_MAXCOL; i++) { p->cspan[i] = 1; p->crspan[i] = 1; p->cborder[i] = 15; }
    RunEnsure(p, 1);
    p->nrun = 1;
    RunInitEmpty(&p->runs[0], size, 0, 0);
}

static void ParaFree(QPara *p)
{
    for (int i = 0; i < p->nrun; i++)
    {
        free(p->runs[i].text);
        free(p->runs[i].img);
    }
    free(p->runs);
    memset(p, 0, sizeof(*p));
}

static unsigned char *BytesDup(const unsigned char *b, int n)
{
    if (!b || n <= 0) return NULL;
    unsigned char *p = (unsigned char *)malloc((size_t)n);
    memcpy(p, b, (size_t)n);
    return p;
}

static void ParaAppendTail(QPara *dst, QPara *src, int from)
{
    int acc = 0, idx = src->nrun;
    for (int i = 0; i < src->nrun; i++)
    {
        if (acc == from) { idx = i; break; }
        acc += src->runs[i].len;
    }
    if (idx > src->nrun) idx = src->nrun;
    for (int i = idx; i < src->nrun; i++)
    {
        RunEnsure(dst, dst->nrun + 1);
        QRun *d = &dst->runs[dst->nrun++];
        *d = src->runs[i];
        d->text = WDupN(src->runs[i].text, src->runs[i].len);
        d->len = src->runs[i].len;
        d->cap = d->len + 1;
        d->img = BytesDup(src->runs[i].img, src->runs[i].imglen);
    }
}

static void ParaRecalcLen(QPara *p)
{
    int n = 0;
    for (int i = 0; i < p->nrun; i++) n += p->runs[i].len;
    p->len = n;
    if (p->nrun == 0)
    {
        RunEnsure(p, 1);
        p->nrun = 1;
        RunInitEmpty(&p->runs[0], 12, 0, 0);
    }
}

/* 在 off 处切开 run 边界 */
static void RunSplit(QPara *p, int off)
{
    int acc = 0;
    for (int i = 0; i < p->nrun; i++)
    {
        QRun *r = &p->runs[i];
        int len = r->len;
        if (off == acc) return;
        if (off < acc + len)
        {
            int cut = off - acc;
            int nl = len - cut;
            wchar_t *nt = WDupN(r->text + cut, nl);
            QRun nr = *r;
            nr.text = nt;
            nr.len = nl;
            nr.cap = nl + 1;

            r->len = cut;
            r->text[cut] = 0;

            RunEnsure(p, p->nrun + 1);
            r = &p->runs[i];
            memmove(&p->runs[i + 2], &p->runs[i + 1], (size_t)(p->nrun - i - 1) * sizeof(QRun));
            p->runs[i + 1] = nr;
            p->nrun++;
            return;
        }
        acc += len;
    }
}

static int RunIndexAt(QPara *p, int off)
{
    int acc = 0;
    for (int i = 0; i < p->nrun; i++)
    {
        if (acc == off) return i;
        acc += p->runs[i].len;
    }
    return p->nrun;
}

static void RunMerge(QPara *p)
{
    for (int i = 0; i + 1 < p->nrun; )
    {
        QRun *a = &p->runs[i], *b = &p->runs[i + 1];
        if (a->kind == 0 && b->kind == 0 &&
            a->size == b->size && a->bold == b->bold && a->under == b->under &&
            a->italic == b->italic && a->vert == b->vert &&
            a->face == b->face && a->color == b->color && a->rev == b->rev)
        {
            int nl = a->len + b->len;
            a->text = (wchar_t *)realloc(a->text, (size_t)(nl + 1) * sizeof(wchar_t));
            memcpy(a->text + a->len, b->text, (size_t)b->len * sizeof(wchar_t));
            a->text[nl] = 0;
            a->len = nl;
            a->cap = nl + 1;
            free(b->text);
            memmove(&p->runs[i + 1], &p->runs[i + 2], (size_t)(p->nrun - i - 2) * sizeof(QRun));
            p->nrun--;
        }
        else i++;
    }
}

/* 表格行专用删除：逐字重建 run，单元格分隔符永远保留 */
static void ParaDeleteKeepCells(QPara *p, int from, int to)
{
    QRun *nr = (QRun *)calloc((size_t)(p->nrun + 2), sizeof(QRun));
    int nn = 0, acc = 0;

    for (int r = 0; r < p->nrun; r++)
    {
        const QRun *rn = &p->runs[r];
        for (int k = 0; k < rn->len; k++)
        {
            int abs = acc + k;
            wchar_t c = rn->text[k];
            if (abs >= from && abs < to && c != QCELL_CH) continue;

            if (rn->kind == 1)
            {
                nr[nn].text = WDupN(&c, 1);
                nr[nn].len = 1; nr[nn].cap = 2;
                nr[nn].size = rn->size; nr[nn].bold = rn->bold; nr[nn].under = rn->under;
                nr[nn].kind = 1;
                nr[nn].img = BytesDup(rn->img, rn->imglen);
                nr[nn].imglen = rn->imglen;
                nr[nn].imgW = rn->imgW; nr[nn].imgH = rn->imgH;
                nn++;
                continue;
            }

            if (nn > 0 && nr[nn - 1].kind == 0 && nr[nn - 1].size == rn->size &&
                nr[nn - 1].bold == rn->bold && nr[nn - 1].under == rn->under)
            {
                QRun *t = &nr[nn - 1];
                if (t->len + 2 > t->cap)
                {
                    t->cap = t->cap * 2 + 8;
                    t->text = (wchar_t *)realloc(t->text, (size_t)t->cap * sizeof(wchar_t));
                }
                t->text[t->len++] = c;
                t->text[t->len] = 0;
            }
            else
            {
                nr[nn].text = WDupN(&c, 1);
                nr[nn].len = 1; nr[nn].cap = 2;
                nr[nn].size = rn->size; nr[nn].bold = rn->bold; nr[nn].under = rn->under;
                nn++;
            }
        }
        acc += rn->len;
    }

    for (int r = 0; r < p->nrun; r++) { free(p->runs[r].text); free(p->runs[r].img); }
    free(p->runs);

    if (nn == 0) { nn = 1; nr[0].text = WDupN(L"", 0); nr[0].cap = 1; nr[0].size = 12; }
    p->runs = nr;
    p->nrun = nn;
    p->caprun = nn;
    ParaRecalcLen(p);
}

static void ParaDeleteRange(QPara *p, int from, int to)
{
    if (from < 0) from = 0;
    if (to > p->len) to = p->len;
    if (from >= to) return;

    if (p->inTable) { ParaDeleteKeepCells(p, from, to); return; }

    RunSplit(p, from);
    RunSplit(p, to);

    int acc = 0, i0 = -1, i1 = -1;
    for (int i = 0; i < p->nrun; i++)
    {
        int s = acc, e = acc + p->runs[i].len;
        if (s >= from && e <= to && p->runs[i].len > 0) { if (i0 < 0) i0 = i; i1 = i; }
        acc = e;
    }
    if (i0 >= 0)
    {
        for (int i = i0; i <= i1; i++) { free(p->runs[i].text); free(p->runs[i].img); }
        memmove(&p->runs[i0], &p->runs[i1 + 1], (size_t)(p->nrun - i1 - 1) * sizeof(QRun));
        p->nrun -= (i1 - i0 + 1);
    }
    ParaRecalcLen(p);
    RunMerge(p);
}

/* 新建 run 时打什么修订标记（0 原文 1 插入） */
static int g_insRev = 0;

static void ParaInsertRun(QPara *p, int idx, const wchar_t *s, int n, int size, int bold, int under)
{
    RunEnsure(p, p->nrun + 1);
    memmove(&p->runs[idx + 1], &p->runs[idx], (size_t)(p->nrun - idx) * sizeof(QRun));
    QRun *r = &p->runs[idx];
    memset(r, 0, sizeof(*r));
    r->text = WDupN(s, n);
    r->len = n;
    r->cap = n + 1;
    r->size = size;
    r->bold = bold;
    r->under = under;
    r->rev = g_insRev;
    r->italic = g_ext.italic;
    r->vert = g_ext.vert;
    r->face = g_ext.face;
    r->color = g_ext.color;
    p->nrun++;
    ParaRecalcLen(p);
}

/* 插入一个图片 run（占一个字符位） */
static void ParaInsertImage(QPara *p, int idx, const unsigned char *bytes, int n,
                            int w, int h, int size)
{
    RunEnsure(p, p->nrun + 1);
    memmove(&p->runs[idx + 1], &p->runs[idx], (size_t)(p->nrun - idx) * sizeof(QRun));
    QRun *r = &p->runs[idx];
    wchar_t ch = QIMG_CH;
    memset(r, 0, sizeof(*r));
    r->text = WDupN(&ch, 1);
    r->len = 1;
    r->cap = 2;
    r->size = size;
    r->kind = 1;
    r->img = BytesDup(bytes, n);
    r->imglen = n;
    r->imgW = w;
    r->imgH = h;
    p->nrun++;
    ParaRecalcLen(p);
}

/* ---------- 生命周期 ---------- */

void QDocInit(QDoc *d)
{
    memset(d, 0, sizeof(*d));
    d->cappar = 8;
    d->paras = (QPara *)malloc(sizeof(QPara) * d->cappar);
    d->npar = 1;
    ParaInit(&d->paras[0], 12);
    d->pos = d->anchor = 0;
    d->curSize = 12; d->curBold = 0; d->curUnder = 0;
    d->pw = PAGE_W; d->ph = PAGE_H;
    d->ml = d->mt = d->mr = d->mb = MARGIN;
    d->tocPar = -1; d->tocN = 0; d->tocLv = 3;
    QDocStylesDefault(d);
}

void QDocFree(QDoc *d)
{
    for (int i = 0; i < d->npar; i++) ParaFree(&d->paras[i]);
    free(d->paras);
    free(d->tbls);
    free(d->cmts);
    memset(d, 0, sizeof(*d));
}

void QDocClear(QDoc *d)
{
    QDocFree(d);
    QDocInit(d);
}

QDoc *QDocClone(const QDoc *d)
{
    QDoc *c = (QDoc *)malloc(sizeof(QDoc));
    memset(c, 0, sizeof(*c));
    c->cappar = d->npar + 4;
    c->paras = (QPara *)malloc(sizeof(QPara) * c->cappar);
    c->npar = d->npar;
    for (int i = 0; i < d->npar; i++)
    {
        QPara *dst = &c->paras[i];
        memset(dst, 0, sizeof(*dst));
        dst->align = d->paras[i].align;
        dst->line = d->paras[i].line;
        dst->indent = d->paras[i].indent;
        dst->inTable = d->paras[i].inTable;
        dst->tbl = d->paras[i].tbl;
        dst->row = d->paras[i].row;
        dst->sb = d->paras[i].sb;
        dst->sa = d->paras[i].sa;
        dst->list = d->paras[i].list;
        dst->sty = d->paras[i].sty;
        dst->tocSrc = d->paras[i].tocSrc;
        memcpy(dst->cspan, d->paras[i].cspan, sizeof(dst->cspan));
        memcpy(dst->crspan, d->paras[i].crspan, sizeof(dst->crspan));
        memcpy(dst->cborder, d->paras[i].cborder, sizeof(dst->cborder));
        RunEnsure(dst, d->paras[i].nrun);
        dst->nrun = d->paras[i].nrun;
        for (int j = 0; j < dst->nrun; j++)
        {
            dst->runs[j] = d->paras[i].runs[j];
            dst->runs[j].text = WDupN(d->paras[i].runs[j].text, d->paras[i].runs[j].len);
            dst->runs[j].cap = dst->runs[j].len + 1;
            dst->runs[j].img = BytesDup(d->paras[i].runs[j].img, d->paras[i].runs[j].imglen);
        }
        dst->len = d->paras[i].len;
    }
    c->pos = d->pos; c->anchor = d->anchor;
    c->curSize = d->curSize; c->curBold = d->curBold; c->curUnder = d->curUnder;
    c->pw = d->pw; c->ph = d->ph;
    c->ml = d->ml; c->mt = d->mt; c->mr = d->mr; c->mb = d->mb;
    memcpy(c->header, d->header, sizeof(c->header));
    memcpy(c->footer, d->footer, sizeof(c->footer));
    memcpy(c->stys, d->stys, sizeof(c->stys));
    c->tocPar = d->tocPar; c->tocN = d->tocN; c->tocLv = d->tocLv;
    c->track = d->track;
    if (d->ncmt > 0)
    {
        c->cacmt = d->ncmt + 4;
        c->cmts = (QCmt *)malloc(sizeof(QCmt) * (size_t)c->cacmt);
        memcpy(c->cmts, d->cmts, sizeof(QCmt) * (size_t)d->ncmt);
        c->ncmt = d->ncmt;
    }
    if (d->ntbl > 0)
    {
        c->tbls = (QTable *)malloc((size_t)d->ntbl * sizeof(QTable));
        memcpy(c->tbls, d->tbls, (size_t)d->ntbl * sizeof(QTable));
        c->ntbl = c->captbl = d->ntbl;
    }
    return c;
}

void QDocCopy(QDoc *dst, const QDoc *src)
{
    for (int i = 0; i < dst->npar; i++) ParaFree(&dst->paras[i]);
    free(dst->paras);
    QDoc *c = QDocClone(src);
    *dst = *c;
    free(c);
}

/* ---------- 位置换算 ---------- */

int QDocParaLen(const QDoc *d, int par)
{
    if (par < 0 || par >= d->npar) return 0;
    return d->paras[par].len;
}

int QDocTotal(const QDoc *d)
{
    int n = 0;
    for (int i = 0; i < d->npar; i++) n += d->paras[i].len + 1;
    return n > 0 ? n - 1 : 0;
}

/* 真实文字数：单元格分隔符、图片占位都不算字数 */
int QDocTextLen(const QDoc *d)
{
    int n = 0;
    for (int i = 0; i < d->npar; i++)
    {
        const QPara *p = &d->paras[i];
        for (int j = 0; j < p->nrun; j++)
        {
            const QRun *r = &p->runs[j];
            if (r->kind != 0) continue;
            for (int k = 0; k < r->len; k++)
            {
                wchar_t c = r->text[k];
                if (c == QCELL_CH || c == QIMG_CH) continue;
                n++;
            }
        }
    }
    return n;
}

void QDocLocate(const QDoc *d, int pos, int *par, int *off)
{
    int acc = 0;
    if (pos < 0) pos = 0;
    for (int i = 0; i < d->npar; i++)
    {
        int len = d->paras[i].len;
        if (pos <= acc + len) { *par = i; *off = pos - acc; return; }
        acc += len + 1;
    }
    *par = d->npar > 0 ? d->npar - 1 : 0;
    *off = d->npar > 0 ? d->paras[d->npar - 1].len : 0;
}

int QDocOffset(const QDoc *d, int par, int off)
{
    int acc = 0;
    if (par > d->npar) par = d->npar;
    for (int i = 0; i < par; i++) acc += d->paras[i].len + 1;
    return acc + off;
}

/* ---------- 整段插入 / 删除（3.1，目录重排用） ---------- */

int QDocInsPara(QDoc *d, int at, int size)
{
    if (at < 0) at = 0;
    if (at > d->npar) at = d->npar;
    if (size < 6 || size > 72) size = 12;

    /* 插入点之后的光标偏移整体后移一个字（段落符） */
    int shift = QDocOffset(d, at, 0);

    if (d->npar + 1 > d->cappar)
    {
        d->cappar = d->cappar * 2 + 4;
        d->paras = (QPara *)realloc(d->paras, (size_t)d->cappar * sizeof(QPara));
    }
    if (at < d->npar)
        memmove(&d->paras[at + 1], &d->paras[at], (size_t)(d->npar - at) * sizeof(QPara));
    d->npar++;
    ParaInit(&d->paras[at], size);

    if (d->pos >= shift) d->pos++;
    if (d->anchor >= shift) d->anchor++;
    if (d->tocPar >= at) d->tocPar++;
    return at;
}

int QDocDelPara(QDoc *d, int at, int n)
{
    if (at < 0 || at >= d->npar || n <= 0) return 0;
    if (at + n > d->npar) n = d->npar - at;

    int from = QDocOffset(d, at, 0);
    int to = QDocOffset(d, at + n, 0);
    int span = to - from;

    for (int i = 0; i < n; i++) ParaFree(&d->paras[at + i]);
    if (at + n < d->npar)
        memmove(&d->paras[at], &d->paras[at + n], (size_t)(d->npar - at - n) * sizeof(QPara));
    d->npar -= n;

    if (d->pos >= to) d->pos -= span;
    else if (d->pos > from) d->pos = from;
    if (d->anchor >= to) d->anchor -= span;
    else if (d->anchor > from) d->anchor = from;

    if (d->tocPar >= at + n) d->tocPar -= n;
    else if (d->tocPar >= at) d->tocPar = -1;
    if (d->npar < 1)   /* 至少留一段，否则光标无处可落 */
    {
        if (d->cappar < 1) { d->cappar = 8; d->paras = (QPara *)malloc(sizeof(QPara) * 8); }
        d->npar = 1;
        ParaInit(&d->paras[0], 12);
    }
    return n;
}

/* ---------- 编辑 ---------- */

void QDocDeleteRange(QDoc *d, int from, int to)
{
    int total = QDocTotal(d);
    if (from < 0) from = 0;
    if (to > total) to = total;
    if (from >= to) return;

    /* 3.2：修订模式 —— 删除只打删除线，不真删；但删自己刚插入的字要真删 */
    if (d->track)
    {
        int p1, o1, p2, o2;
        QDocLocate(d, from, &p1, &o1);
        QDocLocate(d, to, &p2, &o2);
        int hasTable = 0, allIns = 1, anyCh = 0;
        for (int i = p1; i <= p2 && !hasTable; i++)
        {
            QPara *pa = &d->paras[i];
            if (pa->inTable) { hasTable = 1; break; }
            int a = (i == p1) ? o1 : 0, b = (i == p2) ? o2 : pa->len;
            if (a >= b) continue;
            int acc = 0;
            for (int r = 0; r < pa->nrun; r++)
            {
                int s = acc, e = acc + pa->runs[r].len;
                if (e > a && s < b && pa->runs[r].len > 0)
                {
                    anyCh = 1;
                    if (pa->runs[r].rev != 1) allIns = 0;
                }
                acc = e;
            }
        }
        if (!hasTable && anyCh && !allIns)
        {
            QDocSetRevRange(d, from, to, 2);
            d->pos = d->anchor = from;
            return;
        }
    }

    int p1, o1, p2, o2;
    QDocLocate(d, from, &p1, &o1);
    QDocLocate(d, to, &p2, &o2);

    if (p1 == p2)
    {
        ParaDeleteRange(&d->paras[p1], o1, o2);
    }
    else
    {
        int hasTable = 0;
        for (int i = p1; i <= p2; i++)
            if (d->paras[i].inTable) { hasTable = 1; break; }

        if (hasTable)
        {
            /* 范围里有表格行：只清各段里的文字，段落与单元格结构一律不动 */
            for (int i = p1; i <= p2; i++)
            {
                QPara *q = &d->paras[i];
                int s = (i == p1) ? o1 : 0;
                int e = (i == p2) ? o2 : q->len;
                ParaDeleteRange(q, s, e);
            }
            d->pos = d->anchor = from;
            return;
        }

        QPara *a = &d->paras[p1];
        QPara *b = &d->paras[p2];
        ParaDeleteRange(a, o1, a->len);
        ParaAppendTail(a, b, o2);
        ParaRecalcLen(a);
        RunMerge(a);
        for (int i = p1 + 1; i <= p2; i++) ParaFree(&d->paras[i]);
        memmove(&d->paras[p1 + 1], &d->paras[p2 + 1], (size_t)(d->npar - p2 - 1) * sizeof(QPara));
        d->npar -= (p2 - p1);
    }
    d->pos = d->anchor = from;
}

void QDocDeleteSel(QDoc *d)
{
    if (d->pos == d->anchor) return;
    int a = d->pos < d->anchor ? d->pos : d->anchor;
    int b = d->pos < d->anchor ? d->anchor : d->pos;
    QDocDeleteRange(d, a, b);
}

void QDocInsert(QDoc *d, const wchar_t *s, int n, int size, int bold, int under)
{
    g_ext.italic = d->curItalic; g_ext.vert = d->curVert;
    g_ext.face = d->curFace; g_ext.color = d->curColor;
    if (n <= 0) return;
    QDocDeleteSel(d);

    int p, o;
    QDocLocate(d, d->pos, &p, &o);
    QPara *pa = &d->paras[p];
    RunSplit(pa, o);
    int idx = RunIndexAt(pa, o);
    g_insRev = d->track ? 1 : 0;      /* 3.2：修订模式下新输入的文字标为插入 */
    ParaInsertRun(pa, idx, s, n, size, bold, under);
    g_insRev = 0;
    RunMerge(pa);

    d->pos = d->anchor = QDocOffset(d, p, o + n);
}

void QDocAppendChar(QDoc *d, wchar_t c)
{
    QDocInsert(d, &c, 1, d->curSize, d->curBold, d->curUnder);
}

void QDocSplitPara(QDoc *d)
{
    QDocDeleteSel(d);
    int p, o;
    QDocLocate(d, d->pos, &p, &o);
    QPara *pa = &d->paras[p];
    if (pa->inTable) return;   /* 表格行不拆段：回车加行由 QDocTableAddRow 负责 */

    if (d->npar + 1 > d->cappar)
    {
        d->cappar = d->cappar * 2 + 4;
        d->paras = (QPara *)realloc(d->paras, (size_t)d->cappar * sizeof(QPara));
        pa = &d->paras[p];
    }
    memmove(&d->paras[p + 2], &d->paras[p + 1], (size_t)(d->npar - p - 1) * sizeof(QPara));
    d->npar++;

    QPara *np = &d->paras[p + 1];
    memset(np, 0, sizeof(*np));
    np->align = pa->align;
    np->line = pa->line;
    np->indent = pa->indent;
    RunEnsure(np, 1);
    np->nrun = 1;
    RunInitEmpty(&np->runs[0], d->curSize, d->curBold, d->curUnder);

    RunSplit(pa, o);
    int idx = RunIndexAt(pa, o);
    while (idx < pa->nrun)
    {
        QRun mv = pa->runs[idx];
        RunEnsure(np, np->nrun + 1);
        np->runs[np->nrun++] = mv;
        memmove(&pa->runs[idx], &pa->runs[idx + 1], (size_t)(pa->nrun - idx - 1) * sizeof(QRun));
        pa->nrun--;
    }
    ParaRecalcLen(pa);
    ParaRecalcLen(np);

    d->pos = d->anchor = QDocOffset(d, p, o + 1);
}

void QDocSetParaAttr(QDoc *d, int from, int to, int what, int val)
{
    int p1, o1, p2, o2;
    QDocLocate(d, from, &p1, &o1);
    QDocLocate(d, to, &p2, &o2);
    if (to > from && o2 == 0 && p2 > p1) p2--;
    for (int i = p1; i <= p2 && i < d->npar; i++)
    {
        if (what == 0) d->paras[i].align = val;
        else if (what == 1) d->paras[i].line = val;
        else d->paras[i].indent = val;
    }
}

static void SetRunWhat(QRun *r, int what, int val)
{
    if (what == 0) r->size = val;
    else if (what == 1) r->bold = val;
    else if (what == 2) r->under = val;
    else if (what == 3) r->italic = val;
    else if (what == 4) r->vert = val;
    else if (what == 5) r->face = val;
    else if (what == 6) r->color = (unsigned int)val;
}

void QDocSetCharAttr(QDoc *d, int from, int to, int what, int val)
{
    if (to <= from)
    {
        if (what == 0) d->curSize = val;
        else if (what == 1) d->curBold = val;
        else if (what == 2) d->curUnder = val;
        else if (what == 3) d->curItalic = val;
        else if (what == 4) d->curVert = val;
        else if (what == 5) d->curFace = val;
        else if (what == 6) d->curColor = (unsigned int)val;
        return;
    }
    int p1, o1, p2, o2;
    QDocLocate(d, from, &p1, &o1);
    QDocLocate(d, to, &p2, &o2);

    for (int i = p1; i <= p2 && i < d->npar; i++)
    {
        QPara *p = &d->paras[i];
        int st = QDocOffset(d, i, 0);
        int a = from - st; if (a < 0) a = 0;
        int b = to - st;   if (b > p->len) b = p->len;
        if (b <= a)
        {
            if (a == 0 && p->nrun > 0) SetRunWhat(&p->runs[0], what, val);
            continue;
        }
        RunSplit(p, a);
        RunSplit(p, b);
        int acc = 0;
        for (int j = 0; j < p->nrun; j++)
        {
            int s0 = acc, e0 = acc + p->runs[j].len;
            if (s0 >= a && e0 <= b && p->runs[j].len > 0)
                SetRunWhat(&p->runs[j], what, val);
            acc = e0;
        }
        RunMerge(p);
    }
    if (what == 0) d->curSize = val;
    else if (what == 1) d->curBold = val;
    else if (what == 2) d->curUnder = val;
    else if (what == 3) d->curItalic = val;
    else if (what == 4) d->curVert = val;
    else if (what == 5) d->curFace = val;
    else if (what == 6) d->curColor = (unsigned int)val;
}

void QDocSetCharColor(QDoc *d, int from, int to, unsigned int rgb)
{
    QDocSetCharAttr(d, from, to, 6, (int)rgb);
}

void QDocSetCurExt(QDoc *d, int italic, int vert, int face, unsigned int color)
{
    d->curItalic = italic; d->curVert = vert; d->curFace = face; d->curColor = color;
}

static const char *FACE_LATIN[] = { "", "SimSun", "SimHei", "KaiTi", "FangSong",
                                    "Microsoft YaHei", "Arial", "Times New Roman" };
static const wchar_t *FACE_CJK[] = { L"", L"宋体", L"黑体", L"楷体", L"仿宋",
                                     L"微软雅黑", L"Arial", L"Times New Roman" };
#define FACE_N ((int)(sizeof(FACE_LATIN) / sizeof(FACE_LATIN[0])))

const wchar_t *QDocFaceW(int face)
{
    if (face < 0 || face >= FACE_N) face = 0;
    return FACE_CJK[face];
}

const char *QDocFaceName(int face)
{
    if (face < 0 || face >= FACE_N) face = 0;
    return FACE_LATIN[face];
}

static int WcsEqI(const wchar_t *a, const wchar_t *b)
{
    while (*a && *b)
    {
        wchar_t x = *a, y = *b;
        if (x >= L'A' && x <= L'Z') x = (wchar_t)(x - L'A' + L'a');
        if (y >= L'A' && y <= L'Z') y = (wchar_t)(y - L'A' + L'a');
        if (x != y) return 0;
        a++; b++;
    }
    return *a == 0 && *b == 0;
}

int QDocFaceFromName(const wchar_t *name)
{
    if (!name || !name[0]) return 0;
    for (int i = 1; i < FACE_N; i++)
        if (!wcscmp(name, FACE_CJK[i])) return i;
    /* 西文名逐个比 */
    for (int i = 1; i < FACE_N; i++)
    {
        const char *n = FACE_LATIN[i];
        wchar_t wb[64];
        int k = 0;
        for (; n[k] && k < 63; k++) wb[k] = (wchar_t)(unsigned char)n[k];
        wb[k] = 0;
        if (WcsEqI(name, wb)) return i;
    }
    return 0;
}

int QDocCharFmtEx(const QDoc *d, int pos, int *size, int *bold, int *under,
                  int *italic, int *vert, int *face, unsigned int *color)
{
    int p, o;
    QDocLocate(d, pos, &p, &o);
    if (p < 0 || p >= d->npar) return 0;
    const QPara *pa = &d->paras[p];
    int acc = 0, found = -1;
    for (int i = 0; i < pa->nrun; i++)
    {
        int s0 = acc, e0 = acc + pa->runs[i].len;
        if (o > s0 && o <= e0) { found = i; break; }
        if (i == 0 && o <= e0) { found = 0; break; }
        acc = e0;
    }
    if (found < 0) found = pa->nrun - 1;
    if (found < 0) return 0;
    const QRun *r = &pa->runs[found];
    if (size) *size = r->size;
    if (bold) *bold = r->bold;
    if (under) *under = r->under;
    if (italic) *italic = r->italic;
    if (vert) *vert = r->vert;
    if (face) *face = r->face;
    if (color) *color = r->color;
    return 1;
}

int QDocCharFmtAt(const QDoc *d, int pos, int *size, int *bold, int *under)
{
    int p, o;
    QDocLocate(d, pos, &p, &o);
    const QPara *pa = &d->paras[p];
    int acc = 0, found = -1;
    for (int i = 0; i < pa->nrun; i++)
    {
        int s = acc, e = acc + pa->runs[i].len;
        /* 光标落在 run 边界时归属于前一个 run，这样"在加粗字末尾接着打字"仍是加粗 */
        if (o > s && o <= e) { found = i; break; }
        if (i == 0 && o <= e) { found = 0; break; }
        acc = e;
    }
    if (found < 0) found = pa->nrun - 1;
    *size = pa->runs[found].size;
    *bold = pa->runs[found].bold;
    *under = pa->runs[found].under;
    return 1;
}

void QDocSyncCaretFmt(QDoc *d)
{
    int s, b, u;
    if (QDocCharFmtAt(d, d->pos, &s, &b, &u))
    {
        d->curSize = s; d->curBold = b; d->curUnder = u;
    }
}

/* ---------- 图片 ---------- */

static int ReadAll(const wchar_t *path, unsigned char **out, int *outLen)
{
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    DWORD size = GetFileSize(h, NULL), got = 0;
    if (size == 0 || size > 24u * 1024u * 1024u) { CloseHandle(h); return 0; }
    unsigned char *b = (unsigned char *)malloc(size);
    ReadFile(h, b, size, &got, NULL);
    CloseHandle(h);
    if (got != size) { free(b); return 0; }
    *out = b;
    *outLen = (int)got;
    return 1;
}

static unsigned Be32(const unsigned char *p)
{
    return ((unsigned)p[0] << 24) | ((unsigned)p[1] << 16) | ((unsigned)p[2] << 8) | p[3];
}

/* 只读文件头，够插入时定尺寸用 */
static int ProbeBytes(const unsigned char *b, int n, int *w, int *h)
{
    if (n < 26) return 0;

    /* PNG */
    if (b[0] == 0x89 && b[1] == 'P' && b[2] == 'N' && b[3] == 'G')
    {
        *w = (int)Be32(b + 16);
        *h = (int)Be32(b + 20);
        return (*w > 0 && *h > 0);
    }
    /* GIF */
    if (b[0] == 'G' && b[1] == 'I' && b[2] == 'F')
    {
        *w = b[6] | (b[7] << 8);
        *h = b[8] | (b[9] << 8);
        return (*w > 0 && *h > 0);
    }
    /* BMP */
    if (b[0] == 'B' && b[1] == 'M')
    {
        *w = b[18] | (b[19] << 8) | (b[20] << 16) | (b[21] << 24);
        *h = b[22] | (b[23] << 8) | (b[24] << 16) | (b[25] << 24);
        if (*h < 0) *h = -*h;
        return (*w > 0 && *h > 0);
    }
    /* JPEG：扫 SOF 段 */
    if (b[0] == 0xFF && b[1] == 0xD8)
    {
        int i = 2;
        while (i + 9 < n)
        {
            if (b[i] != 0xFF) { i++; continue; }
            unsigned char m = b[i + 1];
            if (m == 0xD8 || m == 0x01 || (m >= 0xD0 && m <= 0xD7)) { i += 2; continue; }
            int seg = (b[i + 2] << 8) | b[i + 3];
            if (seg < 2) return 0;
            if ((m >= 0xC0 && m <= 0xC3) || (m >= 0xC5 && m <= 0xC7) ||
                (m >= 0xC9 && m <= 0xCB) || (m >= 0xCD && m <= 0xCF))
            {
                *h = (b[i + 5] << 8) | b[i + 6];
                *w = (b[i + 7] << 8) | b[i + 8];
                return (*w > 0 && *h > 0);
            }
            i += 2 + seg;
        }
    }
    return 0;
}

int QDocImgProbe(const wchar_t *path, int *w, int *h)
{
    unsigned char *b = NULL;
    int n = 0;
    if (!ReadAll(path, &b, &n)) return 0;
    int ok = ProbeBytes(b, n, w, h);
    free(b);
    return ok;
}

int QDocInsertImage(QDoc *d, const wchar_t *path, int w, int h)
{
    unsigned char *b = NULL;
    int n = 0;
    if (!ReadAll(path, &b, &n)) return 0;
    if (w <= 0 || h <= 0) { free(b); return 0; }

    QDocDeleteSel(d);
    int p, o;
    QDocLocate(d, d->pos, &p, &o);
    QPara *pa = &d->paras[p];
    RunSplit(pa, o);
    int idx = RunIndexAt(pa, o);
    ParaInsertImage(pa, idx, b, n, w, h, d->curSize);
    free(b);
    d->pos = d->anchor = QDocOffset(d, p, o + 1);
    return 1;
}

int QDocInsertImageBytes(QDoc *d, const unsigned char *data, int n, int w, int h)
{
    if (!d || !data || n <= 0 || w <= 0 || h <= 0) return 0;
    QDocDeleteSel(d);
    int p, o;
    QDocLocate(d, d->pos, &p, &o);
    QPara *pa = &d->paras[p];
    RunSplit(pa, o);
    int idx = RunIndexAt(pa, o);
    ParaInsertImage(pa, idx, data, n, w, h, d->curSize);
    d->pos = d->anchor = QDocOffset(d, p, o + 1);
    return 1;
}

/* ---------- 表格模型 ---------- */

int QDocTableOf(const QDoc *d, int par)
{
    if (par < 0 || par >= d->npar) return -1;
    if (!d->paras[par].inTable) return -1;
    if (d->paras[par].tbl < 0 || d->paras[par].tbl >= d->ntbl) return -1;
    return d->paras[par].tbl;
}

int QDocCellCount(const QPara *p)
{
    int n = 1;
    for (int r = 0; r < p->nrun; r++)
        for (int k = 0; k < p->runs[r].len; k++)
            if (p->runs[r].text[k] == QCELL_CH) n++;
    return n;
}

void QDocCellAt(const QPara *p, int off, int *cell)
{
    int c = 0, i = 0;
    for (int r = 0; r < p->nrun; r++)
        for (int k = 0; k < p->runs[r].len; k++, i++)
            if (i < off && p->runs[r].text[k] == QCELL_CH) c++;
    *cell = c;
}

void QDocCellSpan(const QPara *p, int cell, int *s, int *e)
{
    int i = 0, c = 0, start = 0, end = p->len, gotStart = (cell == 0);
    for (int r = 0; r < p->nrun; r++)
        for (int k = 0; k < p->runs[r].len; k++, i++)
        {
            if (p->runs[r].text[k] != QCELL_CH) continue;
            if (c == cell) end = i;
            c++;
            if (c == cell && !gotStart) { start = i + 1; gotStart = 1; }
        }
    if (c < cell) { *s = p->len; *e = p->len; return; }
    *s = start;
    *e = end;
}

int QDocTableEnd(const QDoc *d, int par)
{
    int t = QDocTableOf(d, par);
    if (t < 0) return par;
    int i = par;
    while (i + 1 < d->npar && d->paras[i + 1].inTable && d->paras[i + 1].tbl == t) i++;
    return i;
}

/* 造一个只有分隔符的行段落 */
static void ParaMakeRow(QPara *p, int cols, int size)
{
    memset(p, 0, sizeof(*p));
    p->inTable = 1;
    p->align = 0; p->line = 0; p->indent = 0;
    for (int i = 0; i < QTBL_MAXCOL; i++) { p->cspan[i] = 1; p->crspan[i] = 1; p->cborder[i] = 15; }
    RunEnsure(p, 1);
    p->nrun = 1;
    RunInitEmpty(&p->runs[0], size, 0, 0);
    if (cols > 1)
    {
        wchar_t *t = (wchar_t *)malloc((size_t)cols * sizeof(wchar_t));
        for (int i = 0; i < cols - 1; i++) t[i] = QCELL_CH;
        free(p->runs[0].text);
        p->runs[0].text = t;
        p->runs[0].len = cols - 1;
        p->runs[0].cap = cols;
        t[cols - 1] = 0;
    }
    ParaRecalcLen(p);          /* 分隔符也算长度，否则整篇偏移全乱 */
}

static void ParaGrow(QDoc *d, int need)
{
    if (d->npar + need <= d->cappar) return;
    d->cappar = d->cappar * 2 + need + 4;
    d->paras = (QPara *)realloc(d->paras, (size_t)d->cappar * sizeof(QPara));
}

int QDocInsertTable(QDoc *d, int rows, int cols)
{
    if (rows < 1 || rows > 64 || cols < 1 || cols > QTBL_MAXCOL) return -1;

    QDocDeleteSel(d);
    int p, o;
    QDocLocate(d, d->pos, &p, &o);

    if (d->ntbl + 1 > d->captbl)
    {
        d->captbl = d->captbl * 2 + 4;
        d->tbls = (QTable *)realloc(d->tbls, (size_t)d->captbl * sizeof(QTable));
    }
    int tid = d->ntbl++;
    QTable *tb = &d->tbls[tid];
    memset(tb, 0, sizeof(*tb));
    tb->rows = rows;
    tb->cols = cols;
    tb->hdr = 1;                    /* 默认首行作表头，跨页重复 */
    int each = CONTENT_W / cols, used = 0;
    for (int c = 0; c < cols; c++)
    {
        tb->colw[c] = (c == cols - 1) ? (CONTENT_W - used) : each;
        used += tb->colw[c];
    }

    ParaGrow(d, rows + 1);
    memmove(&d->paras[p + 1 + rows], &d->paras[p + 1], (size_t)(d->npar - p - 1) * sizeof(QPara));
    d->npar += rows;

    for (int r = 0; r < rows; r++)
    {
        QPara *np = &d->paras[p + 1 + r];
        ParaMakeRow(np, cols, d->curSize);
        np->tbl = tid;
        np->row = r;
    }

    /* 表后必须留一个普通段落，方便继续往下写 */
    int after = p + 1 + rows;
    if (after >= d->npar || d->paras[after].inTable)
    {
        ParaGrow(d, 1);
        memmove(&d->paras[after + 1], &d->paras[after], (size_t)(d->npar - after) * sizeof(QPara));
        d->npar++;
        ParaInit(&d->paras[after], d->curSize);
    }

    d->pos = d->anchor = QDocOffset(d, p + 1, 0);
    return tid;
}

int QDocTableAddRow(QDoc *d, int par)
{
    int t = QDocTableOf(d, par);
    if (t < 0) return -1;

    QTable *tb = &d->tbls[t];
    int at = par + 1;                 /* 插在当前行之后，跟 Excel/Word 的直觉一致 */

    ParaGrow(d, 1);
    memmove(&d->paras[at + 1], &d->paras[at], (size_t)(d->npar - at) * sizeof(QPara));
    d->npar++;

    QPara *np = &d->paras[at];
    ParaMakeRow(np, tb->cols, d->curSize);
    np->tbl = t;

    /* 表内行号从表首重排，行数按整表统计（否则新行会被当成表头） */
    int first = par;
    while (first > 0 && d->paras[first - 1].inTable && d->paras[first - 1].tbl == t) first--;
    int r = 0;
    for (int i = first; i < d->npar; i++)
    {
        if (!d->paras[i].inTable || d->paras[i].tbl != t) break;
        d->paras[i].row = r++;
    }
    tb->rows = r;

    d->pos = d->anchor = QDocOffset(d, at, 0);
    return at;
}

/* ---------- 表格增强：合并、边框、表头 ---------- */

/* 把 src 的第 cell 格文字并到 own 的第 ownCell 格末尾（合并时用），格式取 own 的光标格式 */
static void MoveCellText(QPara *own, int ownCell, QPara *src, int cell)
{
    int s = 0, e = 0;
    QDocCellSpan(src, cell, &s, &e);
    if (e <= s) return;

    wchar_t *buf = (wchar_t *)malloc((size_t)(e - s + 2) * sizeof(wchar_t));
    int k = 0, acc = 0;
    for (int r = 0; r < src->nrun; r++)
    {
        const QRun *rn = &src->runs[r];
        for (int i = 0; i < rn->len; i++)
        {
            int abs = acc + i;
            if (abs < s || abs >= e) continue;
            if (rn->text[i] == QCELL_CH || rn->kind == 1) continue;
            buf[k++] = rn->text[i];
        }
        acc += rn->len;
    }

    if (k > 0)
    {
        int os = 0, oe = 0;
        QDocCellSpan(own, ownCell, &os, &oe);
        RunSplit(own, oe);
        int idx = RunIndexAt(own, oe);
        int sz = 12, bd = 0, un = 0;
        int acc2 = 0;
        for (int r = 0; r < own->nrun; r++)
        {
            if (acc2 + own->runs[r].len >= oe) { sz = own->runs[r].size; bd = own->runs[r].bold; un = own->runs[r].under; break; }
            acc2 += own->runs[r].len;
        }
        ParaInsertRun(own, idx, buf, k, sz, bd, un);
        RunMerge(own);
    }
    free(buf);

    ParaDeleteRange(src, s, e);
}

int QDocTableMerge(QDoc *d, int par, int cell, int colspan, int rowspan)
{
    int t = QDocTableOf(d, par);
    if (t < 0) return 0;
    QTable *tb = &d->tbls[t];
    if (cell < 0 || cell >= tb->cols) return 0;
    if (colspan < 1) colspan = 1;
    if (cell + colspan > tb->cols) colspan = tb->cols - cell;

    int endp = QDocTableEnd(d, par);
    int rowsAvail = endp - par + 1;
    if (rowspan < 1) rowspan = 1;
    if (rowspan > rowsAvail) rowspan = rowsAvail;

    QPara *p = &d->paras[par];
    for (int c = cell; c < cell + colspan; c++)
    {
        if (c == cell) continue;
        p->cspan[c] = 1; p->crspan[c] = 1;
        MoveCellText(p, cell, p, c);
    }
    for (int r = par + 1; r < par + rowspan; r++)
    {
        QPara *q = &d->paras[r];
        for (int c = cell; c < cell + colspan; c++)
        {
            int rt = QDocTableOf(d, r);
            if (rt < 0 || rt != t) continue;
            q->cspan[c] = 1; q->crspan[c] = 1;
            MoveCellText(p, cell, q, c);
        }
    }

    p->cspan[cell] = (unsigned char)colspan;
    p->crspan[cell] = (unsigned char)rowspan;
    return 1;
}

int QDocTableBorder(QDoc *d, int par, int cell, int mask, int on)
{
    if (QDocTableOf(d, par) < 0) return 0;
    QPara *p = &d->paras[par];
    if (cell < 0 || cell >= QTBL_MAXCOL) return 0;
    if (on) p->cborder[cell] |= (unsigned char)mask;
    else    p->cborder[cell] &= (unsigned char)~mask;
    return 1;
}

int QDocTableHeader(QDoc *d, int par, int rows)
{
    int t = QDocTableOf(d, par);
    if (t < 0) return 0;
    if (rows < 0) rows = 0;
    if (rows > d->tbls[t].rows) rows = d->tbls[t].rows;
    d->tbls[t].hdr = rows;
    return 1;
}

/* ---------- 页面与段落属性 ---------- */

void QDocPageSetup(QDoc *d, int paper, int ml, int mt, int mr, int mb)
{
    if (paper == 1) { d->pw = 816; d->ph = 1056; }      /* Letter 8.5x11in @96 */
    else            { d->pw = PAGE_W; d->ph = PAGE_H; } /* A4 */
    if (ml < 24) ml = 24; if (mt < 24) mt = 24;
    if (mr < 24) mr = 24; if (mb < 24) mb = 24;
    if (ml + mr > d->pw - 120) { ml = mr = MARGIN; }
    if (mt + mb > d->ph - 120) { mt = mb = MARGIN; }
    d->ml = ml; d->mt = mt; d->mr = mr; d->mb = mb;
}

int QDocSetList(QDoc *d, int from, int to, int kind)
{
    if (from > to) { int t2 = from; from = to; to = t2; }
    int hits = 0;
    for (int i = 0; i < d->npar; i++)
    {
        int ps = QDocOffset(d, i, 0);
        int pe = ps + d->paras[i].len;
        int last = (i == d->npar - 1);
        if (pe < from || (ps > to && !(last && to >= ps))) continue;
        if (d->paras[i].inTable) continue;
        d->paras[i].list = kind;
        hits++;
    }
    return hits;
}

int QDocSetSpacing(QDoc *d, int from, int to, int before, int after)
{
    if (before < 0) before = 0; if (before > 72) before = 72;
    if (after < 0) after = 0;   if (after > 72) after = 72;
    if (from > to) { int t2 = from; from = to; to = t2; }
    int hits = 0;
    for (int i = 0; i < d->npar; i++)
    {
        int ps = QDocOffset(d, i, 0);
        int pe = ps + d->paras[i].len;
        if (pe < from || ps > to) continue;
        if (d->paras[i].inTable) continue;
        d->paras[i].sb = before;
        d->paras[i].sa = after;
        hits++;
    }
    return hits;
}

/* ---------- QROF ---------- */

static void BufPut(char **buf, int *len, int *cap, const char *s, int n)
{
    if (*len + n + 1 > *cap)
    {
        *cap = (*len + n) * 2 + 1024;
        *buf = (char *)realloc(*buf, (size_t)*cap);
    }
    memcpy(*buf + *len, s, (size_t)n);
    *len += n;
    (*buf)[*len] = 0;
}

static void PutUtf8(char **buf, int *len, int *cap, const wchar_t *s, int n)
{
    if (n <= 0) return;
    int bytes = WideCharToMultiByte(CP_UTF8, 0, s, n, NULL, 0, NULL, NULL);
    char *tmp = (char *)malloc((size_t)bytes + 1);
    WideCharToMultiByte(CP_UTF8, 0, s, n, tmp, bytes, NULL, NULL);
    BufPut(buf, len, cap, tmp, bytes);
    free(tmp);
}

static void PutEscaped(char **buf, int *len, int *cap, const wchar_t *s)
{
    for (int i = 0; s[i]; i++)
    {
        if (s[i] == L'\\') BufPut(buf, len, cap, "\\\\", 2);
        else PutUtf8(buf, len, cap, &s[i], 1);
    }
    BufPut(buf, len, cap, "\r\n", 2);
}

static const char B64TAB[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static void PutBase64Chunks(char **buf, int *len, int *cap, const unsigned char *b, int n)
{
    char out[96];
    int col = 0, open = 0;
    for (int i = 0; i < n; i += 3)
    {
        unsigned v = (unsigned)b[i] << 16;
        if (i + 1 < n) v |= (unsigned)b[i + 1] << 8;
        if (i + 2 < n) v |= b[i + 2];

        if (!open) { out[0] = 'D'; out[1] = ' '; col = 2; open = 1; }
        out[col++] = B64TAB[(v >> 18) & 63];
        out[col++] = B64TAB[(v >> 12) & 63];
        out[col++] = (i + 1 < n) ? B64TAB[(v >> 6) & 63] : '=';
        out[col++] = (i + 2 < n) ? B64TAB[v & 63] : '=';

        if (col >= 78)
        {
            out[col++] = '\r'; out[col++] = '\n';
            BufPut(buf, len, cap, out, col);
            col = 0; open = 0;
        }
    }
    if (open) { out[col++] = '\r'; out[col++] = '\n'; BufPut(buf, len, cap, out, col); }
}

static int B64Val(wchar_t c)
{
    if (c >= L'A' && c <= L'Z') return (int)(c - L'A');
    if (c >= L'a' && c <= L'z') return (int)(c - L'a') + 26;
    if (c >= L'0' && c <= L'9') return (int)(c - L'0') + 52;
    if (c == L'+') return 62;
    if (c == L'/') return 63;
    return -1;
}

/* 把若干行拼起来的 base64 解码，返回 malloc 的字节 */
static unsigned char *B64Decode(const wchar_t *s, int n, int *outLen)
{
    unsigned char *out = (unsigned char *)malloc((size_t)(n / 4 * 3 + 8));
    int o = 0, acc = 0, bits = 0;
    for (int i = 0; i < n; i++)
    {
        int v = B64Val(s[i]);
        if (v < 0) continue;
        acc = (acc << 6) | v;
        bits += 6;
        if (bits >= 8)
        {
            bits -= 8;
            out[o++] = (unsigned char)((acc >> bits) & 0xFF);
        }
    }
    *outLen = o;
    return out;
}

int QrofSave(const QDoc *d, const wchar_t *path)
{
    char *buf = NULL;
    int len = 0, cap = 0;
    char line[512];

    const char *head = "QROF 7\r\nfont=\xE5\xAE\x8B\xE4\xBD\x93\r\n";
    BufPut(&buf, &len, &cap, head, (int)strlen(head));
    sprintf(line, "page w=%d h=%d ml=%d mt=%d mr=%d mb=%d\r\n\r\n",
            d->pw, d->ph, d->ml, d->mt, d->mr, d->mb);
    BufPut(&buf, &len, &cap, line, (int)strlen(line));

    /* 3.1：样式表与目录状态 */
    for (int i = 0; i < QSTY_COUNT; i++)
    {
        const QStyle *s = &d->stys[i];
        sprintf(line, "STY %d size=%d b=%d i=%d f=%d al=%d ln=%d ind=%d sb=%d sa=%d c=%06x name=",
                i, s->size, s->bold, s->italic, s->face, s->align, s->line, s->indent, s->sb, s->sa, s->color);
        BufPut(&buf, &len, &cap, line, (int)strlen(line));
        PutUtf8(&buf, &len, &cap, s->name, (int)wcslen(s->name));
        BufPut(&buf, &len, &cap, "\r\n", 2);
    }
    if (d->tocPar >= 0)
    {
        sprintf(line, "TOC par=%d n=%d lv=%d\r\n", d->tocPar, d->tocN, d->tocLv);
        BufPut(&buf, &len, &cap, line, (int)strlen(line));
    }

    /* 3.2：修订开关与批注 */
    if (d->track)
    {
        const char *mk = "MARK track=1\r\n";
        BufPut(&buf, &len, &cap, mk, (int)strlen(mk));
    }
    for (int i = 0; i < d->ncmt; i++)
    {
        const QCmt *c = &d->cmts[i];
        sprintf(line, "CMT par=%d off=%d len=%d solved=%d author=", c->par, c->off, c->len, c->solved);
        BufPut(&buf, &len, &cap, line, (int)strlen(line));
        PutUtf8(&buf, &len, &cap, c->author, (int)wcslen(c->author));
        BufPut(&buf, &len, &cap, " text=", 6);
        {
            int tn = (int)wcslen(c->text);
            wchar_t *esc = (wchar_t *)malloc((size_t)(tn * 2 + 2) * sizeof(wchar_t));
            int k = 0;
            for (int j = 0; j < tn; j++)
            {
                if (c->text[j] == L'\r' || c->text[j] == L'\n') { esc[k++] = L' '; continue; }
                esc[k++] = c->text[j];
            }
            PutUtf8(&buf, &len, &cap, esc, k);
            free(esc);
        }
        BufPut(&buf, &len, &cap, "\r\n", 2);
    }

    if (d->header[0]) { BufPut(&buf, &len, &cap, "HDR ", 4); PutEscaped(&buf, &len, &cap, d->header); }
    if (d->footer[0]) { BufPut(&buf, &len, &cap, "FTR ", 4); PutEscaped(&buf, &len, &cap, d->footer); }

    for (int i = 0; i < d->npar; i++)
    {
        const QPara *p = &d->paras[i];

        /* 表格第一行之前先写表头 */
        if (p->inTable && p->tbl >= 0 && p->tbl < d->ntbl &&
            (i == 0 || !d->paras[i - 1].inTable || d->paras[i - 1].tbl != p->tbl))
        {
            const QTable *tb = &d->tbls[p->tbl];
            int k = sprintf(line, "TB cols=%d cw=", tb->cols);
            for (int c = 0; c < tb->cols && k < 200; c++)
                k += sprintf(line + k, c ? ",%d" : "%d", tb->colw[c]);
            sprintf(line + k, " hdr=%d\r\n", tb->hdr);
            BufPut(&buf, &len, &cap, line, (int)strlen(line));
        }

        int styTail = 0;      /* 3.1：这一行还要补 sty= */
        if (p->inTable)
        {
            int k = sprintf(line, "P align=%d line=%d indent=%d tbl=%d row=%d",
                    p->align + 1, p->line, p->indent, p->tbl, p->row);
            int need = 0;
            for (int c = 0; c < QTBL_MAXCOL; c++)
                if (p->cspan[c] != 1 || p->crspan[c] != 1 || p->cborder[c] != 15) { need = 1; break; }
            if (need)
            {
                k += sprintf(line + k, " cells=");
                for (int c = 0; c < d->tbls[p->tbl].cols && k < 400; c++)
                    k += sprintf(line + k, c ? ",%d/%d/%d" : "%d/%d/%d",
                                p->cspan[c], p->crspan[c], p->cborder[c]);
            }
            if (p->sb) k += sprintf(line + k, " sb=%d", p->sb);
            if (p->sa) k += sprintf(line + k, " sa=%d", p->sa);
            styTail = k;
        }
        else
        {
            int k = sprintf(line, "P align=%d line=%d indent=%d", p->align + 1, p->line, p->indent);
            if (p->sb) k += sprintf(line + k, " sb=%d", p->sb);
            if (p->sa) k += sprintf(line + k, " sa=%d", p->sa);
            if (p->list) k += sprintf(line + k, " list=%d", p->list);
            styTail = k;
        }
        if (p->sty) sprintf(line + styTail, " sty=%d", p->sty);
        strcat(line, "\r\n");
        BufPut(&buf, &len, &cap, line, (int)strlen(line));

        for (int j = 0; j < p->nrun; j++)
        {
            const QRun *r = &p->runs[j];

            if (r->kind == 1)
            {
                sprintf(line, "R img=1 w=%d h=%d\r\n", r->imgW, r->imgH);
                BufPut(&buf, &len, &cap, line, (int)strlen(line));
                if (r->img && r->imglen > 0) PutBase64Chunks(&buf, &len, &cap, r->img, r->imglen);
                BufPut(&buf, &len, &cap, "E\r\n", 3);
                continue;
            }

            {
                int k = sprintf(line, "R b=%d u=%d size=%d", r->bold, r->under, r->size);
                if (r->italic) k += sprintf(line + k, " i=1");
                if (r->vert)   k += sprintf(line + k, " v=%d", r->vert);
                if (r->face)   k += sprintf(line + k, " f=%d", r->face);
                if (r->color)  k += sprintf(line + k, " c=%06x", r->color);
                if (r->rev)    k += sprintf(line + k, " rev=%d", r->rev);
                strcat(line, "\r\n");
            }
            BufPut(&buf, &len, &cap, line, (int)strlen(line));
            BufPut(&buf, &len, &cap, "T ", 2);
            for (int k = 0; k < r->len; k++)
            {
                if (r->text[k] == L'\\') BufPut(&buf, &len, &cap, "\\\\", 2);
                else if (r->text[k] == QCELL_CH) BufPut(&buf, &len, &cap, "\\a", 2);
                else PutUtf8(&buf, &len, &cap, &r->text[k], 1);
            }
            BufPut(&buf, &len, &cap, "\r\n", 2);
        }
    }

    HANDLE h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) { free(buf); return 0; }
    DWORD w = 0;
    BOOL ok = WriteFile(h, buf, (DWORD)len, &w, NULL);
    CloseHandle(h);
    free(buf);
    return ok && (int)w == len;
}

static int ParseInt(const wchar_t *s, const wchar_t *key, int def)
{
    const wchar_t *p = wcsstr(s, key);
    if (!p) return def;
    p += wcslen(key);
    return (int)wcstol(p, NULL, 10);
}

/* 在"本行"范围内找子串：QROF 解析时 p 指向整文件的中间，
   wcsstr 会一路搜到文件尾，把后面行的字段误当成本行的（0.8.0 的隐藏 bug） */
static int LineHas(const wchar_t *p, int n, const wchar_t *key)
{
    int k = (int)wcslen(key);
    for (int i = 0; i + k <= n; i++)
        if (wcsncmp(p + i, key, k) == 0) return 1;
    return 0;
}

/* 在本行范围内取 key 后的整数 */
static int KeyInt(const wchar_t *p, int n, const wchar_t *key, int def)
{
    int k = (int)wcslen(key);
    for (int i = 0; i + k <= n; i++)
        if (wcsncmp(p + i, key, k) == 0) return (int)wcstol(p + i + k, NULL, 10);
    return def;
}

static unsigned int KeyHex(const wchar_t *p, int n, const wchar_t *key, unsigned int def)
{
    int k = (int)wcslen(key);
    for (int i = 0; i + k <= n; i++)
        if (wcsncmp(p + i, key, k) == 0) return (unsigned int)wcstoul(p + i + k, NULL, 16) & 0xFFFFFFu;
    return def;
}

/* 解析 cells=1/1/15,2/1/15,... */
static void ParseCells(const wchar_t *p, int n, QPara *pa)
{
    int i = 0;
    for (; i + 6 <= n; i++) if (wcsncmp(p + i, L"cells=", 6) == 0) break;
    if (i + 6 > n) return;
    i += 6;
    int c = 0;
    while (i < n && c < QTBL_MAXCOL)
    {
        int a = 0, b = 0, d = 15, got = 0;
        while (i < n && p[i] >= L'0' && p[i] <= L'9') { a = a * 10 + (p[i] - L'0'); i++; }
        if (i < n && p[i] == L'/') { i++; got = 1; }
        while (i < n && p[i] >= L'0' && p[i] <= L'9') { b = b * 10 + (p[i] - L'0'); i++; }
        if (i < n && p[i] == L'/') { i++; }
        while (i < n && p[i] >= L'0' && p[i] <= L'9') { d = d * 10 + (p[i] - L'0'); i++; }
        if (!got) break;
        if (a < 1) a = 1; if (a > QTBL_MAXCOL) a = QTBL_MAXCOL;
        if (b < 1) b = 1; if (b > 64) b = 64;
        if (d < 0) d = 0; if (d > 15) d = 15;
        pa->cspan[c] = (unsigned char)a;
        pa->crspan[c] = (unsigned char)b;
        pa->cborder[c] = (unsigned char)d;
        c++;
        while (i < n && p[i] != L',') i++;
        if (i < n && p[i] == L',') i++;
    }
}

int QrofLoad(QDoc *d, const wchar_t *path)
{
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    DWORD size = GetFileSize(h, NULL), got = 0;
    if (size > 32 * 1024 * 1024) { CloseHandle(h); return 0; }
    if (size == 0) { CloseHandle(h); QDocClear(d); return 1; }   /* 0 字节 .qrof 当空白文档 */
    char *raw = (char *)malloc(size + 1);
    ReadFile(h, raw, size, &got, NULL);
    CloseHandle(h);
    raw[got] = 0;

    int off = 0;
    if (got >= 3 && (unsigned char)raw[0] == 0xEF && (unsigned char)raw[1] == 0xBB && (unsigned char)raw[2] == 0xBF) off = 3;

    int wlen = MultiByteToWideChar(CP_UTF8, 0, raw + off, (int)got - off, NULL, 0);
    wchar_t *w = (wchar_t *)malloc((size_t)(wlen + 1) * sizeof(wchar_t));
    MultiByteToWideChar(CP_UTF8, 0, raw + off, (int)got - off, w, wlen);
    w[wlen] = 0;
    free(raw);

    wchar_t *p = w;
    if (wcsncmp(p, L"QROF", 4) != 0)
    {
        if (p[0] == 0xFEFF) p++;
        if (wcsncmp(p, L"QROF", 4) != 0) { free(w); return 0; }
    }

    QDocClear(d);

    int curSize = 12, curBold = 0, curUnder = 0;
    int curItalic = 0, curVert = 0, curFace = 0;
    unsigned int curColor = 0;
    int curRev = 0;              /* 3.2：修订标记 */
    int newPara = 0;
    int curImg = 0, imgW = 0, imgH = 0;

    wchar_t *b64 = NULL;         /* 当前图片的 base64 累积 */
    int b64len = 0, b64cap = 0;

    while (*p)
    {
        wchar_t *e = p;
        while (*e && *e != L'\r' && *e != L'\n') e++;
        int n = (int)(e - p);
        wchar_t *nl = e;
        while (*nl == L'\r' || *nl == L'\n') nl++;

        if (n > 0)
        {
            if (p[0] == L'P' && p[1] == L' ')
            {
                if (newPara)
                {
                    if (d->npar + 1 > d->cappar)
                    {
                        d->cappar = d->cappar * 2 + 4;
                        d->paras = (QPara *)realloc(d->paras, (size_t)d->cappar * sizeof(QPara));
                    }
                    d->npar++;
                    memset(&d->paras[d->npar - 1], 0, sizeof(QPara));
                    for (int ci = 0; ci < QTBL_MAXCOL; ci++)
                    {
                        d->paras[d->npar - 1].cspan[ci] = 1;
                        d->paras[d->npar - 1].crspan[ci] = 1;
                        d->paras[d->npar - 1].cborder[ci] = 15;
                    }
                }
                QPara *pa = &d->paras[d->npar - 1];
                pa->align = ParseInt(p, L"align=", 1) - 1;
                if (pa->align < 0) pa->align = 0;
                if (pa->align > 2) pa->align = 2;
                pa->line = ParseInt(p, L"line=", 0);
                pa->indent = ParseInt(p, L"indent=", 0);
                if (LineHas(p, n, L" sb=")) pa->sb = ParseInt(p, L" sb=", 0);
                if (LineHas(p, n, L" sa=")) pa->sa = ParseInt(p, L" sa=", 0);
                if (LineHas(p, n, L" list=")) pa->list = ParseInt(p, L" list=", 0);
                if (LineHas(p, n, L" sty="))
                {
                    pa->sty = KeyInt(p, n, L" sty=", 0);
                    if (pa->sty < 0) pa->sty = 0;
                    if (pa->sty >= QSTY_COUNT) pa->sty = 0;
                }
                if (LineHas(p, n, L"cells=")) ParseCells(p, n, pa);
                if (LineHas(p, n, L" tbl="))
                {
                    pa->inTable = 1;
                    pa->tbl = ParseInt(p, L"tbl=", 0);
                    pa->row = ParseInt(p, L"row=", 0);
                    if (pa->tbl < 0 || pa->tbl >= d->ntbl) pa->inTable = 0;
                }
                newPara = 1;
            }
            else if (p[0] == L'p' && p[1] == L'a' && p[2] == L'g' && p[3] == L'e' && p[4] == L' ')
            {
                int w = ParseInt(p, L"w=", PAGE_W), h = ParseInt(p, L"h=", PAGE_H);
                if (w >= 400 && w <= 3000) d->pw = w;
                if (h >= 400 && h <= 4000) d->ph = h;
                d->ml = ParseInt(p, L"ml=", MARGIN);
                d->mt = ParseInt(p, L"mt=", MARGIN);
                d->mr = ParseInt(p, L"mr=", MARGIN);
                d->mb = ParseInt(p, L"mb=", MARGIN);
                if (d->ml < 0) d->ml = MARGIN;
                if (d->mt < 0) d->mt = MARGIN;
                if (d->mr < 0) d->mr = MARGIN;
                if (d->mb < 0) d->mb = MARGIN;
            }
            else if (p[0] == L'H' && p[1] == L'D' && p[2] == L'R' && p[3] == L' ')
            {
                wchar_t *t = p + 4;
                int tn = n - 4, k = 0;
                for (int i = 0; i < tn && k < 255; i++)
                {
                    if (t[i] == L'\\' && i + 1 < tn && t[i + 1] == L'\\') { d->header[k++] = L'\\'; i++; }
                    else d->header[k++] = t[i];
                }
                d->header[k] = 0;
            }
            else if (p[0] == L'F' && p[1] == L'T' && p[2] == L'R' && p[3] == L' ')
            {
                wchar_t *t = p + 4;
                int tn = n - 4, k = 0;
                for (int i = 0; i < tn && k < 255; i++)
                {
                    if (t[i] == L'\\' && i + 1 < tn && t[i + 1] == L'\\') { d->footer[k++] = L'\\'; i++; }
                    else d->footer[k++] = t[i];
                }
                d->footer[k] = 0;
            }
            else if (p[0] == L'R' && p[1] == L' ')
            {
                if (LineHas(p, n, L"img=1"))
                {
                    curImg = 1;
                    imgW = ParseInt(p, L"w=", 0);
                    imgH = ParseInt(p, L"h=", 0);
                    b64len = 0;
                }
                else
                {
                    curImg = 0;
                    curBold = ParseInt(p, L"b=", 0);
                    curUnder = ParseInt(p, L"u=", 0);
                    curSize = ParseInt(p, L"size=", 12);
                    if (curSize < 6 || curSize > 72) curSize = 12;
                    curItalic = LineHas(p, n, L" i=") ? ParseInt(p, L" i=", 0) : 0;
                    curVert = LineHas(p, n, L" v=") ? ParseInt(p, L" v=", 0) : 0;
                    curFace = LineHas(p, n, L" f=") ? ParseInt(p, L" f=", 0) : 0;
                    curRev = LineHas(p, n, L" rev=") ? ParseInt(p, L" rev=", 0) : 0;
                    if (curRev < 0 || curRev > 2) curRev = 0;
                    curColor = 0;
                    if (LineHas(p, n, L" c="))
                    {
                        /* c= 后面是 16 进制 */
                        const wchar_t *cp = p;
                        for (int ci = 0; ci + 3 <= n; ci++)
                            if (wcsncmp(p + ci, L" c=", 3) == 0) { cp = p + ci + 3; break; }
                        curColor = (unsigned int)wcstoul(cp, NULL, 16) & 0xFFFFFFu;
                    }
                    if (curVert < -1) curVert = -1;
                    if (curVert > 1) curVert = 1;
                    if (curFace < 0 || curFace > 7) curFace = 0;
                }
            }
            else if (curImg && p[0] == L'D' && p[1] == L' ')
            {
                int add = n - 2;
                if (b64len + add + 1 > b64cap)
                {
                    b64cap = (b64len + add) * 2 + 256;
                    b64 = (wchar_t *)realloc(b64, (size_t)b64cap * sizeof(wchar_t));
                }
                memcpy(b64 + b64len, p + 2, (size_t)add * sizeof(wchar_t));
                b64len += add;
            }
            else if (curImg && p[0] == L'E' && n == 1)
            {
                int blen = 0;
                unsigned char *bytes = B64Decode(b64 ? b64 : L"", b64len, &blen);
                if (bytes && blen > 0 && imgW > 0 && imgH > 0)
                {
                    QPara *pa = &d->paras[d->npar - 1];
                    if (pa->nrun == 1 && pa->runs[0].len == 0) { free(pa->runs[0].text); pa->nrun = 0; }
                    ParaInsertImage(pa, pa->nrun, bytes, blen, imgW, imgH, curSize);
                }
                free(bytes);
                curImg = 0;
                b64len = 0;
            }
            else if (p[0] == L'S' && p[1] == L'T' && p[2] == L'Y' && p[3] == L' ')
            {
                int idx = (int)wcstol(p + 4, NULL, 10);
                if (idx >= 0 && idx < QSTY_COUNT)
                {
                    QStyle *st = &d->stys[idx];
                    st->size = KeyInt(p, n, L" size=", 12);
                    if (st->size < 6 || st->size > 72) st->size = 12;
                    st->bold = KeyInt(p, n, L" b=", 0);
                    st->italic = KeyInt(p, n, L" i=", 0);
                    st->face = KeyInt(p, n, L" f=", 0);
                    if (st->face < 0 || st->face > 7) st->face = 0;
                    st->align = KeyInt(p, n, L" al=", 0);
                    if (st->align < 0 || st->align > 2) st->align = 0;
                    st->line = KeyInt(p, n, L" ln=", 0);
                    st->indent = KeyInt(p, n, L" ind=", 0);
                    st->sb = KeyInt(p, n, L" sb=", 0);
                    st->sa = KeyInt(p, n, L" sa=", 0);
                    st->color = KeyHex(p, n, L" c=", 0);
                    /* name= 之后到行尾 */
                    int k = 0, a = -1;
                    for (int ci = 0; ci + 5 <= n; ci++)
                        if (wcsncmp(p + ci, L"name=", 5) == 0) { a = ci + 5; break; }
                    if (a >= 0)
                        for (int ci = a; ci < n && k < 15; ci++) st->name[k++] = p[ci];
                    st->name[k] = 0;
                }
            }
            else if (p[0] == L'T' && p[1] == L'O' && p[2] == L'C' && p[3] == L' ')
            {
                int par = KeyInt(p, n, L" par=", -1);
                int cnt = KeyInt(p, n, L" n=", 0);
                int lv = KeyInt(p, n, L" lv=", 3);
                if (par >= 0 && cnt >= 0 && par < 200000)
                {
                    d->tocPar = par;
                    d->tocN = cnt;
                    d->tocLv = (lv < 1) ? 1 : (lv > 3 ? 3 : lv);
                }
            }
            else if (p[0] == L'M' && p[1] == L'A' && p[2] == L'R' && p[3] == L'K' && p[4] == L' ')
            {
                d->track = KeyInt(p, n, L" track=", 0) ? 1 : 0;
            }
            else if (p[0] == L'C' && p[1] == L'M' && p[2] == L'T' && p[3] == L' ')
            {
                int par = KeyInt(p, n, L" par=", -1);
                int off = KeyInt(p, n, L" off=", 0);
                int clen = KeyInt(p, n, L" len=", 0);
                int solved = KeyInt(p, n, L" solved=", 0);
                if (par >= 0 && par < 200000)
                {
                    if (d->ncmt + 1 > d->cacmt)
                    {
                        d->cacmt = d->cacmt * 2 + 4;
                        d->cmts = (QCmt *)realloc(d->cmts, (size_t)d->cacmt * sizeof(QCmt));
                    }
                    QCmt *c = &d->cmts[d->ncmt];
                    memset(c, 0, sizeof(*c));
                    c->par = par;
                    c->off = (off < 0) ? 0 : off;
                    c->len = (clen < 0) ? 0 : clen;
                    c->solved = solved ? 1 : 0;
                    int k = 0;
                    for (int ci = 0; ci + 7 <= n && k < 23; ci++)
                    {
                        if (wcsncmp(p + ci, L"author=", 7) == 0)
                        {
                            int a2 = ci + 7;
                            while (a2 < n && p[a2] != L' ' && k < 23) c->author[k++] = p[a2++];
                            break;
                        }
                    }
                    c->author[k] = 0;
                    k = 0;
                    for (int ci = 0; ci + 6 <= n; ci++)
                    {
                        if (wcsncmp(p + ci, L" text=", 6) == 0)
                        {
                            int a2 = ci + 6;
                            for (; a2 < n && k < 511; a2++) c->text[k++] = p[a2];
                            break;
                        }
                    }
                    c->text[k] = 0;
                    d->ncmt++;
                }
            }
            else if (p[0] == L'T' && p[1] == L'B' && p[2] == L' ')
            {
                int cols = ParseInt(p, L"cols=", 1);
                if (cols < 1) cols = 1;
                if (cols > QTBL_MAXCOL) cols = QTBL_MAXCOL;

                if (d->ntbl + 1 > d->captbl)
                {
                    d->captbl = d->captbl * 2 + 4;
                    d->tbls = (QTable *)realloc(d->tbls, (size_t)d->captbl * sizeof(QTable));
                }
                QTable *tb = &d->tbls[d->ntbl++];
                memset(tb, 0, sizeof(*tb));
                tb->cols = cols;
                tb->rows = 0;
                tb->hdr = LineHas(p, n, L" hdr=") ? ParseInt(p, L" hdr=", 1) : 0;

                wchar_t *cw = NULL;
                for (int ci = 0; ci + 3 <= n; ci++) if (wcsncmp(p + ci, L"cw=", 3) == 0) { cw = p + ci; break; }
                int each = CONTENT_W / cols, used = 0;
                for (int c = 0; c < cols; c++)
                {
                    int v = each;
                    if (cw)
                    {
                        while (*cw && (*cw < L'0' || *cw > L'9')) cw++;
                        if (*cw) v = (int)wcstol(cw, &cw, 10);
                    }
                    if (v < 20) v = 20;
                    tb->colw[c] = v;
                    used += v;
                }
                /* 列宽合计不足/超出都按比例收一遍，保证等于版心宽 */
                if (used != CONTENT_W && used > 0)
                {
                    int acc = 0;
                    for (int c = 0; c < cols; c++)
                    {
                        tb->colw[c] = (c == cols - 1) ? (CONTENT_W - acc)
                                                      : (int)((long long)tb->colw[c] * CONTENT_W / used);
                        acc += tb->colw[c];
                    }
                }
            }
            else if (p[0] == L'T' && p[1] == L' ')
            {
                wchar_t *t = p + 2;
                int tn = n - 2;
                wchar_t *txt = (wchar_t *)malloc((size_t)(tn + 1) * sizeof(wchar_t));
                int k = 0;
                for (int i = 0; i < tn; i++)
                {
                    if (t[i] == L'\\' && i + 1 < tn)
                    {
                        wchar_t c2 = t[i + 1];
                        if (c2 == L'a' || c2 == L'A') { txt[k++] = QCELL_CH; i++; }
                        else { txt[k++] = c2; i++; }
                    }
                    else txt[k++] = t[i];
                }
                txt[k] = 0;
                QPara *pa = &d->paras[d->npar - 1];
                if (pa->nrun == 1 && pa->runs[0].len == 0) { free(pa->runs[0].text); pa->nrun = 0; }
                g_ext.italic = curItalic; g_ext.vert = curVert;
                g_ext.face = curFace; g_ext.color = curColor;
                g_insRev = curRev;
                ParaInsertRun(pa, pa->nrun, txt, k, curSize, curBold, curUnder);
                g_insRev = 0;
                RunMerge(pa);
                free(txt);
            }
        }
        p = nl;
    }

    free(b64);

    for (int i = 0; i < d->npar; i++) if (d->paras[i].nrun == 0) ParaRecalcLen(&d->paras[i]);
    for (int i = 0; i < d->ntbl; i++) d->tbls[i].rows = 0;
    for (int i = 0; i < d->npar; i++)
        if (d->paras[i].inTable && d->paras[i].tbl >= 0 && d->paras[i].tbl < d->ntbl)
            d->tbls[d->paras[i].tbl].rows++;
    d->pos = d->anchor = 0;
    QDocSyncCaretFmt(d);
    free(w);
    return 1;
}

int TxtSave(const QDoc *d, const wchar_t *path)
{
    HANDLE h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;

    int ok = 1;
    for (int i = 0; i < d->npar; i++)
    {
        const QPara *p = &d->paras[i];
        for (int j = 0; j < p->nrun; j++)
        {
            const QRun *r = &p->runs[j];
            if (r->kind != 0) continue;          /* 图片不进纯文本 */
            if (r->len <= 0) continue;
            wchar_t *tmp = WDupN(r->text, r->len);
            for (int k = 0; k < r->len; k++) if (tmp[k] == QCELL_CH) tmp[k] = L'\t';
            int bytes = WideCharToMultiByte(CP_UTF8, 0, tmp, r->len, NULL, 0, NULL, NULL);
            char *u8 = (char *)malloc((size_t)bytes + 1);
            WideCharToMultiByte(CP_UTF8, 0, tmp, r->len, u8, bytes, NULL, NULL);
            free(tmp);
            DWORD w = 0;
            if (!WriteFile(h, u8, (DWORD)bytes, &w, NULL) || (int)w != bytes) ok = 0;
            free(u8);
        }
        DWORD w = 0;
        if (!WriteFile(h, "\r\n", 2, &w, NULL)) ok = 0;
    }
    CloseHandle(h);
    return ok;
}

/* 整行重设文字：s 里用 QCELL_CH 分格。给 DOCX 导入这类"一次造一整行"的场景用 */
int QDocRowSetText(QDoc *d, int par, const wchar_t *s, int n)
{
    if (par < 0 || par >= d->npar) return 0;
    QPara *p = &d->paras[par];
    for (int r = 0; r < p->nrun; r++)
    {
        free(p->runs[r].text);
        free(p->runs[r].img);
        p->runs[r].text = NULL;
        p->runs[r].img = NULL;
        p->runs[r].len = p->runs[r].cap = 0;
    }
    p->nrun = 0;
    RunEnsure(p, 1);
    p->nrun = 1;
    QRun *r = &p->runs[0];
    RunInitEmpty(r, d->curSize, d->curBold, d->curUnder);
    if (n > 0)
    {
        int cap = n + 8;
        r->text = (wchar_t *)malloc(sizeof(wchar_t) * (size_t)cap);
        if (!r->text) { p->nrun = 1; p->len = 0; return 0; }
        memcpy(r->text, s, sizeof(wchar_t) * (size_t)n);
        r->len = n;
        r->cap = cap;
    }
    ParaRecalcLen(p);
    return 1;
}

/* ---------------- 3.2 修订与批注 ---------------- */

int QDocSetRevRange(QDoc *d, int from, int to, int rev)
{
    int total = QDocTotal(d);
    if (from < 0) from = 0;
    if (to > total) to = total;
    if (from >= to) return 0;

    int p1, o1, p2, o2;
    QDocLocate(d, from, &p1, &o1);
    QDocLocate(d, to, &p2, &o2);

    int touched = 0;
    for (int i = p1; i <= p2; i++)
    {
        QPara *pa = &d->paras[i];
        if (pa->inTable) continue;          /* 表格里不做修订标记 */
        int a = (i == p1) ? o1 : 0;
        int b = (i == p2) ? o2 : pa->len;
        if (a >= b) continue;

        RunSplit(pa, a);
        RunSplit(pa, b);
        int acc = 0;
        for (int r = 0; r < pa->nrun; r++)
        {
            QRun *run = &pa->runs[r];
            int s = acc, e = acc + run->len;
            if (s >= a && e <= b && run->len > 0) run->rev = rev;
            acc = e;
        }
        RunMerge(pa);
        touched++;
    }
    return touched;
}

static int ParaApplyRev(QPara *p, int accept)
{
    int n = 0;
    for (int i = 0; i < p->nrun; i++)
    {
        QRun *r = &p->runs[i];
        int drop = accept ? (r->rev == 2) : (r->rev == 1);
        if (drop)
        {
            free(r->text);
            free(r->img);
            continue;
        }
        r->rev = 0;
        if (n != i) p->runs[n] = *r;
        n++;
    }
    p->nrun = n;
    if (p->nrun == 0)
    {
        RunEnsure(p, 1);
        RunInitEmpty(&p->runs[0], 12, 0, 0);
        p->nrun = 1;
    }
    ParaRecalcLen(p);
    RunMerge(p);
    return 1;
}

int QDocRevCount(const QDoc *d)
{
    int n = 0;
    for (int i = 0; i < d->npar; i++)
    {
        const QPara *p = &d->paras[i];
        for (int r = 0; r < p->nrun; r++)
            if (p->runs[r].rev && p->runs[r].kind == 0) n += p->runs[r].len;
    }
    return n;
}

int QDocAcceptAll(QDoc *d)
{
    int n = 0;
    for (int i = 0; i < d->npar; i++)
    {
        QPara *p = &d->paras[i];
        if (p->inTable) continue;
        ParaApplyRev(p, 1);
        n++;
    }
    d->track = 0;
    return n;
}

int QDocRejectAll(QDoc *d)
{
    int n = 0;
    for (int i = 0; i < d->npar; i++)
    {
        QPara *p = &d->paras[i];
        if (p->inTable) continue;
        ParaApplyRev(p, 0);
        n++;
    }
    d->track = 0;
    return n;
}

int QDocCmtAdd(QDoc *d, int par, int off, int len, const wchar_t *author, const wchar_t *text)
{
    if (par < 0 || par >= d->npar) return -1;
    if (off < 0) off = 0;
    if (off > d->paras[par].len) off = d->paras[par].len;
    if (len < 0) len = 0;
    if (off + len > d->paras[par].len) len = d->paras[par].len - off;
    if (len < 0) len = 0;

    if (d->ncmt + 1 > d->cacmt)
    {
        d->cacmt = d->cacmt * 2 + 4;
        d->cmts = (QCmt *)realloc(d->cmts, (size_t)d->cacmt * sizeof(QCmt));
    }
    QCmt *c = &d->cmts[d->ncmt];
    memset(c, 0, sizeof(*c));
    c->par = par;
    c->off = off;
    c->len = len;
    if (author && author[0])
    {
        int k = 0;
        for (; author[k] && k < 23; k++) c->author[k] = author[k];
        c->author[k] = 0;
    }
    else wcscpy(c->author, L"作者");
    if (text)
    {
        int k = 0;
        for (; text[k] && k < 511; k++) c->text[k] = text[k];
        c->text[k] = 0;
    }
    return d->ncmt++;
}

int QDocCmtDel(QDoc *d, int idx)
{
    if (idx < 0 || idx >= d->ncmt) return 0;
    memmove(&d->cmts[idx], &d->cmts[idx + 1], (size_t)(d->ncmt - idx - 1) * sizeof(QCmt));
    d->ncmt--;
    return 1;
}

int QDocCmtAt(const QDoc *d, int par, int off)
{
    for (int i = 0; i < d->ncmt; i++)
    {
        const QCmt *c = &d->cmts[i];
        if (c->par != par) continue;
        if (c->len <= 0) { if (off == c->off) return i; }
        else if (off >= c->off && off < c->off + c->len) return i;
    }
    return -1;
}

void QDocCmtClear(QDoc *d)
{
    d->ncmt = 0;
}
