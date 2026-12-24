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

/* ================= 2.5：正交走线 + 吸附 ================= */

static int RectClear(const Qd *d, int skipA, int skipB, int x0, int x1, int y0, int y1)
{
    if (y0 > y1) { int t = y0; y0 = y1; y1 = t; }
    if (x0 > x1) { int t = x0; x0 = x1; x1 = t; }
    for (int k = 0; k < d->n; k++)
    {
        if (k == skipA || k == skipB) continue;
        const QdNode *o = &d->nd[k];
        if (x1 < o->x || x1 > x0) { /* 竖段：x 必须是同一列 */ }
        if (x0 == x1)
        {
            if (x0 <= o->x - 2 || x0 >= o->x + o->w + 2) continue;
            if (y1 <= o->y - 2 || y0 >= o->y + o->h + 2) continue;
            return 0;
        }
        if (y0 == y1)
        {
            if (y0 <= o->y - 2 || y0 >= o->y + o->h + 2) continue;
            if (x1 <= o->x - 2 || x0 >= o->x + o->w + 2) continue;
            return 0;
        }
        /* 斜段不参与避障判断 */
    }
    return 1;
}

int QdRouteOrtho(const Qd *d, int ei, QdPath *out)
{
    if (!d || !out || ei < 0 || ei >= d->en) return 0;
    const QdEdge *e = &d->ed[ei];
    int fi = QdIndexById(d, e->from);
    int ti = QdIndexById(d, e->to);
    if (fi < 0 || ti < 0) return 0;
    const QdNode *a = &d->nd[fi], *b = &d->nd[ti];

    int acx = a->x + a->w / 2, acy = a->y + a->h / 2;
    int bcx = b->x + b->w / 2, bcy = b->y + b->h / 2;

    int gapR = b->x - (a->x + a->w);
    int gapL = a->x - (b->x + b->w);
    int gapB = b->y - (a->y + a->h);
    int gapT = a->y - (b->y + b->h);

    int horiz;
    if (gapR >= 24 || gapL >= 24) horiz = 1;
    else if (gapB >= 24 || gapT >= 24) horiz = 0;
    else horiz = (abs(bcx - acx) >= abs(bcy - acy));

    out->n = 0;

    if (horiz)
    {
        int dir = (bcx >= acx) ? 1 : -1;
        int sx = dir > 0 ? a->x + a->w : a->x;
        int tx = dir > 0 ? b->x : b->x + b->w;
        int sy = acy, ty = bcy;
        if (sy == ty)
        {
            if (RectClear(d, fi, ti, sx, tx, sy, sy))
            {
                out->x[0] = sx; out->y[0] = sy;
                out->x[1] = tx; out->y[1] = ty;
                out->n = 2;
                return 1;
            }
            /* 同一高度但中间有挡路的：抬到上一行或落到下一行绕 */
            int lift = a->h / 2 + 34;
            int cands[2] = { sy - lift, sy + lift };
            int y2 = cands[0];
            int okc = 0;
            for (int t = 0; t < 2 && !okc; t++)
            {
                y2 = cands[t];
                if (RectClear(d, fi, ti, sx, tx, y2, y2)
                    && RectClear(d, fi, ti, sx, sx, sy, y2)
                    && RectClear(d, fi, ti, tx, tx, y2, ty))
                    okc = 1;
            }
            if (!okc) y2 = cands[0];
            int mx2 = (sx + tx) / 2;
            out->x[0] = sx; out->y[0] = sy;
            out->x[1] = sx; out->y[1] = y2;
            out->x[2] = mx2; out->y[2] = y2;
            out->x[3] = tx; out->y[3] = y2;
            out->x[4] = tx; out->y[4] = ty;
            out->n = 5;
            return 1;
        }
        int mid = (sx + tx) / 2;
        int base = mid, best = mid, found = 0;
        for (int k = 0; k < 24 && !found; k++)
        {
            int off = (k % 2) ? ((k + 1) / 2) * 14 : -(k / 2) * 14;
            mid = base + off;
            if (dir > 0 ? (mid <= sx + 6 || mid >= tx - 6) : (mid >= sx - 6 || mid <= tx + 6)) continue;
            if (RectClear(d, fi, ti, mid, mid, sy, ty)) { best = mid; found = 1; }
        }
        if (!found) best = base;
        out->x[0] = sx;  out->y[0] = sy;
        out->x[1] = best; out->y[1] = sy;
        out->x[2] = best; out->y[2] = ty;
        out->x[3] = tx;  out->y[3] = ty;
        out->n = 4;
        return 1;
    }

    int dir = (bcy >= acy) ? 1 : -1;
    int sy = dir > 0 ? a->y + a->h : a->y;
    int ty = dir > 0 ? b->y : b->y + b->h;
    int sx = acx, tx = bcx;
    if (sx == tx)
    {
        if (RectClear(d, fi, ti, sx, sx, sy, ty))
        {
            out->x[0] = sx; out->y[0] = sy;
            out->x[1] = tx; out->y[1] = ty;
            out->n = 2;
            return 1;
        }
        int lift = a->w / 2 + 34;
        int cands[2] = { sx - lift, sx + lift };
        int x2 = cands[0], okc = 0;
        for (int t = 0; t < 2 && !okc; t++)
        {
            x2 = cands[t];
            if (RectClear(d, fi, ti, x2, x2, sy, ty)
                && RectClear(d, fi, ti, sx, x2, sy, sy)
                && RectClear(d, fi, ti, x2, tx, ty, ty))
                okc = 1;
        }
        if (!okc) x2 = cands[0];
        int my2 = (sy + ty) / 2;
        out->x[0] = sx; out->y[0] = sy;
        out->x[1] = x2; out->y[1] = sy;
        out->x[2] = x2; out->y[2] = my2;
        out->x[3] = x2; out->y[3] = ty;
        out->x[4] = tx; out->y[4] = ty;
        out->n = 5;
        return 1;
    }
    int midy = (sy + ty) / 2, basey = midy, besty = midy, found = 0;
    for (int k = 0; k < 24 && !found; k++)
    {
        int off = (k % 2) ? ((k + 1) / 2) * 14 : -(k / 2) * 14;
        midy = basey + off;
        if (dir > 0 ? (midy <= sy + 6 || midy >= ty - 6) : (midy >= sy - 6 || midy <= ty + 6)) continue;
        if (RectClear(d, fi, ti, sx, tx, midy, midy)) { besty = midy; found = 1; }
    }
    if (!found) besty = basey;
    out->x[0] = sx;   out->y[0] = sy;
    out->x[1] = sx;   out->y[1] = besty;
    out->x[2] = tx;   out->y[2] = besty;
    out->x[3] = tx;   out->y[3] = ty;
    out->n = 4;
    return 1;
}

