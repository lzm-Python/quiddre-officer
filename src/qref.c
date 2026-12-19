/*
 * qref.c - Qref 纯表格模型与 .qref 读写
 * 只用标准 C：内存里是 wchar_t，落盘是 UTF-8 文本。Windows 用 _wfopen，Linux 用 fopen。
 */
#include "qref.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------- 小工具 ---------- */

static wchar_t *WcsDupN(const wchar_t *s, int n)
{
    wchar_t *p = (wchar_t *)malloc(((size_t)n + 1) * sizeof(wchar_t));
    if (!p) return NULL;
    if (n > 0 && s) memcpy(p, s, (size_t)n * sizeof(wchar_t));
    p[n] = 0;
    return p;
}

static int CellReserve(QRefCellT *c, int need)
{
    if (c->cap >= need + 1) return 1;
    int cap = c->cap ? c->cap : 32;
    while (cap < need + 1) cap *= 2;
    wchar_t *p = (wchar_t *)realloc(c->t, (size_t)cap * sizeof(wchar_t));
    if (!p) return 0;
    c->t = p;
    c->cap = cap;
    return 1;
}

static QRefCellT *CellAt(QRef *s, int r, int c)
{
    if (r < 0 || r >= s->rows || c < 0 || c >= s->cols) return NULL;
    return &s->c[(size_t)r * s->cols + c];
}

static const QRefCellT *CellAtC(const QRef *s, int r, int c)
{
    if (r < 0 || r >= s->rows || c < 0 || c >= s->cols) return NULL;
    return &s->c[(size_t)r * s->cols + c];
}

static void AllocGrid(QRef *s, int rows, int cols)
{
    s->rows = rows;
    s->cols = cols;
    s->c = (QRefCellT *)calloc((size_t)rows * cols, sizeof(QRefCellT));
    for (int i = 0; i < cols && i < QREF_MAXCOL; i++) s->cw[i] = QREF_DEFCOLW;
}

/* ---------- 生命周期 ---------- */

void QRefInit(QRef *s)
{
    memset(s, 0, sizeof(*s));
    AllocGrid(s, 24, 8);
}

void QRefFree(QRef *s)
{
    if (!s->c) return;
    for (int i = 0; i < s->rows * s->cols; i++) free(s->c[i].t);
    free(s->c);
    memset(s, 0, sizeof(*s));
}

void QRefReset(QRef *s, int rows, int cols)
{
    int keepw[QREF_MAXCOL];
    memcpy(keepw, s->cw, sizeof(keepw));
    if (s->c)
    {
        for (int i = 0; i < s->rows * s->cols; i++) free(s->c[i].t);
        free(s->c);
    }
    s->c = NULL;
    if (rows < 1) rows = 1;
    if (cols < 1) cols = 1;
    if (cols > QREF_MAXCOL) cols = QREF_MAXCOL;
    memset(s->cw, 0, sizeof(s->cw));
    AllocGrid(s, rows, cols);
    for (int i = 0; i < cols; i++) s->cw[i] = keepw[i] ? keepw[i] : QREF_DEFCOLW;
    s->cr = s->cc = s->ce = 0;
    s->dirty = 0;
}

/* ---------- 格子 ---------- */

const wchar_t *QRefCell(const QRef *s, int r, int c)
{
    const QRefCellT *x = CellAtC(s, r, c);
    return (x && x->t) ? x->t : L"";
}

int QRefCellLen(const QRef *s, int r, int c)
{
    const QRefCellT *x = CellAtC(s, r, c);
    return x ? x->len : 0;
}

void QRefSetCell(QRef *s, int r, int c, const wchar_t *t)
{
    QRefCellT *x = CellAt(s, r, c);
    if (!x) return;
    int n = t ? (int)wcslen(t) : 0;
    if (!CellReserve(x, n)) return;
    if (n) memcpy(x->t, t, (size_t)n * sizeof(wchar_t));
    x->t[n] = 0;
    x->len = n;
}

