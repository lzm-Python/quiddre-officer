/*
 * qrdm.c - QRDM 图表模型读写与思维导图布局（Quiddre Officer 2.4）
 *
 * 零第三方库。文件一律走 CreateFileW，Linux 侧由 platform/linux/shim 提供同名实现。
 * 文件内容是 UTF-8 文本行式，读进内存后整个转成宽字符再解析，引号里的转义按
 * 文档头说的三样处理。
 */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "qrdm.h"

#ifndef CP_UTF8
#define CP_UTF8 65001
#endif

/* ================= 基础 IO ================= */

static int RdAll(const wchar_t *p, unsigned char **out, int *outN)
{
    HANDLE h = CreateFileW(p, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    DWORD sz = GetFileSize(h, NULL);
    if (sz == 0) { CloseHandle(h); *out = (unsigned char *)calloc(1, 1); *outN = 0; return 1; }
    if (sz > 64u * 1024u * 1024u) { CloseHandle(h); return 0; }
    unsigned char *b = (unsigned char *)malloc(sz);
    if (!b) { CloseHandle(h); return 0; }
    DWORD got = 0;
    BOOL ok = ReadFile(h, b, sz, &got, NULL);
    CloseHandle(h);
    if (!ok || got != sz) { free(b); return 0; }
    *out = b;
    *outN = (int)sz;
    return 1;
}

static int WrAll(const wchar_t *p, const unsigned char *b, int n)
{
    HANDLE h = CreateFileW(p, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    DWORD w = 0;
    BOOL ok = (n > 0) ? WriteFile(h, b, (DWORD)n, &w, NULL) : TRUE;
    CloseHandle(h);
    return ok && (int)w == n;
}

static wchar_t *U2W(const unsigned char *b, int n)
{
    int need = MultiByteToWideChar(CP_UTF8, 0, (const char *)b, n, NULL, 0);
    wchar_t *w = (wchar_t *)calloc((size_t)(need > 0 ? need : 0) + 1, sizeof(wchar_t));
    if (!w) return NULL;
    if (need > 0) MultiByteToWideChar(CP_UTF8, 0, (const char *)b, n, w, need);
    return w;
}

static char *W2U(const wchar_t *s, int n, int *outN)
{
    int need = WideCharToMultiByte(CP_UTF8, 0, s, n, NULL, 0, NULL, NULL);
    char *o = (char *)calloc((size_t)(need > 0 ? need : 0) + 1, 1);
    if (!o) return NULL;
    if (need > 0) WideCharToMultiByte(CP_UTF8, 0, s, n, o, need, NULL, NULL);
    *outN = need;
    return o;
}

/* ---------- 宽字符缓冲 ---------- */

typedef struct { wchar_t *p; int n, cap; } WB;

static int WBGrow(WB *b, int need)
{
    if (b->n + need + 1 <= b->cap) return 1;
    int nc = b->cap ? b->cap : 1024;
    while (nc < b->n + need + 1) nc *= 2;
    wchar_t *p = (wchar_t *)realloc(b->p, (size_t)nc * sizeof(wchar_t));
    if (!p) return 0;
    b->p = p;
    b->cap = nc;
    return 1;
}

static int WBStr(WB *b, const wchar_t *s)
{
    int n = (int)wcslen(s);
    if (!WBGrow(b, n)) return 0;
    memcpy(b->p + b->n, s, (size_t)n * sizeof(wchar_t));
    b->n += n;
    b->p[b->n] = 0;
    return 1;
}

static int WBCh(WB *b, wchar_t c)
{
    if (!WBGrow(b, 1)) return 0;
    b->p[b->n++] = c;
    b->p[b->n] = 0;
    return 1;
}

static int WBNum(WB *b, int v)
{
    wchar_t t[32];
    swprintf(t, 31, L"%d", v);
    t[31] = 0;
    return WBStr(b, t);
}

/* 引号字符串：转义 " \ 与换行 */
static int WBQuoted(WB *b, const wchar_t *s)
{
    if (!WBCh(b, L'"')) return 0;
    for (const wchar_t *p = s; *p; p++)
    {
        if (*p == L'"') { if (!WBCh(b, L'\\') || !WBCh(b, L'"')) return 0; }
        else if (*p == L'\\') { if (!WBCh(b, L'\\') || !WBCh(b, L'\\')) return 0; }
        else if (*p == L'\n') { if (!WBCh(b, L'\\') || !WBCh(b, L'n')) return 0; }
        else if (!WBCh(b, *p)) return 0;
    }
    return WBCh(b, L'"');
}

/* ================= 模型 ================= */

void QdInit(Qd *d, int kind)
{
    memset(d, 0, sizeof(*d));
    d->kind = kind;
    d->nextId = 1;
    d->cur = -1;
}

void QdFree(Qd *d)
{
    if (!d) return;
    free(d->nd);
    free(d->ed);
    memset(d, 0, sizeof(*d));
}

static QdNode *QdSlot(Qd *d)
{
    if (d->n >= d->cap)
    {
        int nc = d->cap ? d->cap * 2 : 16;
        QdNode *p = (QdNode *)realloc(d->nd, (size_t)nc * sizeof(QdNode));
        if (!p) return NULL;
        d->nd = p;
        d->cap = nc;
    }
    QdNode *x = &d->nd[d->n];
    memset(x, 0, sizeof(*x));
    x->shape = 1;
    x->col = 0;
    return x;
}

int QdAddNode(Qd *d, int parent, const wchar_t *text, int shape,
              int x, int y, int w, int h)
{
    QdNode *n = QdSlot(d);
    if (!n) return 0;
    n->id = d->nextId++;
    n->parent = parent;
    n->x = x;
    n->y = y;
    n->w = w > 0 ? w : (d->kind ? 140 : 150);
    n->h = h > 0 ? h : 52;
    n->shape = shape;
    if (text) { wcsncpy(n->text, text, QD_MAXTEXT - 1); n->text[QD_MAXTEXT - 1] = 0; }
    d->n++;
    return n->id;
}

int QdAddEdge(Qd *d, int from, int to, int kind, const wchar_t *label)
{
    if (d->en >= d->ecap)
    {
        int nc = d->ecap ? d->ecap * 2 : 16;
        QdEdge *p = (QdEdge *)realloc(d->ed, (size_t)nc * sizeof(QdEdge));
        if (!p) return 0;
        d->ed = p;
        d->ecap = nc;
    }
    QdEdge *e = &d->ed[d->en];
    memset(e, 0, sizeof(*e));
    e->from = from;
    e->to = to;
    e->kind = kind;
    if (label) { wcsncpy(e->label, label, QD_MAXLABEL - 1); e->label[QD_MAXLABEL - 1] = 0; }
    d->en++;
    return 1;
}

int QdIndexById(const Qd *d, int id)
{
    for (int i = 0; i < d->n; i++) if (d->nd[i].id == id) return i;
    return -1;
}

int QdCountChildren(const Qd *d, int id)
{
    int c = 0;
    for (int i = 0; i < d->n; i++) if (d->nd[i].parent == id && d->nd[i].id != id) c++;
    return c;
}

/* ================= 解析 ================= */

typedef struct { const wchar_t *p; } TP;

static void SkipSp(TP *t)
{
    while (*t->p == L' ' || *t->p == L'\t') t->p++;
}

/* 取一个记号；引号串解转义。返回 0 = 本行取完 */
static int NextTk(TP *t, wchar_t *out, int cap, int *quoted)
{
    SkipSp(t);
    if (!*t->p || *t->p == L'\r' || *t->p == L'\n') return 0;
    int n = 0;
    if (*t->p == L'"')
    {
        t->p++;
        while (*t->p && *t->p != L'"')
        {
            wchar_t c = *t->p;
            if (c == L'\\' && t->p[1])
            {
                t->p++;
                if (*t->p == L'n') c = L'\n';
                else if (*t->p == L'"') c = L'"';
                else if (*t->p == L'\\') c = L'\\';
                else c = *t->p;
            }
            if (n < cap - 1) out[n++] = c;
            t->p++;
        }
        if (*t->p == L'"') t->p++;
        if (quoted) *quoted = 1;
    }
    else
    {
        while (*t->p && *t->p != L' ' && *t->p != L'\t' && *t->p != L'\r' && *t->p != L'\n')
        {
            if (n < cap - 1) out[n++] = *t->p;
            t->p++;
        }
        if (quoted) *quoted = 0;
    }
    out[n] = 0;
    return 1;
}

static int TkNum(TP *t) { wchar_t s[64]; if (!NextTk(t, s, 63, NULL)) return 0; return (int)wcstol(s, NULL, 10); }

int QdLoad(Qd *d, const QD_PATH *path)
{
    unsigned char *b = NULL;
    int bn = 0;
    if (!RdAll(path, &b, &bn)) return 0;
    wchar_t *w = U2W(b, bn);
    free(b);
    if (!w) return 0;

    QdInit(d, 0);
    if (!*w) { free(w); return 1; }   /* 0 字节当空白流程图 */

    wchar_t *line = w;
    int first = 1;
    while (line && *line)
    {
        wchar_t *nl = wcschr(line, L'\n');
        if (nl) *nl = 0;
        wchar_t *cr = wcschr(line, L'\r');
        if (cr) *cr = 0;

        TP t = { line };
        wchar_t tk[QD_MAXTEXT * 2];
        if (!NextTk(&t, tk, QD_MAXTEXT * 2 - 1, NULL))
        {
            line = nl ? nl + 1 : NULL;
            continue;
        }

        if (first)
        {
            first = 0;
            if (wcscmp(tk, L"QRDM") != 0) { free(w); return 0; }
            line = nl ? nl + 1 : NULL;
            continue;
        }
        /* key=value 写法：kind / nextid */
        wchar_t kvKey[32] = { 0 }, kvVal[32] = { 0 };
        const wchar_t *eq = wcschr(tk, L'=');
        if (eq)
        {
            int kn = (int)(eq - tk);
            if (kn > 31) kn = 31;
            memcpy(kvKey, tk, (size_t)kn * sizeof(wchar_t));
            kvKey[kn] = 0;
            wcsncpy(kvVal, eq + 1, 31);
            kvVal[31] = 0;
        }

        if (eq && wcscmp(kvKey, L"kind") == 0)
        {
            d->kind = (wcscmp(kvVal, L"mind") == 0) ? 1 : 0;
        }
        else if (eq && wcscmp(kvKey, L"nextid") == 0)
        {
            d->nextId = (int)wcstol(kvVal, NULL, 10);
            if (d->nextId < 1) d->nextId = 1;
        }
        else if (wcscmp(tk, L"node") == 0)
        {
            int f[10];
            for (int i = 0; i < 10; i++) f[i] = TkNum(&t);
            int id = f[0];
            QdNode *x = QdSlot(d);
            if (!x) { free(w); return 0; }
            memset(x, 0, sizeof(*x));
            x->id = id;
            x->parent = f[1];
            x->x = f[2];
            x->y = f[3];
            x->w = f[4] > 0 ? f[4] : 150;
            x->h = f[5] > 0 ? f[5] : 52;
            x->shape = f[6];
            unsigned int fill = (unsigned int)f[7];
            unsigned int ln = (unsigned int)f[8];
            x->fill = fill;
            x->ln = ln;
            x->col = f[9];
            wchar_t tx[QD_MAXTEXT];
            if (NextTk(&t, tx, QD_MAXTEXT - 1, NULL)) wcscpy(x->text, tx);
            d->n++;
            if (id >= d->nextId) d->nextId = id + 1;
        }
        else if (wcscmp(tk, L"edge") == 0)
        {
            int f[3];
            for (int i = 0; i < 3; i++) f[i] = TkNum(&t);
            wchar_t lb[QD_MAXLABEL];
            lb[0] = 0;
            NextTk(&t, lb, QD_MAXLABEL - 1, NULL);
            QdAddEdge(d, f[0], f[1], f[2], lb);
        }
        line = nl ? nl + 1 : NULL;
    }
    free(w);
    return 1;
}

/* ================= 存盘 ================= */

int QdSave(const Qd *d, const QD_PATH *path)
{
    WB b;
    memset(&b, 0, sizeof(b));
    if (!WBStr(&b, L"QRDM 1\n")) return 0;
    if (!WBStr(&b, d->kind ? L"kind=mind\n" : L"kind=flow\n")) return 0;
    if (!WBStr(&b, L"nextid=") || !WBNum(&b, d->nextId) || !WBCh(&b, L'\n')) return 0;

    for (int i = 0; i < d->n; i++)
    {
        const QdNode *x = &d->nd[i];
        wchar_t hdr[160];
        /* 颜色按十进制写：读的时候走 wcstol(base 10)，写成 %08X 会读回 0 */
        swprintf(hdr, 159, L"node %d %d %d %d %d %d %d %u %u %d ",
                   x->id, x->parent, x->x, x->y, x->w, x->h, x->shape,
                   (unsigned int)x->fill, (unsigned int)x->ln, x->col);
        hdr[159] = 0;
        if (!WBStr(&b, hdr) || !WBQuoted(&b, x->text) || !WBCh(&b, L'\n')) return 0;
    }
    for (int i = 0; i < d->en; i++)
    {
        const QdEdge *e = &d->ed[i];
        wchar_t hdr[80];
        swprintf(hdr, 79, L"edge %d %d %d ", e->from, e->to, e->kind);
        hdr[79] = 0;
        if (!WBStr(&b, hdr) || !WBQuoted(&b, e->label) || !WBCh(&b, L'\n')) return 0;
    }

    int un = 0;
    char *u = W2U(b.p, b.n, &un);
    free(b.p);
    if (!u) return 0;
    int ok = WrAll(path, (const unsigned char *)u, un);
    free(u);
    return ok;
}

/* ================= 布局 ================= */

#define MIND_GAPX 72
#define MIND_GAPY 16

static int SubH(const Qd *d, int idx)
{
    const QdNode *x = &d->nd[idx];
    int sum = 0, first = 1;
    for (int i = 0; i < d->n; i++)
    {
        if (i == idx) continue;
        if (d->nd[i].parent != x->id) continue;
        if (!first) sum += MIND_GAPY;
        sum += SubH(d, i);
        first = 0;
    }
    int h = x->h;
    return sum > h ? sum : h;
}

static void Place(Qd *d, int idx, int cx, int cy, int side, int col)
{
    QdNode *x = &d->nd[idx];
    x->x = cx - x->w / 2;
    x->y = cy - x->h / 2;
    x->col = col;

    /* 先算子树总高，再从上往下摊 */
    int total = 0, first = 1, kids = 0;
    for (int i = 0; i < d->n; i++)
    {
        if (i == idx || d->nd[i].parent != x->id) continue;
        if (!first) total += MIND_GAPY;
        total += SubH(d, i);
        first = 0;
        kids++;
    }
    if (!kids) return;

    int y = cy - total / 2;
    int k = 0;
    for (int i = 0; i < d->n; i++)
    {
        if (i == idx || d->nd[i].parent != x->id) continue;
        int sh = SubH(d, i);
        int childCy = y + sh / 2;
        y += sh + MIND_GAPY;

        /* 交替左右：第一层偶数靠右、奇数靠左，再往下就继承方向 */
        int s = side;
        if (x->parent == 0 && idx >= 0 && d->nd[idx].id == x->id && col == 0) s = (k % 2 == 0) ? 1 : -1;
        int childCx;
        if (s > 0) childCx = x->x + x->w + MIND_GAPX + d->nd[i].w / 2;
        else childCx = x->x - MIND_GAPX - d->nd[i].w / 2;
        Place(d, i, childCx, childCy, s, col ? col : (k + 1));
        k++;
    }
}

void QdLayoutMind(Qd *d)
{
    if (!d || d->n <= 0) return;

    /* 根：parent 为 0 的第一个节点；没有就是 0 号 */
    int root = -1;
    for (int i = 0; i < d->n; i++)
        if (d->nd[i].parent == 0) { root = i; break; }
    if (root < 0) root = 0;

    int cx = 480, cy = 270;
    Place(d, root, cx, cy, 1, 0);

    /* 连线补全：思维导图里父子默认都该有线 */
    for (int i = 0; i < d->n; i++)
    {
        if (i == root) continue;
        int pid = d->nd[i].parent;
        if (!pid) continue;
        int has = 0;
        for (int j = 0; j < d->en; j++)
            if (d->ed[j].from == pid && d->ed[j].to == d->nd[i].id) { has = 1; break; }
        if (!has) QdAddEdge(d, pid, d->nd[i].id, 1, L"");
    }
}

/* 流程图：按父子层级从左往右一列列摊开（BFS），同层从上往下排 */
void QdLayoutFlow(Qd *d)
{
    if (!d || d->n <= 0) return;
    int root = -1;
    for (int i = 0; i < d->n; i++)
        if (d->nd[i].parent == 0) { root = i; break; }
    if (root < 0) root = 0;

    int *ord = (int *)malloc((size_t)d->n * sizeof(int));
    int *lvl = (int *)malloc((size_t)d->n * sizeof(int));
    int *vis = (int *)calloc((size_t)d->n, sizeof(int));
    if (!ord || !lvl || !vis) { free(ord); free(lvl); free(vis); return; }

    int head = 0, tail = 0;
    ord[tail] = root; lvl[tail] = 0; vis[root] = 1; tail++;
    while (head < tail)
    {
        int cur = ord[head];
        int l = lvl[head];
        head++;
        for (int i = 0; i < d->n; i++)
            if (!vis[i] && d->nd[i].parent == d->nd[cur].id)
            { ord[tail] = i; lvl[tail] = l + 1; vis[i] = 1; tail++; }
    }
    /* 断开的节点接在最后一层，别丢 */
    int maxl = 0;
    for (int i = 0; i < tail; i++) if (lvl[i] > maxl) maxl = lvl[i];
    for (int i = 0; i < d->n; i++)
        if (!vis[i]) { ord[tail] = i; lvl[tail] = maxl + 1; vis[i] = 1; tail++; }

    int *rowOf = (int *)calloc((size_t)(maxl + 2), sizeof(int));
    for (int k = 0; k < tail; k++)
    {
        int i = ord[k], l = lvl[k];
        QdNode *n = &d->nd[i];
        n->x = 60 + l * 280;
        n->y = 60 + rowOf[l] * 120;
        rowOf[l]++;
    }
    free(rowOf); free(ord); free(lvl); free(vis);
}