#define SNAP_TH 8

int QdSnap(Qd *d, int selfIdx, int *x, int *y, int w, int h)
{
    if (!d || !x || !y) return 0;
    int ox = *x, oy = *y;

    int gx = (int)(((double)*x) / 4.0 + 0.5) * 4;
    int gy = (int)(((double)*y) / 4.0 + 0.5) * 4;

    for (int k = 0; k < d->n; k++)
    {
        if (k == selfIdx) continue;
        const QdNode *o = &d->nd[k];
        int cx[3] = { o->x, o->x + o->w / 2 - w / 2, o->x + o->w - w };
        int cy[3] = { o->y, o->y + o->h / 2 - h / 2, o->y + o->h - h };
        for (int i = 0; i < 3; i++)
        {
            if (cx[i] - gx <= SNAP_TH && gx - cx[i] <= SNAP_TH) { gx = cx[i]; break; }
        }
        for (int i = 0; i < 3; i++)
        {
            if (cy[i] - gy <= SNAP_TH && gy - cy[i] <= SNAP_TH) { gy = cy[i]; break; }
        }
    }
    *x = gx;
    *y = gy;
    return (gx != ox || gy != oy);
}

/* ================= 2.5：位图 → 单页 PDF ================= */

static int PdfPut(char **p, int *n, int *cap, const void *b, int len)
{
    if (*n + len + 1 > *cap)
    {
        int nc = *cap ? *cap : 4096;
        while (nc < *n + len + 1) nc *= 2;
        char *q = (char *)realloc(*p, (size_t)nc);
        if (!q) return 0;
        *p = q;
        *cap = nc;
    }
    memcpy(*p + *n, b, (size_t)len);
    *n += len;
    return 1;
}