void QRefInsert(QRef *s, int r, int c, int at, const wchar_t *t, int n)
{
    QRefCellT *x = CellAt(s, r, c);
    if (!x || n <= 0) return;
    if (at < 0) at = 0;
    if (at > x->len) at = x->len;
    if (!CellReserve(x, x->len + n)) return;
    memmove(x->t + at + n, x->t + at, (size_t)(x->len - at + 1) * sizeof(wchar_t));
    memcpy(x->t + at, t, (size_t)n * sizeof(wchar_t));
    x->len += n;
    s->dirty = 1;
}

void QRefErase(QRef *s, int r, int c, int at, int n)
{
    QRefCellT *x = CellAt(s, r, c);
    if (!x || n <= 0) return;
    if (at < 0 || at >= x->len) return;
    if (at + n > x->len) n = x->len - at;
    memmove(x->t + at, x->t + at + n, (size_t)(x->len - at - n + 1) * sizeof(wchar_t));
    x->len -= n;
    s->dirty = 1;
}

/* ---------- 结构 ---------- */

int QRefAddRow(QRef *s, int at)
{
    if (s->rows >= 20000) return -1;
    if (at < 0) at = 0;
    if (at > s->rows - 1) at = s->rows - 1;
    int nr = s->rows + 1, nc = s->cols;
    QRefCellT *g = (QRefCellT *)calloc((size_t)nr * nc, sizeof(QRefCellT));
    if (!g) return -1;
    for (int r = 0; r < nr; r++)
    {
        int src = (r <= at) ? r : r - 1;
        for (int c = 0; c < nc; c++)
        {
            if (r == at + 1) continue;              /* 新行留空 */
            const QRefCellT *o = &s->c[(size_t)src * nc + c];
            QRefCellT *d = &g[(size_t)r * nc + c];
            d->t = o->t; d->len = o->len; d->cap = o->cap;   /* 指针搬家，不复制 */
        }
    }
    free(s->c);
    s->c = g;
    s->rows = nr;
    s->dirty = 1;
    return at + 1;
}

int QRefAddCol(QRef *s, int at)
{
    if (s->cols >= QREF_MAXCOL) return -1;
    if (at < 0) at = 0;
    if (at > s->cols - 1) at = s->cols - 1;
    int nr = s->rows, nc = s->cols + 1;
    QRefCellT *g = (QRefCellT *)calloc((size_t)nr * nc, sizeof(QRefCellT));
    if (!g) return -1;
    for (int r = 0; r < nr; r++)
        for (int c = 0; c < nc; c++)
        {
            if (c == at + 1) continue;
            int src = (c <= at) ? c : c - 1;
            const QRefCellT *o = &s->c[(size_t)r * s->cols + src];
            QRefCellT *d = &g[(size_t)r * nc + c];
            d->t = o->t; d->len = o->len; d->cap = o->cap;
        }
    for (int c = nc - 1; c > at + 1; c--) s->cw[c] = s->cw[c - 1];
    s->cw[at + 1] = QREF_DEFCOLW;
    free(s->c);
    s->c = g;
    s->cols = nc;
    s->dirty = 1;
    return at + 1;
}

int QRefDelRow(QRef *s, int at)
{
    if (s->rows <= 1 || at < 0 || at >= s->rows) return -1;
    int nr = s->rows - 1, nc = s->cols;
    for (int c = 0; c < nc; c++) free(s->c[(size_t)at * nc + c].t);
    QRefCellT *g = (QRefCellT *)calloc((size_t)nr * nc, sizeof(QRefCellT));
    if (!g) return -1;
    for (int r = 0; r < nr; r++)
    {
        int src = (r < at) ? r : r + 1;
        for (int c = 0; c < nc; c++)
        {
            const QRefCellT *o = &s->c[(size_t)src * nc + c];
            QRefCellT *d = &g[(size_t)r * nc + c];
            d->t = o->t; d->len = o->len; d->cap = o->cap;
        }
    }
    free(s->c);
    s->c = g;
    s->rows = nr;
    if (s->cr >= s->rows) s->cr = s->rows - 1;
    if (s->ce > QRefCellLen(s, s->cr, s->cc)) s->ce = QRefCellLen(s, s->cr, s->cc);
    s->dirty = 1;
    return 0;
}

