/*
 * md.c - Markdown 读写
 *
 * 0.9.7：.md 不再是「一堆符号」，读进文档视图按标题/列表/引用/代码块/表格/图片排版；
 * 也能把当前文档写回 .md（标题、粗体、列表、表格、图片引用）。
 *
 * 只用 QDoc 公开接口 + 直接改段落字段，不引第三方库，Windows / Linux 同一份源码。
 */
#include "qdoc.h"
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#ifndef QCELL_CH
#define QCELL_CH ((wchar_t)0x0007)
#endif

typedef struct { const wchar_t *s; int n; } Line;

/* ---------------- 读写文件 ---------------- */

static wchar_t *ReadText(const wchar_t *path, int *outLen)
{
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    DWORD sz = GetFileSize(h, NULL);
    if (sz > 64u * 1024u * 1024u) { CloseHandle(h); return NULL; }
    if (sz == 0)
    {
        /* 0 字节：给一个空宽字符串，调用方按空白文档处理 */
        CloseHandle(h);
        wchar_t *e = (wchar_t *)malloc(sizeof(wchar_t));
        if (!e) return NULL;
        e[0] = 0;
        *outLen = 0;
        return e;
    }

    unsigned char *b = (unsigned char *)malloc(sz);
    if (!b) { CloseHandle(h); return NULL; }
    DWORD got = 0;
    BOOL ok = ReadFile(h, b, sz, &got, NULL);
    CloseHandle(h);
    if (!ok || got != sz) { free(b); return NULL; }

    wchar_t *w = NULL;
    int n = 0;

    if (got >= 2 && b[0] == 0xFF && b[1] == 0xFE)
    {
        /* UTF-16LE */
        n = (int)(got - 2) / 2;
        w = (wchar_t *)malloc(((size_t)n + 1) * sizeof(wchar_t));
        if (w) memcpy(w, b + 2, (size_t)n * sizeof(wchar_t));
    }
    else
    {
        int off = (got >= 3 && b[0] == 0xEF && b[1] == 0xBB && b[2] == 0xBF) ? 3 : 0;
        int len = MultiByteToWideChar(CP_UTF8, 0, (const char *)b + off, (int)got - off, NULL, 0);
        if (len > 0)
        {
            w = (wchar_t *)malloc(((size_t)len + 1) * sizeof(wchar_t));
            if (w) MultiByteToWideChar(CP_UTF8, 0, (const char *)b + off, (int)got - off, w, len);
            n = len;
        }
    }

    free(b);
    if (!w) return NULL;
    w[n] = 0;
    *outLen = n;
    return w;
}

static int WriteUtf8(const wchar_t *path, const wchar_t *w, int n)
{
    if (n < 0) n = (int)wcslen(w);
    int len = WideCharToMultiByte(CP_UTF8, 0, w, n, NULL, 0, NULL, NULL);
    if (len < 0) len = 0;
    char *b = (char *)malloc((size_t)len + 3);
    if (!b) return 0;
    int p = 0;
    b[p++] = (char)0xEF; b[p++] = (char)0xBB; b[p++] = (char)0xBF;
    if (len > 0) WideCharToMultiByte(CP_UTF8, 0, w, n, b + p, len, NULL, NULL);
    p += len;

    HANDLE h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) { free(b); return 0; }
    DWORD wrote = 0;
    BOOL ok = WriteFile(h, b, (DWORD)p, &wrote, NULL);
    CloseHandle(h);
    free(b);
    return (ok && wrote == (DWORD)p) ? 1 : 0;
}

/* ---------------- 小工具 ---------------- */

static int IsBlank(wchar_t c) { return c == L' ' || c == L'\t'; }

static int LineStartAt(const Line *l, int k)         /* 行首第 k 列起（0 基） */
{
    return k >= 0 && k < l->n ? l->s[k] : 0;
}

/* 去掉行首缩进，返回缩进列数 */
static int TrimLeft(const Line *l, int *from)
{
    int i = 0;
    while (i < l->n && IsBlank(l->s[i])) i++;
    *from = i;
    return i;
}