static int PdfPutS(char **p, int *n, int *cap, const char *s)
{
    return PdfPut(p, n, cap, s, (int)strlen(s));
}

int QdWritePdfImage(const unsigned char *rgb, int w, int h, const QD_PATH *path)
{
    if (!rgb || w <= 0 || h <= 0 || !path) return 0;

    char *out = NULL;
    int n = 0, cap = 0;
    int off[8] = { 0 };
    char tmp[256];

    if (!PdfPutS(&out, &n, &cap, "%PDF-1.4\n%\342\343\317\323\n")) { free(out); return 0; }

    off[1] = n;
    if (!PdfPutS(&out, &n, &cap, "1 0 obj\n<</Type/Catalog/Pages 2 0 R>>\nendobj\n")) goto bad;
    off[2] = n;
    if (!PdfPutS(&out, &n, &cap, "2 0 obj\n<</Type/Pages/Kids[3 0 R]/Count 1>>\nendobj\n")) goto bad;

    off[3] = n;
    snprintf(tmp, sizeof(tmp),
             "3 0 obj\n<</Type/Page/Parent 2 0 R/MediaBox[0 0 %.2f %.2f]"
             "/Resources<</XObject<</Im0 4 0 R>>>>/Contents 5 0 R>>\nendobj\n",
             w * 0.75, h * 0.75);
    if (!PdfPutS(&out, &n, &cap, tmp)) goto bad;

    off[4] = n;
    snprintf(tmp, sizeof(tmp),
             "4 0 obj\n<</Type/XObject/Subtype/Image/Width %d/Height %d"
             "/ColorSpace/DeviceRGB/BitsPerComponent 8/Length %d>>\nstream\n",
             w, h, w * h * 3);
    if (!PdfPutS(&out, &n, &cap, tmp)) goto bad;
    if (!PdfPut(&out, &n, &cap, rgb, w * h * 3)) goto bad;
    if (!PdfPutS(&out, &n, &cap, "\nendstream\nendobj\n")) goto bad;

    off[5] = n;
    {
        char cs[128];
        snprintf(cs, sizeof(cs), "q\n%.2f 0 0 %.2f 0 0 cm\n/Im0 Do\nQ\n", w * 0.75, h * 0.75);
        snprintf(tmp, sizeof(tmp), "5 0 obj\n<</Length %d>>\nstream\n%s endstream\nendobj\n",
                 (int)strlen(cs), cs);
        if (!PdfPutS(&out, &n, &cap, tmp)) goto bad;
    }

    int xref = n;
    snprintf(tmp, sizeof(tmp), "xref\n0 6\n0000000000 65535 f \n");
    if (!PdfPutS(&out, &n, &cap, tmp)) goto bad;
    for (int i = 1; i <= 5; i++)
    {
        snprintf(tmp, sizeof(tmp), "%010d 00000 n \n", off[i]);
        if (!PdfPutS(&out, &n, &cap, tmp)) goto bad;
    }
    snprintf(tmp, sizeof(tmp),
             "trailer\n<</Size 6/Root 1 0 R>>\nstartxref\n%d\n%%%%EOF\n", xref);
    if (!PdfPutS(&out, &n, &cap, tmp)) goto bad;

    {
        int ok = WrAll(path, (const unsigned char *)out, n);
        free(out);
        return ok;
    }

bad:
    free(out);
    return 0;
}

