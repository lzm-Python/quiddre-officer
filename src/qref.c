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

static void FreeGrid(QRefCellT *c, int n)
{
    if (!c) return;
    for (int i = 0; i < n; i++) { free(c[i].t); free(c[i].f); free(c[i].v); free(c[i].img); }
    free(c);
}

void QRefInit(QRef *s)
{
    memset(s, 0, sizeof(*s));
    s->slots = (QRefSheet *)calloc(QREF_MAXSHEET, sizeof(QRefSheet));
    s->nslots = 1;
    s->cur = 0;
    if (s->slots) wcscpy(s->slots[0].name, L"工作表1");
    AllocGrid(s, 24, 8);
}

void QRefFree(QRef *s)
{
    FreeGrid(s->c, s->rows * s->cols);
    s->c = NULL;
    free(s->rh);
    s->rh = NULL;
    free(s->hid);
    s->hid = NULL;
    free(s->cmts);
    s->cmts = NULL;
    s->ncmt = s->cacmt = 0;
    if (s->slots)
    {
        for (int i = 0; i < s->nslots; i++)
        {
            FreeGrid(s->slots[i].c, s->slots[i].rows * s->slots[i].cols);
            free(s->slots[i].rh);
            free(s->slots[i].hid);
            free(s->slots[i].cmts);
        }
        free(s->slots);
    }
    memset(s, 0, sizeof(*s));
}

void QRefReset(QRef *s, int rows, int cols)
{
    int keepw[QREF_MAXCOL];
    memcpy(keepw, s->cw, sizeof(keepw));
    FreeGrid(s->c, s->rows * s->cols);
    s->c = NULL;
    if (rows < 1) rows = 1;
    if (cols < 1) cols = 1;
    if (cols > QREF_MAXCOL) cols = QREF_MAXCOL;
    memset(s->cw, 0, sizeof(s->cw));
    free(s->hid);
    s->hid = (unsigned char *)calloc((size_t)rows, 1);
    s->frzR = 0;
    s->frzC = 0;
    AllocGrid(s, rows, cols);
    for (int i = 0; i < cols; i++) s->cw[i] = keepw[i] ? keepw[i] : QREF_DEFCOLW;
    s->cr = s->cc = s->ce = 0;
    s->nmg = 0;
    s->dirty = 0;
    free(s->cmts);
    s->cmts = NULL;
    s->ncmt = s->cacmt = 0;
}

/* ---------- 3.2：批注 ---------- */

static QRefCmt *CmtEnsure(QRef *s)
{
    if (s->ncmt < s->cacmt) return &s->cmts[s->ncmt];
    int nc = s->cacmt ? s->cacmt * 2 : 8;
    QRefCmt *p2 = (QRefCmt *)realloc(s->cmts, (size_t)nc * sizeof(QRefCmt));
    if (!p2) return NULL;
    s->cmts = p2;
    s->cacmt = nc;
    return &s->cmts[s->ncmt];
}

int QRefCmtAdd(QRef *s, int r, int c, const wchar_t *author, const wchar_t *text)
{
    if (!s || r < 0 || r >= s->rows || c < 0 || c >= s->cols) return 0;
    if (!text || !text[0]) return 0;
    QRefCmt *t = CmtEnsure(s);
    if (!t) return 0;
    s->ncmt++;
    memset(t, 0, sizeof(*t));
    t->r = r; t->c = c; t->solved = 0;
    if (author) { wcsncpy(t->author, author, 31); t->author[31] = 0; }
    wcsncpy(t->text, text, 511);
    t->text[511] = 0;
    for (wchar_t *q = t->text; *q; q++)
        if (*q == L'\r' || *q == L'\n' || *q == L'\t') *q = L' ';
    s->dirty = 1;
    return s->ncmt;
}

int QRefCmtCountAt(const QRef *s, int r, int c)
{
    if (!s) return 0;
    int n = 0;
    for (int i = 0; i < s->ncmt; i++)
        if (s->cmts[i].r == r && s->cmts[i].c == c) n++;
    return n;
}

int QRefCmtIdxAt(const QRef *s, int r, int c, int k)
{
    if (!s || k < 0) return -1;
    int n = 0;
    for (int i = 0; i < s->ncmt; i++)
        if (s->cmts[i].r == r && s->cmts[i].c == c)
        {
            if (n == k) return i;
            n++;
        }
    return -1;
}

int QRefCmtDelLast(QRef *s, int r, int c)
{
    int n = QRefCmtCountAt(s, r, c);
    if (n <= 0) return 0;
    int i = QRefCmtIdxAt(s, r, c, n - 1);
    if (i < 0) return 0;
    QRefCmtDel(s, i);
    return 1;
}

int QRefCmtCount(const QRef *s) { return s ? s->ncmt : 0; }

const QRefCmt *QRefCmtRef(const QRef *s, int i)
{
    if (!s || i < 0 || i >= s->ncmt) return NULL;
    return &s->cmts[i];
}

int QRefCmtAt(const QRef *s, int r, int c)
{
    if (!s) return -1;
    for (int i = 0; i < s->ncmt; i++)
        if (s->cmts[i].r == r && s->cmts[i].c == c) return i;
    return -1;
}

