/*
 * qref.c - Qref 纯表格模型与 .qref 读写
 * 只用标准 C：内存里是 wchar_t，落盘是 UTF-8 文本。Windows 用 _wfopen，Linux 用 fopen。
 */
#include "qref.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------- 小工具 ---------- */

static void MergesAddRow(QRef *s, int at);
static void MergesDelRow(QRef *s, int at);
static void MergesAddCol(QRef *s, int at);
static void MergesDelCol(QRef *s, int at);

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
    free(s->rh);
    s->rh = NULL;
}

/* ---------- 行高 ---------- */

static int RhEnsure(QRef *s)
{
    if (s->rh) return 1;
    if (s->rows <= 0) return 0;
    s->rh = (int *)malloc((size_t)s->rows * sizeof(int));
    if (!s->rh) return 0;
    for (int i = 0; i < s->rows; i++) s->rh[i] = QREF_ROWH;
    return 1;
}

int QRefRowH(const QRef *s, int r)
{
    if (!s || r < 0 || r >= s->rows) return QREF_ROWH;
    if (!s->rh) return QREF_ROWH;
    return s->rh[r] >= QREF_ROWH ? s->rh[r] : QREF_ROWH;
}

void QRefSetRowH(QRef *s, int r, int h)
{
    if (!s || r < 0 || r >= s->rows) return;
    if (h < QREF_ROWH) h = QREF_ROWH;
    if (h > 600) h = 600;
    if (h == QREF_ROWH)
    {
        if (s->rh) s->rh[r] = QREF_ROWH;
        return;
    }
    if (!RhEnsure(s)) return;
    s->rh[r] = h;
    s->dirty = 1;
}

int QRefRowsHeight(const QRef *s)
{
    if (!s) return 0;
    if (!s->rh) return s->rows * QREF_ROWH;
    int t = 0;
    for (int i = 0; i < s->rows; i++) t += (s->rh[i] >= QREF_ROWH ? s->rh[i] : QREF_ROWH);
    return t;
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
    for (int i = 0; i < s->rows * s->cols; i++) { free(s->c[i].t); free(s->c[i].img); }
    free(s->c);
    free(s->rh);
    memset(s, 0, sizeof(*s));
}

void QRefReset(QRef *s, int rows, int cols)
{
    int keepw[QREF_MAXCOL];
    memcpy(keepw, s->cw, sizeof(keepw));
    if (s->c)
    {
        for (int i = 0; i < s->rows * s->cols; i++) { free(s->c[i].t); free(s->c[i].img); }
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
    s->nmg = 0;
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

/* ---------- 格子里的图片 ---------- */

int QRefSetCellImage(QRef *s, int r, int c, const unsigned char *bytes, int len)
{
    QRefCellT *x = CellAt(s, r, c);
    if (!x || !bytes || len <= 0) return 0;
    unsigned char *p = (unsigned char *)malloc((size_t)len);
    if (!p) return 0;
    memcpy(p, bytes, (size_t)len);
    free(x->img);
    x->img = p;
    x->imgLen = len;
    s->dirty = 1;
    return 1;
}

int QRefCellImage(const QRef *s, int r, int c, int *len)
{
    const QRefCellT *x = CellAtC(s, r, c);
    if (!x || !x->img) { if (len) *len = 0; return 0; }
    if (len) *len = x->imgLen;
    return 1;
}

void QRefClearCellImage(QRef *s, int r, int c)
{
    QRefCellT *x = CellAt(s, r, c);
    if (!x) return;
    free(x->img);
    x->img = NULL;
    x->imgLen = 0;
    s->dirty = 1;
}

/* 拿图片字节给界面用（不解码，只给指针） */
const unsigned char *QRefCellImagePtr(const QRef *s, int r, int c, int *len)
{
    const QRefCellT *x = CellAtC(s, r, c);
    if (!x || !x->img) { if (len) *len = 0; return NULL; }
    if (len) *len = x->imgLen;
    return x->img;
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
            *d = *o;   /* 指针搬家，不复制 */
        }
    }
    free(s->c);
    s->c = g;
    s->rows = nr;
    if (s->rh)
    {
        int *h = (int *)malloc((size_t)nr * sizeof(int));
        if (h)
        {
            for (int r = 0; r < nr; r++)
                h[r] = (r == at + 1) ? QREF_ROWH : s->rh[(r <= at) ? r : r - 1];
            free(s->rh);
            s->rh = h;
        }
        else { free(s->rh); s->rh = NULL; }
    }
    MergesAddRow(s, at);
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
            *d = *o;
        }
    for (int c = nc - 1; c > at + 1; c--) s->cw[c] = s->cw[c - 1];
    s->cw[at + 1] = QREF_DEFCOLW;
    free(s->c);
    s->c = g;
    s->cols = nc;
    MergesAddCol(s, at);
    s->dirty = 1;
    return at + 1;
}