/* ================= 2.5：XML 小工具 ================= */

static int WBXml(WB *b, const wchar_t *s)
{
    for (const wchar_t *p = s; *p; p++)
    {
        const wchar_t *rep = NULL;
        if (*p == L'&') rep = L"&amp;";
        else if (*p == L'<') rep = L"&lt;";
        else if (*p == L'>') rep = L"&gt;";
        else if (*p == L'"') rep = L"&quot;";
        if (rep) { if (!WBStr(b, rep)) return 0; }
        else if (!WBCh(b, *p)) return 0;
    }
    return 1;
}

static void XDecode(const wchar_t *in, wchar_t *out, int cap)
{
    int n = 0;
    for (const wchar_t *p = in; *p && n < cap - 1; p++)
    {
        if (*p == L'&')
        {
            if (!wcsncmp(p, L"&amp;", 5)) { out[n++] = L'&'; p += 4; continue; }
            if (!wcsncmp(p, L"&lt;", 4)) { out[n++] = L'<'; p += 3; continue; }
            if (!wcsncmp(p, L"&gt;", 4)) { out[n++] = L'>'; p += 3; continue; }
            if (!wcsncmp(p, L"&quot;", 6)) { out[n++] = L'"'; p += 5; continue; }
            if (!wcsncmp(p, L"&apos;", 6)) { out[n++] = L'\''; p += 5; continue; }
            if (!wcsncmp(p, L"&#", 2))
            {
                int v = 0;
                const wchar_t *q = p + 2;
                while (*q >= L'0' && *q <= L'9') { v = v * 10 + (*q - L'0'); q++; }
                if (*q == L';' && v > 0) { out[n++] = (wchar_t)v; p = q; continue; }
            }
        }
        out[n++] = *p;
    }
    out[n] = 0;
}

/* 在标签文本里取 name="..." 的值 */
static int AttrGet(const wchar_t *tag, int tagLen, const wchar_t *name, wchar_t *out, int cap)
{
    int nl = (int)wcslen(name);
    for (int i = 0; i + nl < tagLen; i++)
    {
        if (wcsncmp(tag + i, name, nl) != 0) continue;
        if (i > 0 && (tag[i - 1] == L'-' || tag[i - 1] == L'_')) continue;
        int j = i + nl;
        while (j < tagLen && (tag[j] == L' ' || tag[j] == L'\t')) j++;
        if (j >= tagLen || tag[j] != L'=') continue;
        j++;
        while (j < tagLen && (tag[j] == L' ' || tag[j] == L'\t')) j++;
        if (j >= tagLen || tag[j] != L'"') continue;
        j++;
        int n = 0;
        while (j < tagLen && tag[j] != L'"')
        {
            if (n < cap - 1) out[n++] = tag[j];
            j++;
        }
        out[n] = 0;
        return 1;
    }
    out[0] = 0;
    return 0;
}

/* ================= 2.5：导出 .mm / .md ================= */

typedef struct { int *vis; WB *b; int ok; } EmitCtx;

static void MmEmit(const Qd *d, int idx, int depth, int *vis, WB *b, int *ok)
{
    if (!*ok || depth > 64) return;
    const QdNode *x = &d->nd[idx];

    for (int i = 0; i < depth; i++) if (!WBStr(b, L"  ")) { *ok = 0; return; }
    if (!WBStr(b, L"<node TEXT=\"") || !WBXml(b, x->text) || !WBStr(b, L"\"")) { *ok = 0; return; }

    int kids = 0;
    for (int i = 0; i < d->n; i++)
        if (i != idx && !vis[i] && d->nd[i].parent == x->id) kids++;
    if (!kids) { if (!WBStr(b, L"/>\n")) *ok = 0; return; }
    if (!WBStr(b, L">\n")) { *ok = 0; return; }
    for (int i = 0; i < d->n; i++)
    {
        if (i == idx || vis[i]) continue;
        if (d->nd[i].parent != x->id) continue;
        vis[i] = 1;
        MmEmit(d, i, depth + 1, vis, b, ok);
    }
    for (int i = 0; i < depth; i++) if (!WBStr(b, L"  ")) { *ok = 0; return; }
    if (!WBStr(b, L"</node>\n")) *ok = 0;
}