/* 去掉行尾空白后的长度 */
static int TrimRight(const Line *l)
{
    int n = l->n;
    while (n > 0 && IsBlank(l->s[n - 1])) n--;
    return n;
}

static int EndsWith(const Line *l, const wchar_t *suf)
{
    int n = TrimRight(l), k = (int)wcslen(suf);
    if (n < k) return 0;
    return wmemcmp(l->s + n - k, suf, (size_t)k) == 0;
}

static int IsFence(const Line *l)
{
    int i = 0;
    TrimLeft(l, &i);
    if (i + 2 >= l->n) return 0;
    wchar_t c = l->s[i];
    if (c != L'`' && c != L'~') return 0;
    if (l->s[i + 1] != c || l->s[i + 2] != c) return 0;
    return 1;
}

/* 分隔线 --- *** ___ */
static int IsRule(const Line *l)
{
    int i = 0, cnt = 0;
    TrimLeft(l, &i);
    if (i >= l->n) return 0;
    wchar_t c = l->s[i];
    if (c != L'-' && c != L'*' && c != L'_') return 0;
    for (int k = i; k < l->n; k++)
    {
        if (IsBlank(l->s[k])) continue;
        if (l->s[k] != c) return 0;
        cnt++;
    }
    return cnt >= 3;
}

/* # 标题，返回级别 1..6，*body 指向标题文字 */
static int HeadLevel(const Line *l, int *body)
{
    int i = 0;
    TrimLeft(l, &i);
    int k = i;
    while (k < l->n && l->s[k] == L'#') k++;
    int lv = k - i;
    if (lv < 1 || lv > 6) return 0;
    if (k < l->n && !IsBlank(l->s[k])) return 0;
    while (k < l->n && IsBlank(l->s[k])) k++;
    *body = k;
    return lv;
}

/* 引用 */
static int QuoteStart(const Line *l, int *body)
{
    int i = 0;
    TrimLeft(l, &i);
    if (i >= l->n || l->s[i] != L'>') return 0;
    i++;
    if (i < l->n && IsBlank(l->s[i])) i++;
    *body = i;
    return 1;
}

/* 列表：无序返回 1，有序返回 2，*body 指向正文 */
static int ListStart(const Line *l, int *body)
{
    int i = 0;
    TrimLeft(l, &i);
    if (i >= l->n) return 0;

    wchar_t c = l->s[i];
    if ((c == L'-' || c == L'*' || c == L'+') && i + 1 < l->n && IsBlank(l->s[i + 1]))
    {
        int k = i + 1;
        while (k < l->n && IsBlank(l->s[k])) k++;
        *body = k;
        return 1;
    }
    if (c >= L'0' && c <= L'9')
    {
        int k = i;
        while (k < l->n && l->s[k] >= L'0' && l->s[k] <= L'9') k++;
        if (k > i && k < l->n && (l->s[k] == L'.' || l->s[k] == L')'))
        {
            int e = k + 1;
            if (e < l->n && IsBlank(l->s[e]))
            {
                while (e < l->n && IsBlank(l->s[e])) e++;
                *body = e;
                return 2;
            }
        }
    }
    return 0;
}

/* 表格：行内有 | 且至少两段 */
static int LooksTable(const Line *l, int *pipecount)
{
    int i = 0, pipes = 0;
    TrimLeft(l, &i);
    if (i >= l->n) return 0;
    for (int k = i; k < l->n; k++) if (l->s[k] == L'|') pipes++;
    if (pipes < 1) return 0;
    if (pipecount) *pipecount = pipes;
    return 1;
}

/* 表格分隔行：|---|---|:--:| */
static int IsTableSep(const Line *l)
{
    int i = 0, dash = 0, other = 0;
    TrimLeft(l, &i);
    if (i >= l->n) return 0;
    for (int k = i; k < l->n; k++)
    {
        wchar_t c = l->s[k];
        if (c == L'-') { dash++; continue; }
        if (c == L'|' || c == L':' || IsBlank(c)) continue;
        other++;
    }
    return dash >= 3 && other == 0;
}