int QRefDelRow(QRef *s, int at)
{
    if (s->rows <= 1 || at < 0 || at >= s->rows) return -1;
    int nr = s->rows - 1, nc = s->cols;
    for (int c = 0; c < nc; c++) { free(s->c[(size_t)at * nc + c].t); free(s->c[(size_t)at * nc + c].img); }
    QRefCellT *g = (QRefCellT *)calloc((size_t)nr * nc, sizeof(QRefCellT));
    if (!g) return -1;
    for (int r = 0; r < nr; r++)
    {
        int src = (r < at) ? r : r + 1;
        for (int c = 0; c < nc; c++)
        {
            const QRefCellT *o = &s->c[(size_t)src * nc + c];
            QRefCellT *d = &g[(size_t)r * nc + c];
            *d = *o;
        }
    }
    free(s->c);
    s->c = g;
    s->rows = nr;
    if (s->rh)
    {
        int *h = (int *)malloc((size_t)nr * sizeof(int));
        if (h)
        {
            for (int r = 0; r < nr; r++) h[r] = s->rh[(r < at) ? r : r + 1];
            free(s->rh);
            s->rh = h;
        }
        else { free(s->rh); s->rh = NULL; }
    }
    if (s->cr >= s->rows) s->cr = s->rows - 1;
    if (s->ce > QRefCellLen(s, s->cr, s->cc)) s->ce = QRefCellLen(s, s->cr, s->cc);
    MergesDelRow(s, at);
    s->dirty = 1;
    return 0;
}

int QRefDelCol(QRef *s, int at)
{
    if (s->cols <= 1 || at < 0 || at >= s->cols) return -1;
    if (s->cols > QREF_MAXCOL) return -1;
    int nr = s->rows, nc = s->cols - 1;
    for (int r = 0; r < nr; r++) { free(s->c[(size_t)r * s->cols + at].t); free(s->c[(size_t)r * s->cols + at].img); }
    QRefCellT *g = (QRefCellT *)calloc((size_t)nr * nc, sizeof(QRefCellT));
    if (!g) return -1;
    for (int r = 0; r < nr; r++)
        for (int c = 0; c < nc; c++)
        {
            int src = (c < at) ? c : c + 1;
            const QRefCellT *o = &s->c[(size_t)r * s->cols + src];
            QRefCellT *d = &g[(size_t)r * nc + c];
            *d = *o;
        }
    for (int c = at; c < nc; c++) s->cw[c] = s->cw[c + 1];
    s->cw[nc] = QREF_DEFCOLW;
    free(s->c);
    s->c = g;
    s->cols = nc;
    if (s->cc >= s->cols) s->cc = s->cols - 1;
    if (s->ce > QRefCellLen(s, s->cr, s->cc)) s->ce = QRefCellLen(s, s->cr, s->cc);
    MergesDelCol(s, at);
    s->dirty = 1;
    return 0;
}

void QRefClearAll(QRef *s)
{
    for (int i = 0; i < s->rows * s->cols; i++) QRefSetCell(s, i / s->cols, i % s->cols, L"");
    s->dirty = 1;
}

/* ---------- 合并单元格 ---------- */

int QRefMergeCount(const QRef *s) { return s ? s->nmg : 0; }

int QRefMergeAt(const QRef *s, int r, int c, int *r1, int *c1, int *r2, int *c2)
{
    if (!s) return 0;
    for (int i = 0; i < s->nmg; i++)
    {
        const QRefMerge *m = &s->mg[i];
        if (r >= m->r1 && r <= m->r2 && c >= m->c1 && c <= m->c2)
        {
            if (r1) *r1 = m->r1;
            if (c1) *c1 = m->c1;
            if (r2) *r2 = m->r2;
            if (c2) *c2 = m->c2;
            return 1;
        }
    }
    return 0;
}

void QRefDelMerge(QRef *s, int r, int c)
{
    if (!s) return;
    for (int i = 0; i < s->nmg; i++)
    {
        QRefMerge *m = &s->mg[i];
        if (r >= m->r1 && r <= m->r2 && c >= m->c1 && c <= m->c2)
        {
            memmove(&s->mg[i], &s->mg[i + 1], (size_t)(s->nmg - i - 1) * sizeof(QRefMerge));
            s->nmg--;
            s->dirty = 1;
            return;
        }
    }
}