int QdExportMm(const Qd *d, const QD_PATH *path)
{
    if (!d) return 0;
    WB b;
    memset(&b, 0, sizeof(b));
    int ok = 1;
    if (!WBStr(&b, L"<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<map version=\"1.0.1\">\n")) ok = 0;

    int *vis = (int *)calloc((size_t)(d->n > 0 ? d->n : 1), sizeof(int));
    if (!vis) { free(b.p); return 0; }

    int root = -1;
    for (int i = 0; i < d->n; i++) if (d->nd[i].parent == 0) { root = i; break; }
    if (root >= 0) { vis[root] = 1; MmEmit(d, root, 0, vis, &b, &ok); }
    /* 剩下断开的节点也各自成一棵树，别丢内容 */
    for (int i = 0; i < d->n; i++)
        if (!vis[i]) { vis[i] = 1; MmEmit(d, i, 0, vis, &b, &ok); }

    if (!WBStr(&b, L"</map>\n")) ok = 0;
    free(vis);

    int un = 0;
    char *u = W2U(b.p, b.n, &un);
    free(b.p);
    if (!u) return 0;
    int wr = WrAll(path, (const unsigned char *)u, un);
    free(u);
    return ok && wr;
}

static void MdEmit(const Qd *d, int idx, int depth, int *vis, WB *b, int *ok)
{
    if (!*ok || depth > 64) return;
    const QdNode *x = &d->nd[idx];

    if (depth == 0) { if (!WBStr(b, L"# ")) { *ok = 0; return; } }
    else
    {
        for (int i = 0; i < depth - 1; i++) if (!WBStr(b, L"  ")) { *ok = 0; return; }
        if (!WBStr(b, L"- ")) { *ok = 0; return; }
    }
    if (!WBStr(b, x->text[0] ? x->text : L"未命名")) { *ok = 0; return; }
    if (!WBCh(b, L'\n')) { *ok = 0; return; }

    for (int i = 0; i < d->n; i++)
    {
        if (i == idx || vis[i]) continue;
        if (d->nd[i].parent != x->id) continue;
        vis[i] = 1;
        MdEmit(d, i, depth + 1, vis, b, ok);
    }
}

int QdExportMd(const Qd *d, const QD_PATH *path)
{
    if (!d) return 0;
    WB b;
    memset(&b, 0, sizeof(b));
    int ok = 1;

    int *vis = (int *)calloc((size_t)(d->n > 0 ? d->n : 1), sizeof(int));
    if (!vis) return 0;

    int root = -1;
    for (int i = 0; i < d->n; i++) if (d->nd[i].parent == 0) { root = i; break; }
    if (root >= 0) { vis[root] = 1; MdEmit(d, root, 0, vis, &b, &ok); }
    for (int i = 0; i < d->n; i++)
        if (!vis[i]) { vis[i] = 1; MdEmit(d, i, 0, vis, &b, &ok); }

    /* 流程图额外把连线列成清单，导图就不列了 */
    if (!d->kind)
    {
        if (!WBStr(&b, L"\n## 连线\n\n")) ok = 0;
        for (int i = 0; i < d->en; i++)
        {
            int fi = QdIndexById(d, d->ed[i].from), ti = QdIndexById(d, d->ed[i].to);
            if (fi < 0 || ti < 0) continue;
            if (!WBStr(&b, L"- ")) { ok = 0; break; }
            if (!WBStr(&b, d->nd[fi].text[0] ? d->nd[fi].text : L"未命名")) { ok = 0; break; }
            if (!WBStr(&b, d->ed[i].label[0] ? L" --" : L" → ")) { ok = 0; break; }
            if (d->ed[i].label[0]
                && (!WBStr(&b, d->ed[i].label) || !WBStr(&b, L"→ "))) { ok = 0; break; }
            if (!WBStr(&b, d->nd[ti].text[0] ? d->nd[ti].text : L"未命名")) { ok = 0; break; }
            if (!WBCh(&b, L'\n')) { ok = 0; break; }
        }
    }
    free(vis);

    int un = 0;
    char *u = W2U(b.p, b.n, &un);
    free(b.p);
    if (!u) return 0;
    int wr = WrAll(path, (const unsigned char *)u, un);
    free(u);
    return ok && wr;
}