int QRefDelCol(QRef *s, int at)
{
    if (s->cols <= 1 || at < 0 || at >= s->cols) return -1;
    if (s->cols > QREF_MAXCOL) return -1;
    int nr = s->rows, nc = s->cols - 1;
    for (int r = 0; r < nr; r++) free(s->c[(size_t)r * s->cols + at].t);
    QRefCellT *g = (QRefCellT *)calloc((size_t)nr * nc, sizeof(QRefCellT));
    if (!g) return -1;
    for (int r = 0; r < nr; r++)
        for (int c = 0; c < nc; c++)
        {
            int src = (c < at) ? c : c + 1;
            const QRefCellT *o = &s->c[(size_t)r * s->cols + src];
            QRefCellT *d = &g[(size_t)r * nc + c];
            d->t = o->t; d->len = o->len; d->cap = o->cap;
        }
    for (int c = at; c < nc; c++) s->cw[c] = s->cw[c + 1];
    s->cw[nc] = QREF_DEFCOLW;
    free(s->c);
    s->c = g;
    s->cols = nc;
    if (s->cc >= s->cols) s->cc = s->cols - 1;
    if (s->ce > QRefCellLen(s, s->cr, s->cc)) s->ce = QRefCellLen(s, s->cr, s->cc);
    s->dirty = 1;
    return 0;
}

void QRefClearAll(QRef *s)
{
    for (int i = 0; i < s->rows * s->cols; i++) QRefSetCell(s, i / s->cols, i % s->cols, L"");
    s->dirty = 1;
}

/* ---------- UTF-8 ---------- */

static int Utf8Put(char *out, int o, unsigned int cp)
{
    if (cp < 0x80) { out[o++] = (char)cp; }
    else if (cp < 0x800)
    {
        out[o++] = (char)(0xC0 | (cp >> 6));
        out[o++] = (char)(0x80 | (cp & 0x3F));
    }
    else if (cp < 0x10000)
    {
        out[o++] = (char)(0xE0 | (cp >> 12));
        out[o++] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[o++] = (char)(0x80 | (cp & 0x3F));
    }
    else
    {
        out[o++] = (char)(0xF0 | (cp >> 18));
        out[o++] = (char)(0x80 | ((cp >> 12) & 0x3F));
        out[o++] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[o++] = (char)(0x80 | (cp & 0x3F));
    }
    return o;
}

/* 读一个 UTF-8 字符，返回消耗字节数，*cp 给码位 */
static int Utf8Get(const char *s, int len, int i, unsigned int *cp)
{
    unsigned char a = (unsigned char)s[i];
    if (a < 0x80) { *cp = a; return 1; }
    int n = 2;
    unsigned int v = a & 0x1F;
    if ((a & 0xF0) == 0xE0) { n = 3; v = a & 0x0F; }
    else if ((a & 0xF8) == 0xF0) { n = 4; v = a & 0x07; }
    if (i + n > len) { *cp = 0xFFFD; return len - i > 0 ? len - i : 1; }
    for (int k = 1; k < n; k++) v = (v << 6) | ((unsigned char)s[i + k] & 0x3F);
    *cp = v;
    return n;
}

/* ---------- 文本缓冲 ---------- */

typedef struct { char *p; int len, cap; } QBuf;

static void BufAdd(QBuf *b, const char *s, int n)
{
    if (b->len + n + 1 > b->cap)
    {
        int cap = b->cap ? b->cap : 4096;
        while (cap < b->len + n + 1) cap *= 2;
        char *p = (char *)realloc(b->p, (size_t)cap);
        if (!p) return;
        b->p = p;
        b->cap = cap;
    }
    memcpy(b->p + b->len, s, (size_t)n);
    b->len += n;
    b->p[b->len] = 0;
}