/* 独占一行的图片：![alt](src) */
static int ImageLine(const Line *l, int *altS, int *altE, int *srcS, int *srcE)
{
    int i = 0;
    TrimLeft(l, &i);
    if (i + 1 >= l->n || l->s[i] != L'!' || l->s[i + 1] != L'[') return 0;
    int a = i + 2, b = a;
    while (b < l->n && l->s[b] != L']') b++;
    if (b >= l->n || b + 1 >= l->n || l->s[b + 1] != L'(') return 0;
    int c = b + 2, e = c;
    while (e < l->n && l->s[e] != L')') e++;
    if (e >= l->n) return 0;
    *altS = a; *altE = b; *srcS = c; *srcE = e;
    return 1;
}

/* ---------------- 段内文字（行内标记） ---------------- */

static void FlushRun2(QDoc *d, wchar_t *buf, int *bl, int size, int bold, int italic)
{
    if (*bl <= 0) return;
    d->curSize = size;
    d->curBold = bold;
    d->curUnder = 0;
    d->curItalic = italic;
    QDocInsert(d, buf, *bl, size, bold, 0);
    *bl = 0;
}

static void FlushRun(QDoc *d, wchar_t *buf, int *bl, int size, int bold)
{
    FlushRun2(d, buf, bl, size, bold, 0);
}

/* 把带 **粗体** `代码` [链接](url) 的一行写进当前段落 */
static void InlineText(QDoc *d, const wchar_t *s, int n, int size, int bold0)
{
    wchar_t buf[8192];
    int bl = 0, i = 0, b = bold0, it = 0;

    while (i < n)
    {
        wchar_t c = s[i];

        if (c == L'\\' && i + 1 < n)
        {
            if (bl < 8000) buf[bl++] = s[i + 1];
            i += 2;
            continue;
        }
        if ((c == L'*' || c == L'_') && i + 1 < n && s[i + 1] == c)
        {
            FlushRun2(d, buf, &bl, size, b, it);
            b = b ? 0 : 1;
            i += 2;
            continue;
        }
        if (c == L'*' || c == L'_')                              /* 1.2：单星号 = 斜体 */
        {
            FlushRun2(d, buf, &bl, size, b, it);
            it = it ? 0 : 1;
            i++;
            continue;
        }
        if (c == L'`') { i++; continue; }                        /* 行内代码：去标记留文字 */
        if (c == L'~' && i + 1 < n && s[i + 1] == L'~') { i += 2; continue; }

        if (c == L'!' && i + 1 < n && s[i + 1] == L'[')          /* 行内图：留 alt */
        {
            int a = i + 2, e = a;
            while (e < n && s[e] != L']') e++;
            if (e < n)
            {
                for (int q = a; q < e && bl < 8000; q++) buf[bl++] = s[q];
                while (e < n && s[e] != L')') e++;
                i = (e < n) ? e + 1 : n;
                continue;
            }
        }
        if (c == L'[')                                           /* [文字](url) */
        {
            int a = i + 1, e = a;
            while (e < n && s[e] != L']') e++;
            if (e < n && e + 1 < n && s[e + 1] == L'(')
            {
                int f = e + 2;
                while (f < n && s[f] != L')') f++;
                if (f < n)
                {
                    for (int q = a; q < e && bl < 8000; q++) buf[bl++] = s[q];
                    i = f + 1;
                    continue;
                }
            }
        }
        if (c == L'<')                                           /* 行内 HTML 标签 */
        {
            int e = i + 1;
            while (e < n && s[e] != L'>') e++;
            if (e < n && e > i + 1) { i = e + 1; continue; }
        }

        if (bl < 8000) buf[bl++] = c;
        i++;
    }
    FlushRun2(d, buf, &bl, size, b, it);
}

/* ---------------- 段落构建 ---------------- */

/* 收尾上一段、开一段新的；first=1 表示当前空段可直接写 */
static void NextPara(QDoc *d, int *first)
{
    if (*first) { *first = 0; return; }
    int last = d->npar - 1;
    if (last < 0) return;
    d->pos = d->anchor = QDocOffset(d, last, d->paras[last].len);
    QDocSplitPara(d);
}

static void SetPara(QDoc *d, int par, int indent, int sb, int sa)
{
    if (par < 0 || par >= d->npar) return;
    d->paras[par].indent = indent;
    d->paras[par].sb = sb;
    d->paras[par].sa = sa;
}