/* ================= 2.5：导入 .mm / OPML / .drawio ================= */


static wchar_t *ReadTextUtf8(const wchar_t *path)
{
    unsigned char *b = NULL;
    int n = 0;
    if (!RdAll(path, &b, &n)) return NULL;
    wchar_t *w = U2W(b, n);
    free(b);
    return w;
}

/* 通用的嵌套树标签解析：<tag ... text="..."> ... </tag> */
static int ImportTree(Qd *d, const wchar_t *xml, const wchar_t *tag)
{
    int tl = (int)wcslen(tag);
    int stack[64], sp = 0;
    stack[0] = 0;   /* 虚拟根，parent id = 0 */

    const wchar_t *p = xml;
    while (*p)
    {
        if (*p != L'<') { p++; continue; }

        if (p[1] == L'/' && !wcsncmp(p + 2, tag, (size_t)tl))
        {
            if (sp > 0) sp--;
            while (*p && *p != L'>') p++;
            if (*p) p++;
            continue;
        }
        if (!wcsncmp(p + 1, tag, (size_t)tl))
        {
            const wchar_t *q = p + 1 + tl;
            if (*q != L' ' && *q != L'\t' && *q != L'>' && *q != L'/' && *q != L'\r' && *q != L'\n')
            { p++; continue; }
            const wchar_t *end = q;
            while (*end && *end != L'>') end++;
            int selfClose = (end > q && (end[-1] == L'/'));

            wchar_t raw[QD_MAXTEXT * 2], txt[QD_MAXTEXT];
            AttrGet(q, (int)(end - q), L"TEXT", raw, (int)(sizeof(raw) / sizeof(raw[0])));
            if (!raw[0]) AttrGet(q, (int)(end - q), L"text", raw, (int)(sizeof(raw) / sizeof(raw[0])));
            XDecode(raw, txt, QD_MAXTEXT);
            if (!txt[0]) wcscpy(txt, L"节点");

            int parent = stack[sp];
            int idx = QdAddNode(d, parent, txt, 1, 0, 0, 0, 0);
            if (idx < 0) return 0;
            if (!selfClose && sp < 63) stack[++sp] = idx;   /* idx 就是新节点的 id */

            p = *end ? end + 1 : end;
            continue;
        }
        p++;
    }
    return d->n > 0;
}

int QdImportMm(Qd *d, const QD_PATH *path)
{
    wchar_t *w = ReadTextUtf8(path);
    if (!w) return 0;

    Qd fresh;
    QdInit(&fresh, d->kind);
    int ok = ImportTree(&fresh, w, L"node");
    free(w);
    if (!ok) { QdFree(&fresh); return 0; }

    QdFree(d);
    *d = fresh;
    if (d->kind) QdLayoutFlow(d); else QdLayoutMind(d);
    return 1;
}

int QdImportOpml(Qd *d, const QD_PATH *path)
{
    wchar_t *w = ReadTextUtf8(path);
    if (!w) return 0;

    Qd fresh;
    QdInit(&fresh, d->kind);
    int ok = ImportTree(&fresh, w, L"outline");
    free(w);
    if (!ok) { QdFree(&fresh); return 0; }

    QdFree(d);
    *d = fresh;
    if (d->kind) QdLayoutFlow(d); else QdLayoutMind(d);
    return 1;
}