int QRefCmtDel(QRef *s, int i)
{
    if (!s || i < 0 || i >= s->ncmt) return 0;
    for (int k = i; k + 1 < s->ncmt; k++) s->cmts[k] = s->cmts[k + 1];
    s->ncmt--;
    s->dirty = 1;
    return 1;
}

int QRefCmtSolve(QRef *s, int i)
{
    if (!s || i < 0 || i >= s->ncmt) return 0;
    s->cmts[i].solved = !s->cmts[i].solved;
    s->dirty = 1;
    return s->cmts[i].solved;
}

void QRefCmtClear(QRef *s)
{
    if (!s) return;
    s->ncmt = 0;
    s->dirty = 1;
}

/* ---------- 3.3：表格修订 ---------- */

static QRefCellT *CellAtR(QRef *s, int r, int c)
{
    if (!s || !s->c || r < 0 || r >= s->rows || c < 0 || c >= s->cols) return NULL;
    return &s->c[(size_t)r * s->cols + c];
}

int QRefCellRev(const QRef *s, int r, int c)
{
    if (!s || !s->c || r < 0 || r >= s->rows || c < 0 || c >= s->cols) return 0;
    return s->c[(size_t)r * s->cols + c].rev;
}

/* 3.6：账本要回写「空格上的修订 / 批注」时，先把网格撑够，否则越界直接丢 */
int QRefEnsure(QRef *s, int rows, int cols)
{
    if (!s) return 0;
    if (cols > QREF_MAXCOL) cols = QREF_MAXCOL;
    if (rows < 0) rows = 0;
    if (rows <= s->rows && cols <= s->cols) return 1;
    int nr = rows > s->rows ? rows : s->rows;
    int nc = cols > s->cols ? cols : s->cols;
    if (nr <= 0 || nc <= 0) return 0;
    QRefCellT *n = (QRefCellT *)calloc((size_t)nr * (size_t)nc, sizeof(QRefCellT));
    if (!n) return 0;
    for (int r = 0; r < s->rows; r++)
        for (int k = 0; k < s->cols; k++)
            n[(size_t)r * nc + k] = s->c[(size_t)r * s->cols + k];
    free(s->c);
    s->c = n;
    int oldRows = s->rows, oldCols = s->cols;
    s->rows = nr;
    s->cols = nc;
    for (int k = oldCols; k < nc && k < QREF_MAXCOL; k++) s->cw[k] = QREF_DEFCOLW;
    if (s->rh)
    {
        int *rh = (int *)realloc(s->rh, sizeof(int) * (size_t)nr);
        if (rh) { for (int r = oldRows; r < nr; r++) rh[r] = 0; s->rh = rh; }
    }
    if (s->hid)
    {
        unsigned char *hd = (unsigned char *)realloc(s->hid, (size_t)nr);
        if (hd) { memset(hd + oldRows, 0, (size_t)(nr - oldRows)); s->hid = hd; }
    }
    s->dirty = 1;
    return 1;
}

int QRefRevMark(QRef *s, int r, int c, int kind)
{
    QRefCellT *x = CellAtR(s, r, c);
    if (!x) return 0;
    if (kind < 0) kind = 0;
    if (kind > 2) kind = 2;
    x->rev = (unsigned char)kind;
    s->dirty = 1;
    return 1;
}

int QRefRevCount(const QRef *s)
{
    if (!s || !s->c) return 0;
    int n = 0;
    for (int i = 0; i < s->rows * s->cols; i++)
        if (s->c[i].rev) n++;
    return n;
}

int QRefRevAcceptAll(QRef *s)
{
    int n = 0;
    if (!s || !s->c) return 0;
    for (int r = 0; r < s->rows; r++)
        for (int c = 0; c < s->cols; c++)
        {
            QRefCellT *x = &s->c[(size_t)r * s->cols + c];
            if (!x->rev) continue;
            n++;
            if (x->rev == 2) QRefSetCell(s, r, c, L"");
            x->rev = 0;
        }
    if (n) s->dirty = 1;
    return n;
}

int QRefRevRejectAll(QRef *s)
{
    int n = 0;
    if (!s || !s->c) return 0;
    for (int r = 0; r < s->rows; r++)
        for (int c = 0; c < s->cols; c++)
        {
            QRefCellT *x = &s->c[(size_t)r * s->cols + c];
            if (!x->rev) continue;
            n++;
            if (x->rev == 1) QRefSetCell(s, r, c, L"");
            x->rev = 0;
        }
    if (n) s->dirty = 1;
    return n;
}

void QRefSetTrack(QRef *s, int on)
{
    if (!s) return;
    s->track = on ? 1 : 0;
    s->dirty = 1;
}

int QRefTrack(const QRef *s) { return s ? s->track : 0; }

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