static void AddEmpty(QDoc *d, int *first, int size)
{
    NextPara(d, first);
    int par = d->npar - 1;
    d->curSize = size > 0 ? size : 12;
    d->curBold = 0;
    QDocInsert(d, L"", 0, d->curSize, 0, 0);
    SetPara(d, par, 0, 0, 6);
}

static void AddText2(QDoc *d, int *first, const wchar_t *s, int n, int size, int bold,
                     int indent, int list, int sb, int sa)
{
    NextPara(d, first);
    int par = d->npar - 1;
    InlineText(d, s, n, size, bold);
    if (d->paras[par].len == 0)
    {
        d->curSize = size; d->curBold = bold;
        QDocInsert(d, L" ", 1, size, bold, 0);
    }
    SetPara(d, par, indent, sb, sa);
    d->paras[par].list = list;
}

static void AddText(QDoc *d, int *first, const wchar_t *s, int n, int size, int bold, int indent, int sb, int sa)
{
    AddText2(d, first, s, n, size, bold, indent, 0, sb, sa);
}

/* ---------------- 表格 ---------------- */

static int AddTableCell(wchar_t *buf, int bl, const wchar_t *s, int n, int first)
{
    /* 裁掉单元格两端空白 */
    int a = 0, b = n;
    while (a < b && IsBlank(s[a])) a++;
    while (b > a && IsBlank(s[b - 1])) b--;
    if (!first && bl < 4000) buf[bl++] = QCELL_CH;
    for (int i = a; i < b && bl < 4000; i++) buf[bl++] = s[i];
    return bl;
}

static int AddTable(QDoc *d, const Line *L, int nl, int i, int *first)
{
    int r0 = i, r1 = i;
    while (r1 + 1 < nl && L[r1 + 1].n > 0 && LooksTable(&L[r1 + 1], NULL)) r1++;

    int skipSep = (r0 + 1 <= r1 && IsTableSep(&L[r0 + 1])) ? 1 : 0;

    int rows = (r1 - r0 + 1) - skipSep;
    if (rows < 1) return r0 + 1;

    int cols = 1;
    for (int k = r0; k <= r1; k++)
    {
        if (skipSep && k == r0 + 1) continue;
        const Line *l = &L[k];
        int a = 0;
        TrimLeft(l, &a);
        int n = TrimRight(l);
        if (a < n && l->s[a] == L'|') a++;
        if (n > a && l->s[n - 1] == L'|') n--;
        int cnt = 1;
        for (int q = a; q < n; q++) if (l->s[q] == L'|') cnt++;
        if (cnt > cols) cols = cnt;
    }
    if (cols > QTBL_MAXCOL) cols = QTBL_MAXCOL;
    if (rows > 64) rows = 64;

    NextPara(d, first);
    int cp, co;
    QDocLocate(d, d->pos, &cp, &co);

    int tid = QDocInsertTable(d, rows, cols);
    if (tid < 0) return r0 + 1;

    int r = 0;
    for (int k = r0; k <= r1 && r < rows; k++)
    {
        if (skipSep && k == r0 + 1) continue;

        const Line *l = &L[k];
        int a = 0;
        TrimLeft(l, &a);
        int n = TrimRight(l);
        if (a < n && l->s[a] == L'|') a++;
        if (n > a && l->s[n - 1] == L'|') n--;

        wchar_t buf[4096];
        int bl = 0, c = 0, st = a;
        for (int q = a; q <= n; q++)
        {
            if (q == n || l->s[q] == L'|')
            {
                if (c < cols) bl = AddTableCell(buf, bl, l->s + st, q - st, c == 0);
                c++;
                st = q + 1;
            }
        }
        while (c < cols && bl < 4000) { buf[bl++] = QCELL_CH; c++; }

        int par = cp + 1 + r;
        QDocRowSetText(d, par, buf, bl);
        d->paras[par].sb = 2;
        d->paras[par].sa = 2;
        r++;
    }

    /* 让下一段落在表格后面（表行不能直接拆） */
    int last = QDocTableEnd(d, cp + 1);
    if (last >= 0 && last < d->npar)
    {
        int si = d->paras[last].inTable, st = d->paras[last].tbl, sr = d->paras[last].row;
        d->paras[last].inTable = 0;
        d->pos = d->anchor = QDocOffset(d, last, d->paras[last].len);
        QDocSplitPara(d);
        d->paras[last].inTable = si;
        d->paras[last].tbl = st;
        d->paras[last].row = sr;
        int np = last + 1;
        if (np < d->npar)
        {
            d->paras[np].inTable = 0;
            d->paras[np].tbl = -1;
            d->paras[np].row = 0;
        }
    }
    *first = 1;
    return r1 + 1;
}