int QdImportDrawio(Qd *d, const QD_PATH *path)
{
    wchar_t *w = ReadTextUtf8(path);
    if (!w) return 0;

    Qd fresh;
    QdInit(&fresh, d->kind);

    #define DR_MAX 512
    static wchar_t ids[DR_MAX][48];
    static int mapv[DR_MAX];
    int nids = 0;

    /* 边先暂存，等点建完再连 */
    struct { wchar_t s[48], t[48]; } *ed = NULL;
    int ned = 0;

    const wchar_t *p = w;
    int lastNew = -1;
    while (*p)
    {
        if (*p == L'<' && !wcsncmp(p, L"<mxCell", 7))
        {
            const wchar_t *end = p;
            while (*end && *end != L'>') end++;
            wchar_t raw[QD_MAXTEXT * 2], txt[QD_MAXTEXT];
            AttrGet(p + 7, (int)(end - p - 7), L"value", raw, (int)(sizeof(raw) / sizeof(raw[0])));
            XDecode(raw, txt, QD_MAXTEXT);

            wchar_t idbuf[48] = L"", src[48] = L"", tgt[48] = L"";
            int isV = 0, isE = 0;
            AttrGet(p + 7, (int)(end - p - 7), L"vertex", raw, 16);
            if (raw[0] == L'1') isV = 1;
            AttrGet(p + 7, (int)(end - p - 7), L"edge", raw, 16);
            if (raw[0] == L'1') isE = 1;
            AttrGet(p + 7, (int)(end - p - 7), L"id", idbuf, 48);
            AttrGet(p + 7, (int)(end - p - 7), L"source", src, 48);
            AttrGet(p + 7, (int)(end - p - 7), L"target", tgt, 48);

            lastNew = -1;
            if (isV)
            {
                if (!txt[0]) wcscpy(txt, L"节点");
                int nid = QdAddNode(&fresh, 0, txt, 1, 40, 40, 120, 56);
                lastNew = (nid > 0) ? QdIndexById(&fresh, nid) : -1;   /* 后面按“下标”用 */
                if (nid > 0 && nids < DR_MAX)
                {
                    wcscpy(ids[nids], idbuf);
                    mapv[nids] = lastNew;
                    nids++;
                }
            }
            else if (isE && src[0] && tgt[0])
            {
                ed = (void *)realloc(ed, sizeof(*ed) * (size_t)(ned + 1));
                wcscpy(ed[ned].s, src);
                wcscpy(ed[ned].t, tgt);
                ned++;
            }
            p = *end ? end + 1 : end;
            continue;
        }
        if (*p == L'<' && !wcsncmp(p, L"<mxGeometry", 11) && lastNew >= 0)
        {
            const wchar_t *end = p;
            while (*end && *end != L'>') end++;
            wchar_t raw[QD_MAXTEXT * 2];
            int x = 40, y = 40, ww = 120, hh = 56;
            if (AttrGet(p + 11, (int)(end - p - 11), L"x", raw, 64)) x = (int)wcstol(raw, NULL, 10);
            if (AttrGet(p + 11, (int)(end - p - 11), L"y", raw, 64)) y = (int)wcstol(raw, NULL, 10);
            if (AttrGet(p + 11, (int)(end - p - 11), L"width", raw, 64)) ww = (int)wcstol(raw, NULL, 10);
            if (AttrGet(p + 11, (int)(end - p - 11), L"height", raw, 64)) hh = (int)wcstol(raw, NULL, 10);
            QdNode *nd = (lastNew >= 0 && lastNew < fresh.n) ? &fresh.nd[lastNew] : NULL;
            if (!nd) { p = *end ? end + 1 : end; continue; }
            nd->x = x; nd->y = y;
            nd->w = ww < 40 ? 40 : ww;
            nd->h = hh < 24 ? 24 : hh;
            p = *end ? end + 1 : end;
            continue;
        }
        p++;
    }

    for (int i = 0; i < ned; i++)
    {
        int fi = -1, ti = -1;
        for (int k = 0; k < nids; k++)
        {
            if (!wcscmp(ids[k], ed[i].s)) fi = mapv[k];
            if (!wcscmp(ids[k], ed[i].t)) ti = mapv[k];
        }
        if (fi >= 0 && ti >= 0)
            QdAddEdge(&fresh, fresh.nd[fi].id, fresh.nd[ti].id, 0, L"");
    }
    free(ed);
    free(w);

    if (!fresh.n) { QdFree(&fresh); return 0; }

    /* .drawio 自带坐标，原样保留，只把跑到画布外面的收回来 */
    for (int i = 0; i < fresh.n; i++)
    {
        QdNode *x = &fresh.nd[i];
        if (x->x < 8) x->x = 8;
        if (x->y < 8) x->y = 8;
        if (x->x > 760) x->x = 760;
        if (x->y > 460) x->y = 460;
    }

    QdFree(d);
    *d = fresh;
    return 1;
}