static void BufStr(QBuf *b, const char *s) { BufAdd(b, s, (int)strlen(s)); }

/* 转义：\ → \\，制表 → \t，回车 → \r，换行 → \n */
static void BufCell(QBuf *b, const wchar_t *t, int len)
{
    char tmp[8];
    for (int i = 0; i < len; i++)
    {
        wchar_t c = t[i];
        if (c == L'\\') BufStr(b, "\\\\");
        else if (c == L'\t') BufStr(b, "\\t");
        else if (c == L'\r') BufStr(b, "\\r");
        else if (c == L'\n') BufStr(b, "\\n");
        else
        {
            int o = Utf8Put(tmp, 0, (unsigned int)c);
            BufAdd(b, tmp, o);
        }
    }
}

static void Unescape(const char *s, int n, wchar_t **out, int *outLen)
{
    wchar_t *w = (wchar_t *)malloc(((size_t)n + 1) * sizeof(wchar_t));
    int k = 0;
    if (!w) { *out = NULL; *outLen = 0; return; }
    for (int i = 0; i < n;)
    {
        if (s[i] == '\\' && i + 1 < n)
        {
            char e = s[i + 1];
            if (e == '\\') { w[k++] = L'\\'; i += 2; continue; }
            if (e == 't')  { w[k++] = L'\t'; i += 2; continue; }
            if (e == 'r')  { w[k++] = L'\r'; i += 2; continue; }
            if (e == 'n')  { w[k++] = L'\n'; i += 2; continue; }
        }
        unsigned int cp = 0;
        int used = Utf8Get(s, n, i, &cp);
        w[k++] = (wchar_t)cp;
        i += used;
    }
    w[k] = 0;
    *out = w;
    *outLen = k;
}

/* ---------- 文件 ---------- */

#ifdef _WIN32
static FILE *Qfopen(const wchar_t *p, const wchar_t *m) { return _wfopen(p, m); }
#else
static FILE *Qfopen(const char *p, const char *m) { return fopen(p, m); }
#endif

static char *ReadAll(const QREF_PATH *path, int *outLen)
{
#ifdef _WIN32
    FILE *f = Qfopen(path, L"rb");
#else
    FILE *f = Qfopen(path, "rb");
#endif
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n < 0) { fclose(f); return NULL; }
    char *b = (char *)malloc((size_t)n + 1);
    if (!b) { fclose(f); return NULL; }
    size_t got = fread(b, 1, (size_t)n, f);
    fclose(f);
    b[got] = 0;
    *outLen = (int)got;
    return b;
}

int QRefSave(const QRef *s, const QREF_PATH *path)
{
    QBuf b;
    memset(&b, 0, sizeof(b));
    char line[128];

    BufStr(&b, "QREF 1\r\n");
    sprintf(line, "rows=%d cols=%d\r\n", s->rows, s->cols);
    BufStr(&b, line);

    BufStr(&b, "widths=");
    for (int c = 0; c < s->cols; c++)
    {
        sprintf(line, c ? ",%d" : "%d", s->cw[c]);
        BufStr(&b, line);
    }
    BufStr(&b, "\r\n\r\n");

    for (int r = 0; r < s->rows; r++)
    {
        for (int c = 0; c < s->cols; c++)
        {
            const QRefCellT *x = &s->c[(size_t)r * s->cols + c];
            if (c) BufStr(&b, "\t");
            if (x->t && x->len) BufCell(&b, x->t, x->len);
        }
        BufStr(&b, "\r\n");
    }

#ifdef _WIN32
    FILE *f = Qfopen(path, L"wb");
#else
    FILE *f = Qfopen(path, "wb");
#endif
    int ok = 0;
    if (f)
    {
        if (b.len > 0) ok = (fwrite(b.p, 1, (size_t)b.len, f) == (size_t)b.len);
        else ok = 1;
        fclose(f);
    }
    free(b.p);
    return ok;
}

