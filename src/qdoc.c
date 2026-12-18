/*
 * qdoc.c - 文档模型与 QROF 读写
 */
#include "qdoc.h"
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

static void RunInitEmpty(QRun *r, int size, int bold, int under)
{
    memset(r, 0, sizeof(*r));
    r->text = WDupN(L"", 0);
    r->len = 0;
    r->cap = 1;
    r->size = size;
    r->bold = bold;
    r->under = under;
}

static void ParaInit(QPara *p, int size)
{
    memset(p, 0, sizeof(*p));
    p->align = 0; p->line = 0; p->indent = 0;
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
            a->size == b->size && a->bold == b->bold && a->under == b->under)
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

static void ParaDeleteRange(QPara *p, int from, int to)
{
    if (from < 0) from = 0;
    if (to > p->len) to = p->len;
    if (from >= to) return;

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
}

void QDocFree(QDoc *d)
{
    for (int i = 0; i < d->npar; i++) ParaFree(&d->paras[i]);
    free(d->paras);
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
    memcpy(c->header, d->header, sizeof(c->header));
    memcpy(c->footer, d->footer, sizeof(c->footer));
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

/* ---------- 编辑 ---------- */

void QDocDeleteRange(QDoc *d, int from, int to)
{
    int total = QDocTotal(d);
    if (from < 0) from = 0;
    if (to > total) to = total;
    if (from >= to) return;

    int p1, o1, p2, o2;
    QDocLocate(d, from, &p1, &o1);
    QDocLocate(d, to, &p2, &o2);

    if (p1 == p2)
    {
        ParaDeleteRange(&d->paras[p1], o1, o2);
    }
    else
    {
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
    if (n <= 0) return;
    QDocDeleteSel(d);

    int p, o;
    QDocLocate(d, d->pos, &p, &o);
    QPara *pa = &d->paras[p];
    RunSplit(pa, o);
    int idx = RunIndexAt(pa, o);
    ParaInsertRun(pa, idx, s, n, size, bold, under);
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

void QDocSetCharAttr(QDoc *d, int from, int to, int what, int val)
{
    if (to <= from)
    {
        if (what == 0) d->curSize = val;
        else if (what == 1) d->curBold = val;
        else d->curUnder = val;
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
            if (a == 0 && p->nrun > 0)
            {
                if (what == 0) p->runs[0].size = val;
                else if (what == 1) p->runs[0].bold = val;
                else p->runs[0].under = val;
            }
            continue;
        }
        RunSplit(p, a);
        RunSplit(p, b);
        int acc = 0;
        for (int j = 0; j < p->nrun; j++)
        {
            int s0 = acc, e0 = acc + p->runs[j].len;
            if (s0 >= a && e0 <= b && p->runs[j].len > 0)
            {
                if (what == 0) p->runs[j].size = val;
                else if (what == 1) p->runs[j].bold = val;
                else p->runs[j].under = val;
            }
            acc = e0;
        }
        RunMerge(p);
    }
    d->curSize = (what == 0) ? val : d->curSize;
    d->curBold = (what == 1) ? val : d->curBold;
    d->curUnder = (what == 2) ? val : d->curUnder;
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
    char line[256];

    const char *head = "QROF 2\r\nfont=\xE5\xAE\x8B\xE4\xBD\x93\r\n\r\n";
    BufPut(&buf, &len, &cap, head, (int)strlen(head));

    if (d->header[0]) { BufPut(&buf, &len, &cap, "HDR ", 4); PutEscaped(&buf, &len, &cap, d->header); }
    if (d->footer[0]) { BufPut(&buf, &len, &cap, "FTR ", 4); PutEscaped(&buf, &len, &cap, d->footer); }

    for (int i = 0; i < d->npar; i++)
    {
        const QPara *p = &d->paras[i];
        sprintf(line, "P align=%d line=%d indent=%d\r\n", p->align + 1, p->line, p->indent);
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

            sprintf(line, "R b=%d u=%d size=%d\r\n", r->bold, r->under, r->size);
            BufPut(&buf, &len, &cap, line, (int)strlen(line));
            BufPut(&buf, &len, &cap, "T ", 2);
            for (int k = 0; k < r->len; k++)
            {
                if (r->text[k] == L'\\') BufPut(&buf, &len, &cap, "\\\\", 2);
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

int QrofLoad(QDoc *d, const wchar_t *path)
{
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    DWORD size = GetFileSize(h, NULL), got = 0;
    if (size == 0 || size > 32 * 1024 * 1024) { CloseHandle(h); return 0; }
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
                }
                QPara *pa = &d->paras[d->npar - 1];
                pa->align = ParseInt(p, L"align=", 1) - 1;
                if (pa->align < 0) pa->align = 0;
                if (pa->align > 2) pa->align = 2;
                pa->line = ParseInt(p, L"line=", 0);
                pa->indent = ParseInt(p, L"indent=", 0);
                newPara = 1;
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
                if (wcsstr(p, L"img=1"))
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
            else if (p[0] == L'T' && p[1] == L' ')
            {
                wchar_t *t = p + 2;
                int tn = n - 2;
                wchar_t *txt = (wchar_t *)malloc((size_t)(tn + 1) * sizeof(wchar_t));
                int k = 0;
                for (int i = 0; i < tn; i++)
                {
                    if (t[i] == L'\\' && i + 1 < tn && t[i + 1] == L'\\') { txt[k++] = L'\\'; i++; }
                    else txt[k++] = t[i];
                }
                txt[k] = 0;
                QPara *pa = &d->paras[d->npar - 1];
                if (pa->nrun == 1 && pa->runs[0].len == 0) { free(pa->runs[0].text); pa->nrun = 0; }
                ParaInsertRun(pa, pa->nrun, txt, k, curSize, curBold, curUnder);
                RunMerge(pa);
                free(txt);
            }
        }
        p = nl;
    }

    free(b64);

    for (int i = 0; i < d->npar; i++) if (d->paras[i].nrun == 0) ParaRecalcLen(&d->paras[i]);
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
            int bytes = WideCharToMultiByte(CP_UTF8, 0, r->text, r->len, NULL, 0, NULL, NULL);
            char *u8 = (char *)malloc((size_t)bytes + 1);
            WideCharToMultiByte(CP_UTF8, 0, r->text, r->len, u8, bytes, NULL, NULL);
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