/* ---------------- 图片块 ---------------- */

static int AddImage(QDoc *d, const wchar_t *dir, const Line *l, int *first, int size)
{
    int as, ae, ss, se;
    if (!ImageLine(l, &as, &ae, &ss, &se)) return 0;

    if (se - ss > 0 && !(l->s[ss] == L'h' && se - ss > 4 && l->s[ss + 1] == L't'))
    {
        wchar_t path[MAX_PATH * 2];
        int pl = 0;
        if (l->s[ss] != L'/' && l->s[ss] != L'\\' && dir && dir[0])
        {
            for (int i = 0; dir[i] && pl < MAX_PATH * 2 - 4; i++) path[pl++] = dir[i];
        }
        for (int i = ss; i < se && pl < MAX_PATH * 2 - 2; i++) path[pl++] = l->s[i];
        path[pl] = 0;

        int w = 0, h = 0;
        if (QDocImgProbe(path, &w, &h))
        {
            NextPara(d, first);
            int par = d->npar - 1;
            int before = d->paras[par].len;
            if (QDocInsertImage(d, path, w, h) > 0)
            {
                SetPara(d, par, 0, 4, 4);
                (void)before;
                return 1;
            }
        }
    }

    /* 加载不到就退化成 alt 文字 */
    if (ae > as) AddText(d, first, l->s + as, ae - as, size, 0, 0, 2, 2);
    return 1;
}

/* ---------------- 入口 ---------------- */