/* 1.2：文本变了以后重认公式（= 开头） */
static void CellSyncF(QRefCellT *x)
{
    int n = x->t ? x->len : 0;
    if (n > 0 && x->t[0] == L'=')
    {
        if (x->fcap < n + 1)
        {
            int cap = x->fcap ? x->fcap : 64;
            while (cap < n + 1) cap *= 2;
            wchar_t *p = (wchar_t *)realloc(x->f, (size_t)cap * sizeof(wchar_t));
            if (p) { x->f = p; x->fcap = cap; }
        }
        if (x->f && x->fcap >= n + 1)
        {
            memcpy(x->f, x->t, (size_t)n * sizeof(wchar_t));
            x->f[n] = 0;
            x->flen = n;
        }
    }
    else x->flen = 0;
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
    CellSyncF(x);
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
    CellSyncF(x);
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
    CellSyncF(x);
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

/* ---------- 1.2：工作表单表快照换入换出 ---------- */

static void SheetPack(QRefSheet *sh, QRef *s)
{
    sh->rows = s->rows; sh->cols = s->cols;
    sh->c = s->c; sh->rh = s->rh;
    memcpy(sh->cw, s->cw, sizeof(sh->cw));
    memcpy(sh->mg, s->mg, sizeof(sh->mg));
    sh->nmg = s->nmg;
    sh->frzR = s->frzR; sh->frzC = s->frzC;
    sh->hid = s->hid;
    sh->cmts = s->cmts; sh->ncmt = s->ncmt; sh->cacmt = s->cacmt;
    sh->track = s->track;
    s->hid = NULL; s->frzR = s->frzC = 0;
    s->cmts = NULL; s->ncmt = s->cacmt = 0;
    s->track = 0;
    s->c = NULL; s->rh = NULL; s->rows = s->cols = 0; s->nmg = 0;
}

static void SheetUnpack(QRef *s, QRefSheet *sh)
{
    s->rows = sh->rows; s->cols = sh->cols;
    s->c = sh->c; s->rh = sh->rh;
    memcpy(s->cw, sh->cw, sizeof(s->cw));
    memcpy(s->mg, sh->mg, sizeof(s->mg));
    s->nmg = sh->nmg;
    s->frzR = sh->frzR; s->frzC = sh->frzC;
    s->hid = sh->hid;
    s->cmts = sh->cmts; s->ncmt = sh->ncmt; s->cacmt = sh->cacmt;
    s->track = sh->track;
    sh->hid = NULL;
    sh->cmts = NULL; sh->ncmt = sh->cacmt = 0;
    sh->track = 0;
    sh->c = NULL; sh->rh = NULL;
}

int QRefSheetCount(const QRef *s) { return s->nslots; }
int QRefSheetCur(const QRef *s) { return s->cur; }

const wchar_t *QRefSheetName(const QRef *s, int i)
{
    if (i < 0 || i >= s->nslots || !s->slots) return L"";
    return s->slots[i].name;
}

void QRefSheetRename(QRef *s, int i, const wchar_t *name)
{
    if (i < 0 || i >= s->nslots || !s->slots || !name) return;
    wcsncpy(s->slots[i].name, name, 31);
    s->slots[i].name[31] = 0;
    s->dirty = 1;
}

int QRefSheetSelect(QRef *s, int i)
{
    if (i < 0 || i >= s->nslots || i == s->cur) return 1;
    SheetPack(&s->slots[s->cur], s);
    SheetUnpack(s, &s->slots[i]);
    s->cur = i;
    s->cr = s->cc = s->ce = 0;
    QRefRecalc(s);
    return 1;
}

int QRefSheetAdd(QRef *s, const wchar_t *name)
{
    if (!s->slots || s->nslots >= QREF_MAXSHEET) return -1;
    SheetPack(&s->slots[s->cur], s);
    memset(&s->slots[s->nslots], 0, sizeof(QRefSheet));
    if (name && name[0]) { wcsncpy(s->slots[s->nslots].name, name, 31); }
    else swprintf(s->slots[s->nslots].name, 32, L"工作表%d", s->nslots + 1);
    s->cur = s->nslots;
    s->nslots++;
    AllocGrid(s, 24, 8);
    free(s->hid);
    s->hid = (unsigned char *)calloc(24, 1);
    free(s->cmts);
    s->cmts = NULL;
    s->ncmt = s->cacmt = 0;
    s->track = 0;
    s->frzR = s->frzC = 0;
    s->nmg = 0;
    s->cr = s->cc = s->ce = 0;
    s->dirty = 1;
    return s->cur;
}

int QRefSheetDel(QRef *s, int i)
{
    if (!s->slots || s->nslots <= 1 || i < 0 || i >= s->nslots) return 0;
    if (i == s->cur)
    {
        int t = (i == 0) ? 1 : 0;
        QRefSheetSelect(s, t);
        if (t > i) t--;
        i = t;
    }
    QRefSheet *sh = &s->slots[i];
    if (sh->c)
    {
        for (int k = 0; k < sh->rows * sh->cols; k++)
        { free(sh->c[k].t); free(sh->c[k].f); free(sh->c[k].v); free(sh->c[k].img); }
        free(sh->c);
    }
    free(sh->rh);
    free(sh->hid);
    free(sh->cmts);
    for (int k = i; k + 1 < s->nslots; k++) s->slots[k] = s->slots[k + 1];
    s->nslots--;
    if (s->cur > i) s->cur--;
    s->dirty = 1;
    return 1;
}

/* ---------- 1.2：公式与数字格式 ---------- */

QRefCellT *QRefCellP(QRef *s, int r, int c)
{
    if (!s->c || r < 0 || r >= s->rows || c < 0 || c >= s->cols) return NULL;
    return &s->c[(size_t)r * s->cols + c];
}

void QRefSetFormula(QRef *s, int r, int c, const wchar_t *expr)
{
    QRefCellT *x = QRefCellP(s, r, c);
    if (!x) return;
    int n = expr ? (int)wcslen(expr) : 0;
    if (x->fcap < n + 1)
    {
        int cap = x->fcap ? x->fcap : 64;
        while (cap < n + 1) cap *= 2;
        wchar_t *p = (wchar_t *)realloc(x->f, (size_t)cap * sizeof(wchar_t));
        if (!p) return;
        x->f = p; x->fcap = cap;
    }
    if (n) memcpy(x->f, expr, (size_t)n * sizeof(wchar_t));
    x->f[n] = 0;
    x->flen = n;
    QRefRecalc(s);
    s->dirty = 1;
}

const wchar_t *QRefFormula(const QRef *s, int r, int c)
{
    if (!s->c || r < 0 || r >= s->rows || c < 0 || c >= s->cols) return L"";
    const QRefCellT *x = &s->c[(size_t)r * s->cols + c];
    return x->f ? x->f : L"";
}

void QRefSetFmt(QRef *s, int r, int c, int fmt)
{
    QRefCellT *x = QRefCellP(s, r, c);
    if (!x) return;
    x->fmt = (unsigned char)fmt;
    QRefRecalc(s);
    s->dirty = 1;
}

int QRefCellFmt(const QRef *s, int r, int c)
{
    if (!s->c || r < 0 || r >= s->rows || c < 0 || c >= s->cols) return 0;
    return s->c[(size_t)r * s->cols + c].fmt;
}

/* ---------- 存储 ---------- */

static void SaveOne(QBuf *b, const wchar_t *name, int rows, int cols, QRefCellT *c,
                    const int *cw, const int *rh, const QRefMerge *mg, int nmg,
                    int frzR, int frzC, const unsigned char *hid, int track,
                    const QRefCmt *cm, int ncm)
{
    char line[512];
    BufStr(b, "SHEET ");
    BufCell(b, name, (int)wcslen(name));
    BufStr(b, "\r\n");
    sprintf(line, "rows=%d cols=%d\r\n", rows, cols);
    BufStr(b, line);
    BufStr(b, "widths=");
    for (int i = 0; i < cols; i++)
    {
        sprintf(line, i ? ",%d" : "%d", cw[i]);
        BufStr(b, line);
    }
    BufStr(b, "\r\n");
    if (rh)
    {
        BufStr(b, "heights=");
        for (int i = 0; i < rows; i++)
        {
            sprintf(line, i ? ",%d" : "%d", rh[i] >= QREF_ROWH ? rh[i] : QREF_ROWH);
            BufStr(b, line);
        }
        BufStr(b, "\r\n");
    }
    for (int i = 0; i < nmg; i++)
    {
        sprintf(line, "MERGE %d,%d,%d,%d\r\n", mg[i].r1, mg[i].c1, mg[i].r2, mg[i].c2);
        BufStr(b, line);
    }
    if (frzR || frzC)
    {
        sprintf(line, "freeze %d %d\r\n", frzR, frzC);
        BufStr(b, line);
    }
    if (hid)
    {
        int any = 0;
        for (int i = 0; i < rows; i++) if (hid[i]) { any = 1; break; }
        if (any)
        {
            BufStr(b, "hide ");
            int first = 1;
            for (int i = 0; i < rows; i++)
            {
                if (!hid[i]) continue;
                sprintf(line, first ? "%d" : ",%d", i);
                BufStr(b, line);
                first = 0;
            }
            BufStr(b, "\r\n");
        }
    }

    /* 3.3：修订开关与格子修订标记 */
    if (track) BufStr(b, "MARK track=1\r\n");
    for (int r = 0; r < rows; r++)
        for (int ci = 0; ci < cols; ci++)
        {
            const QRefCellT *x = &c[(size_t)r * cols + ci];
            if (!x->rev) continue;
            sprintf(line, "REV %d,%d,%d\r\n", r, ci, (int)x->rev);
            BufStr(b, line);
        }

    /* 3.2：批注（3.3 起一格可多条，作者与正文都按 UTF-8 转义） */
    for (int i = 0; i < ncm; i++)
    {
        BufStr(b, "CMT ");
        sprintf(line, "%d,%d,%d\t", cm[i].r, cm[i].c, cm[i].solved);
        BufStr(b, line);
        BufCell(b, cm[i].author, (int)wcslen(cm[i].author));
        BufStr(b, "\t");
        BufCell(b, cm[i].text, (int)wcslen(cm[i].text));
        BufStr(b, "\r\n");
    }
    BufStr(b, "\r\n");

    for (int r = 0; r < rows; r++)
    {
        for (int ci = 0; ci < cols; ci++)
        {
            const QRefCellT *x = &c[(size_t)r * cols + ci];
            if (ci) BufStr(b, "\t");
            if (x->t && x->len) BufCell(b, x->t, x->len);
        }
        BufStr(b, "\r\n");
    }

    /* 数字格式：只写非 0 的 */
    for (int r = 0; r < rows; r++)
        for (int ci = 0; ci < cols; ci++)
        {
            const QRefCellT *x = &c[(size_t)r * cols + ci];
            if (!x->fmt) continue;
            sprintf(line, "FMT %d,%d,%d\r\n", r, ci, (int)x->fmt);
            BufStr(b, line);
        }

    /* 图片 */
    for (int r = 0; r < rows; r++)
        for (int ci = 0; ci < cols; ci++)
        {
            const QRefCellT *x = &c[(size_t)r * cols + ci];
            if (!x->img || x->imgLen <= 0) continue;
            sprintf(line, "IMG %d,%d,%d\r\n", r, ci, x->imgLen);
            BufStr(b, line);
            BufB64(b, x->img, x->imgLen);
        }
}

int QRefSave(const QRef *s, const QREF_PATH *path)
{
    QBuf b;
    memset(&b, 0, sizeof(b));
    BufStr(&b, "QREF 7\r\n");

    for (int i = 0; i < s->nslots; i++)
    {
        if (i == s->cur)
            SaveOne(&b, s->slots[i].name, s->rows, s->cols, s->c, s->cw, s->rh, s->mg, s->nmg,
                    s->frzR, s->frzC, s->hid, s->track, s->cmts, s->ncmt);
        else
            SaveOne(&b, s->slots[i].name, s->slots[i].rows, s->slots[i].cols, s->slots[i].c,
                    s->slots[i].cw, s->slots[i].rh, s->slots[i].mg, s->slots[i].nmg,
                    s->slots[i].frzR, s->slots[i].frzC, s->slots[i].hid, s->slots[i].track,
                    s->slots[i].cmts, s->slots[i].ncmt);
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

static int SkipEol(const char *r, int len, int i)
{
    if (i < len && r[i] == '\r') i++;
    if (i < len && r[i] == '\n') i++;
    else if (i < len && r[i] == '\r') i++;
    return i;
}

/* 解析一个 SHEET 块（从块首到块尾） */
static int LoadBlock(QRef *s, const char *raw, int len)
{
    int rows = 0, cols = 0;
    int widths[QREF_MAXCOL];
    int *heights = NULL, nh = 0;
    for (int i = 0; i < QREF_MAXCOL; i++) widths[i] = 0;
    QRefMerge mgT[QREF_MAXMERGE];
    int nmgT = 0;
    int frzR = 0, frzC = 0;
    int hidT[20000];
    int nhide = 0;
    QRefCmt *cmtT = NULL;
    int ncmtT = 0, cacmtT = 0;
    int trackT = 0;
    int (*revT)[3] = NULL;      /* 3.3：修订标记 r,c,kind */
    int nrevT = 0, carevT = 0;

    int i = 0;
    while (i < len)
    {
        int e = i;
        while (e < len && raw[e] != '\n' && raw[e] != '\r') e++;
        int n = e - i;
        if (n == 0) { i = SkipEol(raw, len, e); break; }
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
        else if (strncmp(raw + i, "freeze ", 7) == 0 && n > 7)
        {
            int a = 0, b2 = 0;
            if (sscanf(raw + i + 7, "%d %d", &a, &b2) >= 1) { frzR = a; frzC = b2; }
        }
        else if (strncmp(raw + i, "MARK ", 5) == 0 && n > 5)
        {
            const char *p = (const char *)memchr(raw + i, '=', (size_t)n);
            if (p) trackT = atoi(p + 1) ? 1 : 0;
        }
        else if (strncmp(raw + i, "REV ", 4) == 0 && n > 4)
        {
            int rr = 0, cc2 = 0, kv = 0;
            if (sscanf(raw + i + 4, "%d,%d,%d", &rr, &cc2, &kv) == 3)
            {
                if (nrevT >= carevT)
                {
                    int nc = carevT ? carevT * 2 : 16;
                    int (*nt)[3] = (int (*)[3])realloc(revT, (size_t)nc * sizeof(int[3]));
                    if (nt) { revT = nt; carevT = nc; }
                }
                if (nrevT < carevT)
                {
                    revT[nrevT][0] = rr; revT[nrevT][1] = cc2; revT[nrevT][2] = kv;
                    nrevT++;
                }
            }
        }
        else if (strncmp(raw + i, "CMT ", 4) == 0 && n > 4)
        {
            int rr = 0, cc2 = 0, sv = 0, used = 0;
            if (sscanf(raw + i + 4, "%d,%d,%d%n", &rr, &cc2, &sv, &used) >= 3)
            {
                const char *p2 = raw + i + 4 + used;
                const char *end2 = raw + i + n;
                if (p2 < end2 && *p2 == '\t') p2++;
                const char *tab = memchr(p2, '\t', (size_t)(end2 - p2));
                wchar_t *wa = NULL, *wt = NULL;
                int wal = 0, wtl = 0;
                if (tab)
                {
                    Unescape(p2, (int)(tab - p2), &wa, &wal);
                    Unescape(tab + 1, (int)(end2 - tab - 1), &wt, &wtl);
                }
                else Unescape(p2, (int)(end2 - p2), &wa, &wal);
                if (wt && wtl > 0 && ncmtT < 512)
                {
                    if (ncmtT >= cacmtT)
                    {
                        int nc = cacmtT ? cacmtT * 2 : 8;
                        QRefCmt *nt = (QRefCmt *)realloc(cmtT, (size_t)nc * sizeof(QRefCmt));
                        if (nt) { cmtT = nt; cacmtT = nc; }
                    }
                    if (ncmtT < cacmtT)
                    {
                        QRefCmt *t2 = &cmtT[ncmtT++];
                        memset(t2, 0, sizeof(*t2));
                        t2->r = rr; t2->c = cc2; t2->solved = sv;
                        if (wa) { wcsncpy(t2->author, wa, 31); t2->author[31] = 0; }
                        wcsncpy(t2->text, wt, 511);
                    }
                }
                free(wa); free(wt);
            }
        }
        else if (strncmp(raw + i, "hide ", 5) == 0 && n > 5)
        {
            const char *p = raw + i + 5, *endp = raw + i + n;
            while (p < endp && nhide < 20000)
            {
                hidT[nhide++] = atoi(p);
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
        i = SkipEol(raw, len, e);
    }

    if (rows < 1) rows = 24;
    if (cols < 1) cols = 8;
    if (cols > QREF_MAXCOL) cols = QREF_MAXCOL;

    QRefReset(s, rows, cols);
    for (int c = 0; c < cols; c++) if (widths[c] >= 24) s->cw[c] = widths[c];
    for (int k = 0; k < nmgT; k++)
        QRefAddMerge(s, mgT[k].r1, mgT[k].c1, mgT[k].r2, mgT[k].c2);
    if (heights)
    {
        for (int r = 0; r < rows && r < nh; r++)
            if (heights[r] > QREF_ROWH) QRefSetRowH(s, r, heights[r]);
        free(heights);
    }
    if (frzR || frzC) QRefSetFreeze(s, frzR, frzC);
    for (int k = 0; k < nhide; k++)
        if (hidT[k] >= 0 && hidT[k] < s->rows && s->hid) s->hid[hidT[k]] = 1;
    for (int k = 0; k < ncmtT; k++)
    {
        if (cmtT[k].r < 0 || cmtT[k].r >= s->rows || cmtT[k].c < 0 || cmtT[k].c >= s->cols) continue;
        QRefCmtAdd(s, cmtT[k].r, cmtT[k].c, cmtT[k].author, cmtT[k].text);
        if (cmtT[k].solved) s->cmts[s->ncmt - 1].solved = 1;
    }
    free(cmtT);
    s->track = trackT;

    int r = 0;
    while (i < len && r < rows)
    {
        int e = i;
        while (e < len && raw[e] != '\r' && raw[e] != '\n') e++;
        int c = 0, p2 = i;
        while (p2 <= e && c < cols)
        {
            int q = p2;
            while (q < e && raw[q] != '\t') q++;
            wchar_t *w = NULL;
            int wl = 0;
            Unescape(raw + p2, q - p2, &w, &wl);
            if (w) { QRefSetCell(s, r, c, w); free(w); }
            c++;
            p2 = q + 1;
        }
        r++;
        i = SkipEol(raw, len, e);
    }

    for (int k = 0; k < nrevT; k++)
        if (revT[k][0] >= 0 && revT[k][0] < s->rows && revT[k][1] >= 0 && revT[k][1] < s->cols)
            QRefRevMark(s, revT[k][0], revT[k][1], revT[k][2]);
    free(revT);

    while (i < len)
    {
        int e = i;
        while (e < len && raw[e] != '\r' && raw[e] != '\n') e++;
        int n = e - i;
        if (n > 5 && strncmp(raw + i, "FMT ", 4) == 0)
        {
            int fr = 0, fc = 0, fv = 0;
            if (sscanf(raw + i + 4, "%d,%d,%d", &fr, &fc, &fv) == 3)
                QRefSetFmt(s, fr, fc, fv);
            i = SkipEol(raw, len, e);
            continue;
        }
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
        i = SkipEol(raw, len, e);
    }

    s->cr = s->cc = s->ce = 0;
    s->dirty = 0;
    return 1;
}

int QRefLoad(QRef *s, const QREF_PATH *path)
{
    int len = 0;
    char *raw = ReadAll(path, &len);
    if (!raw) return 0;
    if (len <= 0) { free(raw); QRefReset(s, 1, 1); return 1; }   /* 0 字节 .qref 给一个 1x1 空格子 */

    int off = 0;
    if (len >= 3 && (unsigned char)raw[0] == 0xEF && (unsigned char)raw[1] == 0xBB &&
        (unsigned char)raw[2] == 0xBF) off = 3;
    if (len - off < 4 || strncmp(raw + off, "QREF", 4) != 0) { free(raw); return 0; }

    /* 跳过版本行 */
    int i = off;
    while (i < len && raw[i] != '\r' && raw[i] != '\n') i++;

    int first = 1;
    while (i < len)
    {
        /* 下一行 */
        i = SkipEol(raw, len, i);
        if (i >= len) break;
        int e = i;
        while (e < len && raw[e] != '\r' && raw[e] != '\n') e++;

        if (e - i > 6 && strncmp(raw + i, "SHEET ", 6) == 0)
        {
            wchar_t *nm = NULL;
            int nl = 0;
            Unescape(raw + i + 6, e - i - 6, &nm, &nl);
            if (first)
            {
                if (nm) { wcsncpy(s->slots[s->cur].name, nm, 31); s->slots[s->cur].name[31] = 0; }
                first = 0;
            }
            else QRefSheetAdd(s, nm ? nm : L"");
            free(nm);

            /* 收集该块直到下一个 SHEET */
            int b0 = e;
            int b1 = len;
            int k = e;
            while (k < len)
            {
                if (k < len && (raw[k] == '\r' || raw[k] == '\n')) { k++; continue; }
                int e2 = k;
                while (e2 < len && raw[e2] != '\r' && raw[e2] != '\n') e2++;
                if (e2 - k > 6 && strncmp(raw + k, "SHEET ", 6) == 0) { b1 = k; break; }
                k = e2;
                if (k >= len) { b1 = len; break; }
            }
            b0 = SkipEol(raw, b1, b0);
            LoadBlock(s, raw + b0, b1 - b0);
            i = b1;
            continue;
        }
        i = e;
    }

    free(raw);
    if (first)
    {
        /* 没有 SHEET 行：老格式，整段当一个表 */
        QRefReset(s, 24, 8);
        LoadBlock(s, raw + off, len - off);
    }
    QRefRecalc(s);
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


/* 文本转数字：整串都得是数字才算数 */
static int NumFromW(const wchar_t *t, double *out)
{
    if (!t || !t[0]) return 0;
    wchar_t *end = NULL;
    double v = wcstod(t, &end);
    if (end == t) return 0;
    while (end && (*end == L' ' || *end == L'\t')) end++;
    if (end && *end) return 0;
    if (out) *out = v;
    return 1;
}

/* 不区分大小写的包含判断 */
static int ContainsW(const wchar_t *hay, const wchar_t *needle)
{
    if (!hay || !needle || !needle[0]) return 1;
    int hn = (int)wcslen(hay), nn = (int)wcslen(needle);
    for (int i = 0; i + nn <= hn; i++)
    {
        int k = 0;
        for (; k < nn; k++)
        {
            wchar_t a = hay[i + k], b = needle[k];
            if (a >= L'A' && a <= L'Z') a += 32;
            if (b >= L'A' && b <= L'Z') b += 32;
            if (a != b) break;
        }
        if (k == nn) return 1;
    }
    return 0;
}

/* ======================= 2.4：冻结 / 排序 / 筛选 ======================= */


void QRefSetFreeze(QRef *s, int rows, int cols)
{
    if (rows < 0) rows = 0;
    if (cols < 0) cols = 0;
    if (rows > s->rows) rows = s->rows;
    if (cols > s->cols) cols = s->cols;
    if (rows > 8) rows = 8;
    if (cols > 8) cols = 8;
    s->frzR = rows;
    s->frzC = cols;
    s->dirty = 1;
}

int QRefFrzR(const QRef *s) { return s ? s->frzR : 0; }
int QRefFrzC(const QRef *s) { return s ? s->frzC : 0; }

int QRefRowHidden(const QRef *s, int r)
{
    if (!s || !s->hid || r < 0 || r >= s->rows) return 0;
    return s->hid[r] ? 1 : 0;
}

int QRefHiddenCount(const QRef *s)
{
    int n = 0;
    if (!s || !s->hid) return 0;
    for (int i = 0; i < s->rows; i++) if (s->hid[i]) n++;
    return n;
}

/* 键值：能读成数字就按数字比，否则按文字比 */
static double SortKey(const QRef *s, int r, int c, int *isNum)
{
    wchar_t dbuf[256];
    const wchar_t *t = QRefDisp(s, r, c, dbuf, 256);
    double v = 0;
    if (NumFromW(t, &v)) { *isNum = 1; return v; }
    *isNum = 0;
    return 0;
}

int QRefSortRows(QRef *s, int byCol, int asc)
{
    if (!s || byCol < 0 || byCol >= s->cols || s->rows < 2) return 0;

    int nrow = s->rows;
    int ncol = s->cols;
    int *order = (int *)malloc((size_t)nrow * sizeof(int));
    double *key = (double *)malloc((size_t)nrow * sizeof(double));
    unsigned char *kn = (unsigned char *)calloc((size_t)nrow, 1);
    unsigned char *emp = (unsigned char *)calloc((size_t)nrow, 1);
    wchar_t **txt = (wchar_t **)calloc((size_t)nrow, sizeof(wchar_t *));
    if (!order || !kn || !txt || !emp) { free(order); free(key); free(kn); free(txt); free(emp); return 0; }

    int head = s->frzR > 0 ? 1 : 0;      /* 首行当表头，不参与排序 */
    for (int i = 0; i < nrow; i++)
    {
        order[i] = i;
        {
            wchar_t db[128];
            const wchar_t *tt = QRefDisp(s, i, byCol, db, 128);
            emp[i] = (unsigned char)(tt && tt[0] ? 0 : 1);   /* 空格子排最后 */
        }
        int isnum = 0;
        key[i] = SortKey(s, i, byCol, &isnum);
        kn[i] = (unsigned char)isnum;
        txt[i] = NULL;
        if (!isnum)
        {
            const wchar_t *t = QRefCell(s, i, byCol);
            int n = QRefCellLen(s, i, byCol);
            wchar_t *d = (wchar_t *)malloc((size_t)(n + 1) * sizeof(wchar_t));
            if (d) { memcpy(d, t, (size_t)n * sizeof(wchar_t)); d[n] = 0; }
            txt[i] = d;
        }
    }

    /* 冒泡（行数不大，稳、好懂）；表头不动 */
    for (int a = head; a < nrow; a++)
        for (int b = head; b + 1 < nrow; b++)
        {
            int p = order[b], q = order[b + 1];
            int cmp = 0;
            if (emp[p] && emp[q]) cmp = 0;                 /* 两个空行保持原序 */
            else if (emp[p]) cmp = 1;                       /* 空行永远沉底 */
            else if (emp[q]) cmp = -1;
            else if (kn[p] && kn[q]) cmp = (key[p] > key[q]) - (key[p] < key[q]);
            else if (kn[p]) cmp = 1;                 /* 数字排在文字后面 */
            else if (kn[q]) cmp = -1;
            else if (txt[p] && txt[q]) cmp = wcscmp(txt[p], txt[q]);
            else if (txt[p]) cmp = 1;
            else if (txt[q]) cmp = -1;
            if (!asc && !emp[p] && !emp[q]) cmp = -cmp;
            if (cmp > 0) { int t = order[b]; order[b] = order[b + 1]; order[b + 1] = t; }
        }

    /* 按顺序重建格子与行高、隐藏标记 */
    QRefCellT *nc = (QRefCellT *)calloc((size_t)nrow * ncol, sizeof(QRefCellT));
    if (!nc) { for (int i = 0; i < nrow; i++) free(txt[i]); free(txt); free(order); free(key); free(kn); free(emp); return 0; }
    for (int d = 0; d < nrow; d++)
    {
        int src = order[d];
        memcpy(&nc[(size_t)d * ncol], &s->c[(size_t)src * ncol], sizeof(QRefCellT) * (size_t)ncol);
        /* 指针搬走了，源格必须先掐断，否则 FreeGrid 会把还活着的内容释放掉 */
        for (int k = 0; k < ncol; k++)
        {
            s->c[(size_t)src * ncol + k].t = NULL;
            s->c[(size_t)src * ncol + k].f = NULL;
            s->c[(size_t)src * ncol + k].v = NULL;
            s->c[(size_t)src * ncol + k].img = NULL;
        }
        if (s->rh) { int h = s->rh[d]; s->rh[d] = s->rh[src]; s->rh[src] = h; }
        if (s->hid) { unsigned char h = s->hid[d]; s->hid[d] = s->hid[src]; s->hid[src] = h; }
    }
    FreeGrid(s->c, s->rows * s->cols);
    s->c = nc;
    /* 合并区会跟着错位，直接拆掉 */
    s->nmg = 0;
    s->cr = s->cc = s->ce = 0;
    s->dirty = 1;
    QRefRecalc(s);

    for (int i = 0; i < nrow; i++) free(txt[i]);
    free(txt); free(order); free(key); free(kn); free(emp);
    if (getenv("QD_SORT_DEBUG")) fprintf(stderr, "end len5=%d\n", s->c[5 * ncol].len);
    return 1;
}

int QRefFilter(QRef *s, int byCol, const wchar_t *needle)
{
    if (!s || s->rows < 1) return 0;
    if (!s->hid) s->hid = (unsigned char *)calloc((size_t)s->rows, 1);
    if (!s->hid) return 0;

    int n = 0;
    if (needle) n = (int)wcslen(needle);
    if (byCol < 0 || byCol >= s->cols) n = 0;    /* 列不合适就当取消筛选 */

    for (int r = 0; r < s->rows; r++)
    {
        if (n == 0) { s->hid[r] = 0; continue; }
        if (r == 0) { s->hid[r] = 0; continue; }   /* 首行当表头，永远显示 */
        const wchar_t *t = QRefCell(s, r, byCol);
        s->hid[r] = ContainsW(t, needle) ? 0 : 1;
    }
    s->dirty = 1;
    return 1;
}