int QRefLoad(QRef *s, const QREF_PATH *path)
{
    int len = 0;
    char *raw = ReadAll(path, &len);
    if (!raw) return 0;

    int off = 0;
    if (len >= 3 && (unsigned char)raw[0] == 0xEF && (unsigned char)raw[1] == 0xBB &&
        (unsigned char)raw[2] == 0xBF) off = 3;     /* 去掉 BOM */

    /* 第一行必须是 QREF */
    if (len - off < 4 || strncmp(raw + off, "QREF", 4) != 0) { free(raw); return 0; }

    int rows = 0, cols = 0, widths[QREF_MAXCOL];
    for (int i = 0; i < QREF_MAXCOL; i++) widths[i] = 0;

    /* 逐行扫头部，直到空行 */
    int i = off;
    while (i < len)
    {
        int e = i;
        while (e < len && raw[e] != '\n' && raw[e] != '\r') e++;
        int n = e - i;
        if (n == 0) { i = e + 1; while (i < len && (raw[i] == '\n' || raw[i] == '\r')) i++; break; }
        if (strncmp(raw + i, "rows=", 5) == 0 && n > 5)
        {
            rows = atoi(raw + i + 5);
            char *p = (char *)memchr(raw + i, 'c', (size_t)n);
            if (p && strncmp(p, "cols=", 5) == 0) cols = atoi(p + 5);
        }
        else if (strncmp(raw + i, "widths=", 7) == 0)
        {
            const char *p = raw + i + 7, *endp = raw + i + n;
            int c = 0;
            while (p < endp && c < QREF_MAXCOL)
            {
                widths[c++] = atoi(p);
                while (p < endp && *p != ',') p++;
                if (p < endp) p++;
            }
        }
        i = e;
        while (i < len && (raw[i] == '\r' || raw[i] == '\n')) { i++; if (raw[i - 1] == '\n') break; }
    }

    if (rows < 1) rows = 24;
    if (cols < 1) cols = 8;
    if (cols > QREF_MAXCOL) cols = QREF_MAXCOL;

    QRefReset(s, rows, cols);
    for (int c = 0; c < cols; c++) if (widths[c] >= 24) s->cw[c] = widths[c];

    /* 剩下的每行 = 一行格子 */
    int r = 0;
    while (i < len && r < rows)
    {
        int e = i;
        while (e < len && raw[e] != '\r' && raw[e] != '\n') e++;
        int c = 0, p = i;
        while (p <= e && c < cols)
        {
            int q = p;
            while (q < e && raw[q] != '\t') q++;
            wchar_t *w = NULL;
            int wl = 0;
            Unescape(raw + p, q - p, &w, &wl);
            if (w) { QRefSetCell(s, r, c, w); free(w); }
            c++;
            p = q + 1;
        }
        r++;
        i = e;
        while (i < len && (raw[i] == '\r' || raw[i] == '\n')) i++;
    }

    free(raw);
    s->cr = s->cc = s->ce = 0;
    s->dirty = 0;
    return 1;
}

int QRefTxtSave(const QRef *s, const QREF_PATH *path)
{
    QBuf b;
    memset(&b, 0, sizeof(b));
    for (int r = 0; r < s->rows; r++)
    {
        for (int c = 0; c < s->cols; c++)
        {
            const QRefCellT *x = &s->c[(size_t)r * s->cols + c];
            if (c) BufStr(&b, "\t");
            if (x->t && x->len) BufCell(&b, x->t, x->len);
        }
        BufStr(&b, "\r\n");
    }
#ifdef _WIN32
    FILE *f = Qfopen(path, L"wb");
#else
    FILE *f = Qfopen(path, "wb");
#endif
    int ok = 0;
    if (f)
    {
        ok = (b.len == 0) || (fwrite(b.p, 1, (size_t)b.len, f) == (size_t)b.len);
        fclose(f);
    }
    free(b.p);
    return ok;
}