int MdLoad(QDoc *d, const wchar_t *path)
{
    int n = 0;
    wchar_t *t = ReadText(path, &n);
    if (!t) return 0;
    if (n <= 0) { free(t); QDocClear(d); return 1; }   /* 0 字节文件当空白文档打开，不报错 */

    /* 拆行 */
    Line *ls = (Line *)malloc(((size_t)n + 1) * sizeof(Line));
    if (!ls) { free(t); return 0; }
    int nl = 0, st = 0;
    for (int i = 0; i <= n; i++)
    {
        if (i == n || t[i] == L'\n')
        {
            int e = i;
            if (e > st && t[e - 1] == L'\r') e--;
            ls[nl].s = t + st;
            ls[nl].n = e - st;
            nl++;
            st = i + 1;
        }
    }

    /* 图片相对路径的基准目录 */
    wchar_t dir[MAX_PATH * 2];
    int dl = 0;
    {
        int li = 0;
        for (int i = 0; path[i]; i++)
        {
            if (path[i] == L'/' || path[i] == L'\\') li = i;
            if (i < MAX_PATH * 2 - 3) { dir[i] = path[i]; dl = i + 1; }
        }
        dir[dl] = 0;
        if (li < dl) dir[li] = 0;
        else dir[0] = 0;
        if (dl > 0 && dir[dl - 1] != L'/' && dir[dl - 1] != L'\\' && dl + 1 < MAX_PATH * 2)
        {
            dir[dl] = L'/';
            dir[dl + 1] = 0;
        }
    }

    QDocClear(d);
    int first = 1, inCode = 0, i = 0;

    while (i < nl)
    {
        Line ln = ls[i];

        if (IsFence(&ln)) { inCode = !inCode; i++; continue; }

        if (inCode)
        {
            int a = 0;
            TrimLeft(&ln, &a);
            wchar_t tmp[4096];
            int tl = 0;
            for (int k = 0; k < 4 && tl < 4000; k++) tmp[tl++] = L' ';
            for (int k = a; k < ln.n && tl < 4000; k++) tmp[tl++] = ln.s[k];
            AddText(d, &first, tmp, tl, 11, 0, 0, 0, 0);
            i++;
            continue;
        }

        if (TrimRight(&ln) == 0) { AddEmpty(d, &first, 12); i++; continue; }

        if (LooksTable(&ln, NULL) && i + 1 < nl && IsTableSep(&ls[i + 1]))
        {
            i = AddTable(d, ls, nl, i, &first);
            continue;
        }

        int body = 0, h = HeadLevel(&ln, &body);
        if (h > 0)
        {
            static const int hs[7] = { 12, 22, 18, 16, 14, 13, 12 };
            static const int hb[7] = { 0, 14, 10, 8, 8, 6, 6 };
            static const int ha[7] = { 0, 6, 5, 4, 3, 2, 2 };
            int e = TrimRight(&ln);
            AddText(d, &first, ln.s + body, e - body, hs[h], 1, 0, hb[h], ha[h]);
            i++;
            continue;
        }

        if (IsRule(&ln)) { AddEmpty(d, &first, 12); i++; continue; }

        int as = 0, ae = 0, ss = 0, se = 0;
        if (ImageLine(&ln, &as, &ae, &ss, &se))
        {
            AddImage(d, dir, &ln, &first, 12);
            i++;
            continue;
        }

        int qb = 0;
        if (QuoteStart(&ln, &qb))
        {
            int e = TrimRight(&ln);
            AddText(d, &first, ln.s + qb, e - qb, 12, 0, 1, 4, 4);
            i++;
            continue;
        }

        int lb = 0, lt = ListStart(&ln, &lb);
        if (lt == 1)
        {
            int e = TrimRight(&ln);
            AddText2(d, &first, ln.s + lb, e - lb, 12, 0, 0, 1, 1, 1);
            i++;
            continue;
        }
        if (lt == 2)
        {
            int e = TrimRight(&ln);
            AddText2(d, &first, ln.s + lb, e - lb, 12, 0, 0, 2, 1, 1);
            i++;
            continue;
        }

        /* 普通段落：合并后续普通行 */
        {
            int e = TrimRight(&ln);
            int a = 0;
            TrimLeft(&ln, &a);
            AddText(d, &first, ln.s + a, e - a, 12, 0, 0, 3, 3);
            i++;
        }
    }

    if (d->npar > 0 && d->paras[d->npar - 1].len == 0 && d->npar > 1) { /* 末尾空段留着 */ }

    free(ls);
    free(t);
    d->pos = d->anchor = 0;
    return 1;
}

/* ---------------- 写回 Markdown ---------------- */

static int AppendW(wchar_t *out, int *ol, int cap, const wchar_t *s)
{
    for (int i = 0; s[i] && *ol < cap - 1; i++) out[(*ol)++] = s[i];
    out[*ol] = 0;
    return 1;
}

static int AppendText2(QDoc *d, wchar_t *out, int *ol, int cap, int par, int wrapBold)
{
    QPara *p = &d->paras[par];
    for (int k = 0; k < p->nrun; k++)
    {
        QRun *r = &p->runs[k];
        if (r->kind == 1)
        {
            AppendW(out, ol, cap, L"![]()");
            continue;
        }
        int bold = wrapBold && r->bold;
        int ital = r->italic;
        if (bold) AppendW(out, ol, cap, L"**");
        if (ital) AppendW(out, ol, cap, L"*");
        for (int q = 0; q < r->len; q++)
        {
            wchar_t c = r->text[q];
            if (c == QCELL_CH) continue;
            if (c == QIMG_CH) continue;
            if (*ol < cap - 1) out[(*ol)++] = c;
        }
        if (ital) AppendW(out, ol, cap, L"*");
        if (bold) AppendW(out, ol, cap, L"**");
    }
    out[*ol] = 0;
    return 1;
}

static int AppendText(QDoc *d, wchar_t *out, int *ol, int cap, int par)
{
    return AppendText2(d, out, ol, cap, par, 1);
}