int QRefAddMerge(QRef *s, int r1, int c1, int r2, int c2)
{
    if (!s) return 0;
    if (r1 > r2) { int t = r1; r1 = r2; r2 = t; }
    if (c1 > c2) { int t = c1; c1 = c2; c2 = t; }
    if (r1 < 0) r1 = 0;
    if (c1 < 0) c1 = 0;
    if (r2 >= s->rows) r2 = s->rows - 1;
    if (c2 >= s->cols) c2 = s->cols - 1;
    if (r1 >= r2 && c1 >= c2) return s->nmg;      /* 单格无需合并 */
    for (int i = 0; i < s->nmg; i++)
        if (s->mg[i].r1 == r1 && s->mg[i].c1 == c1 && s->mg[i].r2 == r2 && s->mg[i].c2 == c2)
            return s->nmg;
    if (s->nmg >= QREF_MAXMERGE) return s->nmg;
    s->mg[s->nmg].r1 = r1;
    s->mg[s->nmg].c1 = c1;
    s->mg[s->nmg].r2 = r2;
    s->mg[s->nmg].c2 = c2;
    s->nmg++;
    s->dirty = 1;
    return s->nmg;
}

/* 增删行列时搬动合并区坐标 */
static void MergesAddRow(QRef *s, int at)
{
    for (int i = 0; i < s->nmg; i++)
    {
        QRefMerge *m = &s->mg[i];
        if (m->r1 > at) m->r1++;
        if (m->r2 >= at) m->r2++;
    }
}
static void MergesDelRow(QRef *s, int at)
{
    int i = 0;
    while (i < s->nmg)
    {
        QRefMerge *m = &s->mg[i];
        if (m->r1 == m->r2)                       /* 单行区的行被删 → 合并作废 */
        {
            if (m->r1 == at) { memmove(&s->mg[i], &s->mg[i + 1], (size_t)(s->nmg - i - 1) * sizeof(QRefMerge)); s->nmg--; continue; }
            i++;
            continue;
        }
        if (m->r1 > at) m->r1--;
        if (m->r2 >= at) m->r2--;
        if (m->r2 <= m->r1) { memmove(&s->mg[i], &s->mg[i + 1], (size_t)(s->nmg - i - 1) * sizeof(QRefMerge)); s->nmg--; continue; }
        i++;
    }
}
static void MergesAddCol(QRef *s, int at)
{
    for (int i = 0; i < s->nmg; i++)
    {
        QRefMerge *m = &s->mg[i];
        if (m->c1 > at) m->c1++;
        if (m->c2 >= at) m->c2++;
    }
}
static void MergesDelCol(QRef *s, int at)
{
    int i = 0;
    while (i < s->nmg)
    {
        QRefMerge *m = &s->mg[i];
        if (m->c1 > at) m->c1--;
        if (m->c2 >= at) m->c2--;
        if (m->c2 <= m->c1) { memmove(&s->mg[i], &s->mg[i + 1], (size_t)(s->nmg - i - 1) * sizeof(QRefMerge)); s->nmg--; continue; }
        i++;
    }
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

/* ---------- base64（格子图片内嵌） ---------- */

static const char B64C[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static void BufB64(QBuf *b, const unsigned char *s, int n)
{
    char q[4];
    int col = 0;
    for (int i = 0; i < n; i += 3)
    {
        int a = s[i];
        int bb = (i + 1 < n) ? s[i + 1] : 0;
        int c = (i + 2 < n) ? s[i + 2] : 0;
        q[0] = B64C[a >> 2];
        q[1] = B64C[((a & 3) << 4) | (bb >> 4)];
        q[2] = (i + 1 < n) ? B64C[((bb & 15) << 2) | (c >> 6)] : '=';
        q[3] = (i + 2 < n) ? B64C[c & 63] : '=';
        BufAdd(b, q, 4);
        col += 4;
        if (col >= 76) { BufStr(b, "\r\n"); col = 0; }
    }
    if (col) BufStr(b, "\r\n");
}

static int B64Val(char c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

static unsigned char *B64Dec(const char *s, int n, int *outLen)
{
    unsigned char *o = (unsigned char *)malloc((size_t)n / 4 * 3 + 8);
    if (!o) { *outLen = 0; return NULL; }
    int k = 0, acc = 0, bits = 0;
    for (int i = 0; i < n; i++)
    {
        int v = B64Val(s[i]);
        if (v < 0) continue;
        acc = (acc << 6) | v;
        bits += 6;
        if (bits >= 8) { bits -= 8; o[k++] = (unsigned char)((acc >> bits) & 0xFF); }
    }
    *outLen = k;
    return o;
}

int QRefSave(const QRef *s, const QREF_PATH *path)
{
    QBuf b;
    memset(&b, 0, sizeof(b));
    char line[128];

    BufStr(&b, "QREF 3\r\n");
    sprintf(line, "rows=%d cols=%d\r\n", s->rows, s->cols);
    BufStr(&b, line);

    BufStr(&b, "widths=");
    for (int c = 0; c < s->cols; c++)
    {
        sprintf(line, c ? ",%d" : "%d", s->cw[c]);
        BufStr(&b, line);
    }
    BufStr(&b, "\r\n");
    /* 行高只在非默认时写，老读者看到没这行就按 24 走 */
    if (s->rh)
    {
        BufStr(&b, "heights=");
        for (int r = 0; r < s->rows; r++)
        {
            sprintf(line, r ? ",%d" : "%d", s->rh[r] >= QREF_ROWH ? s->rh[r] : QREF_ROWH);
            BufStr(&b, line);
        }
        BufStr(&b, "\r\n");
    }
    /* 合并区：MERGE r1,c1,r2,c2（0 基，含端点），写在头部，空行之前 */
    for (int i = 0; i < s->nmg; i++)
    {
        sprintf(line, "MERGE %d,%d,%d,%d\r\n", s->mg[i].r1, s->mg[i].c1, s->mg[i].r2, s->mg[i].c2);
        BufStr(&b, line);
    }
    BufStr(&b, "\r\n");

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

    /* 有图片的格子单独成块放在表格后面，格式：IMG 行,列,字节数 + base64 */
    for (int r = 0; r < s->rows; r++)
    {
        for (int c = 0; c < s->cols; c++)
        {
            const QRefCellT *x = &s->c[(size_t)r * s->cols + c];
            if (!x->img || x->imgLen <= 0) continue;
            sprintf(line, "IMG %d,%d,%d\r\n", r, c, x->imgLen);
            BufStr(&b, line);
            BufB64(&b, x->img, x->imgLen);
        }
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
    int *heights = NULL, nh = 0;
    for (int i = 0; i < QREF_MAXCOL; i++) widths[i] = 0;
    QRefMerge mgT[QREF_MAXMERGE];
    int nmgT = 0;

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
        else if (strncmp(raw + i, "heights=", 8) == 0)
        {
            heights = (int *)malloc(20008 * sizeof(int));
            const char *p = raw + i + 8, *endp = raw + i + n;
            nh = 0;
            while (heights && p < endp && nh < 20000)
            {
                heights[nh++] = atoi(p);
                while (p < endp && *p != ',') p++;
                if (p < endp) p++;
            }
        }
        else if (strncmp(raw + i, "MERGE ", 6) == 0 && n > 6)
        {
            int a = 0, b2 = 0, c2 = 0, d2 = 0;
            if (sscanf(raw + i + 6, "%d,%d,%d,%d", &a, &b2, &c2, &d2) == 4 && nmgT < QREF_MAXMERGE)
            {
                mgT[nmgT].r1 = a; mgT[nmgT].c1 = b2;
                mgT[nmgT].r2 = c2; mgT[nmgT].c2 = d2;
                nmgT++;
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
    for (int i = 0; i < nmgT; i++)
        QRefAddMerge(s, mgT[i].r1, mgT[i].c1, mgT[i].r2, mgT[i].c2);
    if (heights)
    {
        for (int r = 0; r < rows && r < nh; r++)
            if (heights[r] > QREF_ROWH) QRefSetRowH(s, r, heights[r]);
        free(heights);
    }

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

    /* 表格后面可能跟着 IMG 块：IMG 行,列,字节数 然后若干行 base64 */
    while (i < len)
    {
        int e = i;
        while (e < len && raw[e] != '\r' && raw[e] != '\n') e++;
        int n = e - i;
        if (n > 5 && strncmp(raw + i, "IMG ", 4) == 0)
        {
            int ir = 0, ic = 0, ib = 0;
            if (sscanf(raw + i + 4, "%d,%d,%d", &ir, &ic, &ib) == 3 && ib > 0)
            {
                int need = ((ib + 2) / 3) * 4;
                char *txt = (char *)malloc((size_t)need + 1);
                int got = 0;
                i = e;
                while (i < len && raw[i] == '\r') i++;
                if (i < len && raw[i] == '\n') i++;
                while (i < len && got < need)
                {
                    int e2 = i;
                    while (e2 < len && raw[e2] != '\r' && raw[e2] != '\n') e2++;
                    int take = need - got;
                    if (take > e2 - i) take = e2 - i;
                    if (txt && take > 0) { memcpy(txt + got, raw + i, (size_t)take); got += take; }
                    i = e2;
                    if (i < len && raw[i] == '\r') i++;
                    if (i < len && raw[i] == '\n') i++;
                }
                if (txt)
                {
                    int rawLen = 0;
                    unsigned char *px = B64Dec(txt, got, &rawLen);
                    if (px && rawLen > 0) QRefSetCellImage(s, ir, ic, px, rawLen);
                    free(px);
                    free(txt);
                }
                continue;
            }
        }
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
