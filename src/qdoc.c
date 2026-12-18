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
        p->caprun = need * 2 + 4;
        p->runs = (QRun *)realloc(p->runs, (size_t)p->caprun * sizeof(QRun));
    }
}

static void ParaInit(QPara *p, int size)
{
    memset(p, 0, sizeof(*p));
    p->align = 0; p->line = 0; p->indent = 0;
    RunEnsure(p, 1);
    p->nrun = 1;
    p->runs[0].text = WDupN(L"", 0);
    p->runs[0].len = 0;
    p->runs[0].cap = 1;
    p->runs[0].size = size;
    p->runs[0].bold = 0;
    p->runs[0].under = 0;
}

static void ParaFree(QPara *p)
{
    for (int i = 0; i < p->nrun; i++) free(p->runs[i].text);
    free(p->runs);
    memset(p, 0, sizeof(*p));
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
        d->text = WDupN(src->runs[i].text, src->runs[i].len);
        d->len = src->runs[i].len;
        d->cap = d->len + 1;
        d->size = src->runs[i].size;
        d->bold = src->runs[i].bold;
        d->under = src->runs[i].under;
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
        p->runs[0].text = WDupN(L"", 0);
        p->runs[0].len = 0;
        p->runs[0].cap = 1;
        p->runs[0].size = 12;
        p->runs[0].bold = 0;
        p->runs[0].under = 0;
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
        if (a->size == b->size && a->bold == b->bold && a->under == b->under)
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
        for (int i = i0; i <= i1; i++) free(p->runs[i].text);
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
    r->text = WDupN(s, n);
    r->len = n;
    r->cap = n + 1;
    r->size = size;
    r->bold = bold;
    r->under = under;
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
        }
        dst->len = d->paras[i].len;
    }
    c->pos = d->pos; c->anchor = d->anchor;
    c->curSize = d->curSize; c->curBold = d->curBold; c->curUnder = d->curUnder;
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
    np->runs[0].text = WDupN(L"", 0);
    np->runs[0].len = 0;
    np->runs[0].cap = 1;
    np->runs[0].size = d->curSize;
    np->runs[0].bold = d->curBold;
    np->runs[0].under = d->curUnder;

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

int QrofSave(const QDoc *d, const wchar_t *path)
{
    char *buf = NULL;
    int len = 0, cap = 0;
    char line[256];

    const char *head = "QROF 1\r\nfont=\xE5\xAE\x8B\xE4\xBD\x93\r\n\r\n";
    BufPut(&buf, &len, &cap, head, (int)strlen(head));

    for (int i = 0; i < d->npar; i++)
    {
        const QPara *p = &d->paras[i];
        sprintf(line, "P align=%d line=%d indent=%d\r\n", p->align + 1, p->line, p->indent);
        BufPut(&buf, &len, &cap, line, (int)strlen(line));

        for (int j = 0; j < p->nrun; j++)
        {
            const QRun *r = &p->runs[j];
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
            else if (p[0] == L'R' && p[1] == L' ')
            {
                curBold = ParseInt(p, L"b=", 0);
                curUnder = ParseInt(p, L"u=", 0);
                curSize = ParseInt(p, L"size=", 12);
                if (curSize < 6 || curSize > 72) curSize = 12;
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