int MdSave(const QDoc *cd, const wchar_t *path)
{
    QDoc *d = (QDoc *)cd;
    int cap = 1 << 20;
    wchar_t *out = (wchar_t *)malloc((size_t)cap * sizeof(wchar_t));
    if (!out) return 0;
    int ol = 0;
    out[0] = 0;

    int par = 0;
    int numCount = 0;
    while (par < d->npar)
    {
        QPara *p = &d->paras[par];

        if (p->inTable)
        {
            int tid = p->tbl;
            int rows = (tid >= 0 && tid < d->ntbl) ? d->tbls[tid].rows : 1;
            int cols = (tid >= 0 && tid < d->ntbl) ? d->tbls[tid].cols : 1;
            if (rows < 1) rows = 1;
            if (cols < 1) cols = 1;

            for (int r = 0; r < rows && par + r < d->npar; r++)
            {
                QPara *rp = &d->paras[par + r];
                AppendW(out, &ol, cap, L"|");
                for (int c = 0; c < cols; c++)
                {
                    AppendW(out, &ol, cap, L" ");
                    /* 逐个 run 输出该格文字（跳过图片与格分隔符） */
                    int cur = 0;
                    for (int ri = 0; ri < rp->nrun; ri++)
                    {
                        QRun *r = &rp->runs[ri];
                        if (r->kind == 1) continue;
                        for (int q = 0; q < r->len; q++)
                        {
                            wchar_t ch = r->text[q];
                            if (ch == QCELL_CH) { cur++; continue; }
                            if (cur == c && ch != QIMG_CH && ol < cap - 1) out[ol++] = ch;
                        }
                    }
                    out[ol] = 0;
                    AppendW(out, &ol, cap, L" |");
                }
                AppendW(out, &ol, cap, L"\r\n");
                if (r == 0)
                {
                    AppendW(out, &ol, cap, L"|");
                    for (int c = 0; c < cols; c++) AppendW(out, &ol, cap, L" --- |");
                    AppendW(out, &ol, cap, L"\r\n");
                }
            }
            par += rows;
            AppendW(out, &ol, cap, L"\r\n");
            continue;
        }

        if (p->len == 0)
        {
            AppendW(out, &ol, cap, L"\r\n");
            par++;
            continue;
        }

        int size = p->nrun > 0 ? p->runs[0].size : 12;
        int head = 0;
        if (size >= 21) head = 1;
        else if (size >= 17) head = 2;
        else if (size >= 15) head = 3;
        else if (size >= 13) head = 4;

        int allBold = 1;
        for (int k = 0; k < p->nrun; k++)
            if (p->runs[k].kind == 0 && p->runs[k].len > 0 && !p->runs[k].bold) allBold = 0;

        if (head)
        {
            for (int h = 0; h < head; h++) AppendW(out, &ol, cap, L"#");
            AppendW(out, &ol, cap, L" ");
            AppendText2(d, out, &ol, cap, par, 0);   /* 标题本身已加粗，不再包 ** */
        }
        else if (p->list == 1)
        {
            AppendW(out, &ol, cap, L"- ");
            AppendText(d, out, &ol, cap, par);
        }
        else if (p->list == 2)
        {
            wchar_t num[16];
            int nl2 = 0;
            int v = ++numCount;
            wchar_t rev[8];
            int rl = 0;
            if (v <= 0) v = 1;
            while (v > 0 && rl < 8) { rev[rl++] = (wchar_t)(L'0' + v % 10); v /= 10; }
            while (rl > 0) num[nl2++] = rev[--rl];
            num[nl2++] = L'.';
            num[nl2++] = L' ';
            num[nl2] = 0;
            AppendW(out, &ol, cap, num);
            AppendText(d, out, &ol, cap, par);
        }
        else if (p->indent == 1)
        {
            AppendW(out, &ol, cap, L"> ");
            AppendText(d, out, &ol, cap, par);
        }
        else
        {
            AppendText(d, out, &ol, cap, par);
            (void)allBold;
        }
        if (p->list != 2) numCount = 0;
        AppendW(out, &ol, cap, L"\r\n");
        par++;
    }

    int ok = WriteUtf8(path, out, ol);
    free(out);
    return ok;
}