/* ---------- 2.6 导图 → 幻灯大纲 ---------- */

static int QdParentOfId(const Qd *d, int id)
{
    for (int i = 0; i < d->n; i++) if (d->nd[i].id == id) return d->nd[i].parent;
    return 0;
}

int QdOutlineSlides(const Qd *d, QSl *s)
{
    if (!d || !s || d->kind != 1 || d->n <= 0) return 0;

    int root = -1;
    for (int i = 0; i < d->n; i++) if (!d->nd[i].parent) { root = i; break; }
    if (root < 0) root = 0;
    int rootId = d->nd[root].id;

    QSlInit(s);
    QSlSetText(s, 0, 0, d->nd[root].text);

    int branches = 0;
    for (int i = 0; i < d->n; i++) if (d->nd[i].parent == rootId) branches++;
    wchar_t sub[80];
    swprintf(sub, 80, L"一级分支 %d 条 · 节点 %d 个", branches, d->n);
    QSlSetText(s, 0, 1, sub);

    for (int i = 0; i < d->n && s->np < QSL_MAXPAGE; i++)
    {
        if (d->nd[i].parent != rootId) continue;
        int bid = d->nd[i].id;
        int pg = QSlAddPage(s, s->np - 1);
        if (pg < 0) break;
        QSlSetText(s, pg, 0, d->nd[i].text);

        wchar_t body[4096];
        int bn = 0;
        body[0] = 0;
        for (int j = 0; j < d->n; j++)
        {
            if (d->nd[j].id == bid) continue;
            int p = d->nd[j].parent, depth = 0, guard = 0;
            if (!p) continue;
            while (p && p != bid && guard++ <= d->n) { depth++; p = QdParentOfId(d, p); }
            if (p != bid) continue;      /* 不是这一支的 */

            wchar_t line[QD_MAXTEXT + 24];
            int k = 0;
            line[k++] = L'\u00b7'; line[k++] = L' ';
            for (int sp = 0; sp < depth * 2; sp++) { if (k < QD_MAXTEXT + 20) line[k++] = L' '; }
            const wchar_t *tx = d->nd[j].text;
            for (int q = 0; tx[q] && k < QD_MAXTEXT + 20; q++) line[k++] = tx[q];
            line[k] = 0;
            if (bn + k + 1 >= 4090) break;
            if (bn) body[bn++] = L'\n';
            for (int q = 0; q <= k && bn < 4090; q++) body[bn++] = line[q];
            bn--;                        /* 别把行尾的 0 吞进内容 */
        }
        QSlSetText(s, pg, 1, body);
    }

    s->dirty = 1;
    return s->np;
}
