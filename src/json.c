/*
 * json.c - JSON 读写（Quiddre Officer 0.9.9）
 */
#ifndef CP_936
#define CP_936 936
#endif

#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <wchar.h>
#include "qref.h"
#include "json.h"

/* ================= 输出 ================= */

typedef struct { char *p; int n, cap; } JB;

static void JBInit(JB *b) { b->p = NULL; b->n = b->cap = 0; }
static void JBFree(JB *b) { free(b->p); b->p = NULL; b->n = b->cap = 0; }

static void JBNeed(JB *b, int extra)
{
    if (b->p && b->n + extra + 1 <= b->cap) return;
    int nc = b->cap ? b->cap : 8192;
    while (nc < b->n + extra + 1) nc *= 2;
    char *np = (char *)realloc(b->p, (size_t)nc);
    if (!np) return;
    b->p = np;
    b->cap = nc;
}

static void JBs(JB *b, const char *s)
{
    int l = (int)strlen(s);
    JBNeed(b, l);
    if (!b->p) return;
    memcpy(b->p + b->n, s, (size_t)l);
    b->n += l;
    b->p[b->n] = 0;
}

static void JBw(JB *b, const wchar_t *s, int n)
{
    if (n <= 0) return;
    int len = WideCharToMultiByte(CP_UTF8, 0, s, n, NULL, 0, NULL, NULL);
    if (len <= 0) return;
    JBNeed(b, len);
    if (!b->p) return;
    WideCharToMultiByte(CP_UTF8, 0, s, n, b->p + b->n, len, NULL, NULL);
    b->n += len;
    b->p[b->n] = 0;
}

/* 字符串字面量（带转义） */
static void JStr(JB *b, const wchar_t *s, int n)
{
    JBs(b, "\"");
    for (int i = 0; i < n; i++)
    {
        wchar_t c = s[i];
        if (c == L'"') JBs(b, "\\\"");
        else if (c == L'\\') JBs(b, "\\\\");
        else if (c == L'\n') JBs(b, "\\n");
        else if (c == L'\r') JBs(b, "\\r");
        else if (c == L'\t') JBs(b, "\\t");
        else if (c < 0x20)
        {
            char t[8];
            snprintf(t, sizeof(t), "\\u%04x", (unsigned)c);
            JBs(b, t);
        }
        else JBw(b, &c, 1);
    }
    JBs(b, "\"");
}

/* ================= 文件 ================= */

static int JUtf8Strict(const unsigned char *b, int n)
{
    int i = 0;
    while (i < n)
    {
        unsigned c = b[i];
        if (c < 0x80) { i++; continue; }
        int need;
        if ((c & 0xE0) == 0xC0) need = 1;
        else if ((c & 0xF0) == 0xE0) need = 2;
        else if ((c & 0xF8) == 0xF0) need = 3;
        else return 0;
        if (i + need >= n) return 0;
        for (int k = 1; k <= need; k++)
            if ((b[i + k] & 0xC0) != 0x80) return 0;
        i += need + 1;
    }
    return 1;
}

static wchar_t *JReadAll(const wchar_t *path, int *outN)
{
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    DWORD sz = GetFileSize(h, NULL);
    if (sz > 64u * 1024u * 1024u) { CloseHandle(h); return NULL; }
    if (sz == 0) { CloseHandle(h); wchar_t *e0 = (wchar_t *)malloc(sizeof(wchar_t)); if (!e0) return NULL; e0[0] = 0; *outN = 0; return e0; }

    unsigned char *b = (unsigned char *)malloc(sz);
    if (!b) { CloseHandle(h); return NULL; }
    DWORD got = 0;
    if (!ReadFile(h, b, sz, &got, NULL) || got != sz) { CloseHandle(h); free(b); return NULL; }
    CloseHandle(h);

    wchar_t *w = NULL;
    int n = 0;

    if (got >= 2 && b[0] == 0xFF && b[1] == 0xFE)
    {
        n = (int)(got - 2) / 2;
        w = (wchar_t *)malloc(((size_t)n + 1) * sizeof(wchar_t));
        if (w) memcpy(w, b + 2, (size_t)n * sizeof(wchar_t));
    }
    else
    {
        int off = (got >= 3 && b[0] == 0xEF && b[1] == 0xBB && b[2] == 0xBF) ? 3 : 0;
        const unsigned char *p = b + off;
        int pn = (int)got - off;
        unsigned cp = JUtf8Strict(p, pn) ? CP_UTF8 : CP_936;
        int len = MultiByteToWideChar(cp, 0, (const char *)p, pn, NULL, 0);
        if (len > 0)
        {
            w = (wchar_t *)malloc(((size_t)len + 1) * sizeof(wchar_t));
            if (w) MultiByteToWideChar(cp, 0, (const char *)p, pn, w, len);
            n = len;
        }
    }
    free(b);
    if (!w) return NULL;
    if (n < 0) n = 0;
    w[n] = 0;
    *outN = n;
    return w;
}

static int JWriteAll(const wchar_t *path, const char *s, int n)
{
    HANDLE h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    DWORD w = 0;
    BOOL ok = WriteFile(h, s, (DWORD)n, &w, NULL);
    CloseHandle(h);
    return (ok && (int)w == n) ? 1 : 0;
}

/* ================= 导出表格 ================= */

/* 首行能不能当表头：非空、无重复、每格都不带分隔符 */
static int HeaderOK(const QRef *s)
{
    if (s->rows < 2) return 0;
    for (int c = 0; c < s->cols; c++)
    {
        const wchar_t *t = QRefCell(s, 0, c);
        if (!t || !t[0]) return 0;
        for (int k = 0; c > 0 && k < c; k++)
            if (wcscmp(QRefCell(s, 0, k), t) == 0) return 0;
    }
    return 1;
}

int JsonSaveSheet(const QRef *s, const wchar_t *path)
{
    JB b;
    JBInit(&b);

    int head = HeaderOK(s);
    int r0 = head ? 1 : 0;

    JBs(&b, "[\n");
    for (int r = r0; r < s->rows; r++)
    {
        JBs(&b, "  ");
        if (head) JBs(&b, "{");
        else JBs(&b, "[");

        int first = 1;
        for (int c = 0; c < s->cols; c++)
        {
            if (!first) JBs(&b, ", ");
            first = 0;

            if (head)
            {
                JStr(&b, QRefCell(s, 0, c), (int)wcslen(QRefCell(s, 0, c)));
                JBs(&b, ": ");
            }

            int imgl = 0;
            const unsigned char *img = QRefCellImagePtr(s, r, c, &imgl);
            if (img && imgl > 0) { JBs(&b, "\""); JBw(&b, L"（图片）", 4); JBs(&b, "\""); }
            else
            {
                const wchar_t *t = QRefCell(s, r, c);
                JStr(&b, t, (int)wcslen(t));
            }
        }

        JBs(&b, head ? "}" : "]");
        JBs(&b, (r + 1 < s->rows) ? ",\n" : "\n");
    }
    JBs(&b, "]\n");

    int ok = JWriteAll(path, b.p ? b.p : "[]\n", b.n);
    JBFree(&b);
    return ok;
}

/* ================= 解析 ================= */

typedef struct JV JV;
struct JV {
    int   k;              /* 0 null 1 bool 2 num 3 str 4 arr 5 obj */
    int   b;
    double num;
    wchar_t *s;
    int   slen;
    JV  **it; int n, cap;
    wchar_t **key; JV **val; int nk, capk;
};

typedef struct { const wchar_t *p; int n, i; int bad; } JP;

static JV *JNew(int k)
{
    JV *v = (JV *)calloc(1, sizeof(JV));
    if (v) v->k = k;
    return v;
}

static void JFree(JV *v)
{
    if (!v) return;
    free(v->s);
    for (int i = 0; i < v->n; i++) JFree(v->it[i]);
    free(v->it);
    for (int i = 0; i < v->nk; i++) { free(v->key[i]); JFree(v->val[i]); }
    free(v->key);
    free(v->val);
    free(v);
}

static void SkipWs(JP *p)
{
    while (p->i < p->n)
    {
        wchar_t c = p->p[p->i];
        if (c == L' ' || c == L'\t' || c == L'\r' || c == L'\n') p->i++;
        else break;
    }
}

static int HexV(wchar_t c)
{
    if (c >= L'0' && c <= L'9') return c - L'0';
    if (c >= L'a' && c <= L'f') return c - L'a' + 10;
    if (c >= L'A' && c <= L'F') return c - L'A' + 10;
    return -1;
}

static wchar_t *ParseStr(JP *p, int *outLen)
{
    if (p->i >= p->n || p->p[p->i] != L'"') { p->bad = 1; return NULL; }
    p->i++;
    int cap = 64, n = 0;
    wchar_t *s = (wchar_t *)malloc((size_t)cap * sizeof(wchar_t));
    if (!s) { p->bad = 1; return NULL; }

    while (p->i < p->n)
    {
        wchar_t c = p->p[p->i++];
        if (c == L'"') break;
        if (c == L'\\')
        {
            if (p->i >= p->n) break;
            wchar_t e = p->p[p->i++];
            if (e == L'n') c = L'\n';
            else if (e == L'r') c = L'\r';
            else if (e == L't') c = L'\t';
            else if (e == L'b') c = L'\b';
            else if (e == L'f') c = L'\f';
            else if (e == L'u')
            {
                int v = 0;
                for (int k = 0; k < 4 && p->i < p->n; k++)
                {
                    int h = HexV(p->p[p->i]);
                    if (h < 0) break;
                    v = v * 16 + h;
                    p->i++;
                }
                c = (wchar_t)v;
                /* 代理对 */
                if (v >= 0xD800 && v <= 0xDBFF && p->i + 1 < p->n &&
                    p->p[p->i] == L'\\' && p->p[p->i + 1] == L'u')
                {
                    int save = p->i;
                    p->i += 2;
                    int v2 = 0;
                    for (int k = 0; k < 4 && p->i < p->n; k++)
                    {
                        int h = HexV(p->p[p->i]);
                        if (h < 0) break;
                        v2 = v2 * 16 + h;
                        p->i++;
                    }
                    if (v2 >= 0xDC00 && v2 <= 0xDFFF)
                    {
                        unsigned cp = 0x10000u + (((unsigned)v - 0xD800u) << 10) + ((unsigned)v2 - 0xDC00u);
                        c = (wchar_t)cp;
                    }
                    else p->i = save;
                }
            }
            else c = e;
        }
        if (n + 2 >= cap)
        {
            cap *= 2;
            wchar_t *ns = (wchar_t *)realloc(s, (size_t)cap * sizeof(wchar_t));
            if (!ns) break;
            s = ns;
        }
        s[n++] = c;
    }
    if (s) s[n] = 0;
    *outLen = n;
    return s;
}

/* 跳过值（不知道类型时用） */
static void SkipVal(JP *p);

static JV *ParseVal(JP *p, int depth)
{
    if (depth > 64) { p->bad = 1; return NULL; }
    SkipWs(p);
    if (p->i >= p->n) { p->bad = 1; return NULL; }
    wchar_t c = p->p[p->i];

    if (c == L'"')
    {
        JV *v = JNew(3);
        int n = 0;
        v->s = ParseStr(p, &n);
        v->slen = n;
        if (!v->s) { JFree(v); p->bad = 1; return NULL; }
        return v;
    }
    if (c == L'{')
    {
        JV *v = JNew(5);
        p->i++;
        while (p->i < p->n)
        {
            SkipWs(p);
            if (p->i < p->n && p->p[p->i] == L'}') { p->i++; break; }
            int kn = 0;
            wchar_t *k = ParseStr(p, &kn);
            if (!k) { JFree(v); p->bad = 1; return NULL; }
            SkipWs(p);
            if (p->i < p->n && p->p[p->i] == L':') p->i++;
            JV *val = ParseVal(p, depth + 1);
            if (!val) { free(k); JFree(v); p->bad = 1; return NULL; }
            if (v->nk + 1 > v->capk)
            {
                v->capk = v->capk ? v->capk * 2 : 8;
                v->key = (wchar_t **)realloc(v->key, (size_t)v->capk * sizeof(wchar_t *));
                v->val = (JV **)realloc(v->val, (size_t)v->capk * sizeof(JV *));
            }
            v->key[v->nk] = k;
            v->val[v->nk] = val;
            v->nk++;
            SkipWs(p);
            if (p->i < p->n && p->p[p->i] == L',') { p->i++; continue; }
            if (p->i < p->n && p->p[p->i] == L'}') { p->i++; break; }
            break;
        }
        return v;
    }
    if (c == L'[')
    {
        JV *v = JNew(4);
        p->i++;
        while (p->i < p->n)
        {
            SkipWs(p);
            if (p->i < p->n && p->p[p->i] == L']') { p->i++; break; }
            JV *it = ParseVal(p, depth + 1);
            if (!it) { JFree(v); p->bad = 1; return NULL; }
            if (v->n + 1 > v->cap)
            {
                v->cap = v->cap ? v->cap * 2 : 16;
                v->it = (JV **)realloc(v->it, (size_t)v->cap * sizeof(JV *));
            }
            v->it[v->n++] = it;
            SkipWs(p);
            if (p->i < p->n && p->p[p->i] == L',') { p->i++; continue; }
            if (p->i < p->n && p->p[p->i] == L']') { p->i++; break; }
            break;
        }
        return v;
    }
    if (c == L't' && p->i + 4 <= p->n)
    {
        JV *v = JNew(1);
        v->b = 1;
        p->i += 4;
        return v;
    }
    if (c == L'f' && p->i + 5 <= p->n)
    {
        JV *v = JNew(1);
        v->b = 0;
        p->i += 5;
        return v;
    }
    if (c == L'n' && p->i + 4 <= p->n)
    {
        p->i += 4;
        return JNew(0);
    }
    /* 数字 */
    {
        int st = p->i;
        if (p->i < p->n && (p->p[p->i] == L'-' || p->p[p->i] == L'+')) p->i++;
        while (p->i < p->n)
        {
            wchar_t d = p->p[p->i];
            if ((d >= L'0' && d <= L'9') || d == L'.' || d == L'e' || d == L'E' || d == L'-' || d == L'+') p->i++;
            else break;
        }
        if (p->i == st) { p->bad = 1; return NULL; }
        JV *v = JNew(2);
        /* 手写转 double，不依赖 atof 的 locale */
        {
            int neg = 0, i = st;
            double x = 0;
            if (p->p[i] == L'-') { neg = 1; i++; }
            else if (p->p[i] == L'+') i++;
            while (i < p->i && p->p[i] >= L'0' && p->p[i] <= L'9') { x = x * 10 + (p->p[i] - L'0'); i++; }
            if (i < p->i && p->p[i] == L'.')
            {
                i++;
                double f = 0.1;
                while (i < p->i && p->p[i] >= L'0' && p->p[i] <= L'9') { x += (p->p[i] - L'0') * f; f *= 0.1; i++; }
            }
            v->num = neg ? -x : x;
        }
        return v;
    }
}

static void SkipVal(JP *p)
{
    JFree(ParseVal(p, 0));
}

/* 数字格式化：整数不带小数点 */
static void NumStr(wchar_t *out, int cap, double v)
{
    long long iv = (long long)v;
    if ((double)iv == v) { swprintf(out, (size_t)cap, L"%lld", iv); return; }
    swprintf(out, (size_t)cap, L"%.10g", v);
}

static void ValStr(const JV *v, wchar_t *out, int cap)
{
    if (!v) { out[0] = 0; return; }
    if (v->k == 0) { out[0] = 0; out[1] = 0; return; }
    if (v->k == 1) { wcscpy(out, v->b ? L"true" : L"false"); return; }
    if (v->k == 2) { NumStr(out, cap, v->num); return; }
    if (v->k == 3) { wcsncpy(out, v->s, (size_t)cap - 1); out[cap - 1] = 0; return; }
    if (v->k == 4) { wcscpy(out, L"[…]"); return; }
    wcscpy(out, L"{…}");
}

/* ================= 导入 ================= */

#define JMAXROW 2000
#define JMAXCOL 32

static int FitRows(int r) { return r < 1 ? 1 : (r > JMAXROW ? JMAXROW : r); }
static int FitCols(int c) { return c < 1 ? 1 : (c > JMAXCOL ? JMAXCOL : c); }

int JsonLoadSheet(QRef *s, const wchar_t *path)
{
    int n = 0;
    wchar_t *t = JReadAll(path, &n);
    if (!t) return 0;
    if (n <= 0) { free(t); QRefReset(s, 1, 1); return 1; }   /* 0 字节 json 给一个 1x1 空格子 */

    JP p;
    p.p = t;
    p.n = n;
    p.i = 0;
    p.bad = 0;

    JV *root = ParseVal(&p, 0);
    if (!root || p.bad) { JFree(root); free(t); return 0; }

    /* 顶层对象但没有数组：退成键值两列 */
    if (root->k == 5)
    {
        int hasArr = 0;
        for (int i = 0; i < root->nk; i++) if (root->val[i]->k == 4) { hasArr = 1; break; }

        if (!hasArr)
        {
            int rows = FitRows(root->nk);
            QRefReset(s, rows, 2);
            QRefSetCell(s, 0, 0, L"键");
            QRefSetCell(s, 0, 1, L"值");
            for (int i = 0; i < root->nk && i + 1 < rows; i++)
            {
                wchar_t buf[512];
                QRefSetCell(s, i + 1, 0, root->key[i]);
                ValStr(root->val[i], buf, 512);
                QRefSetCell(s, i + 1, 1, buf);
            }
            JFree(root);
            free(t);
            return 1;
        }

        /* 第一个数组当数据源 */
        JV *arr = NULL;
        for (int i = 0; i < root->nk; i++) if (root->val[i]->k == 4) { arr = root->val[i]; break; }
        JV *keep = arr;
        int objMode = 0, arrMode = 0;
        for (int i = 0; i < keep->n; i++)
        {
            if (keep->it[i]->k == 5) objMode = 1;
            else if (keep->it[i]->k == 4) arrMode = 1;
        }

        if (objMode)
        {
            /* 列名 = 所有 key 并集，按首次出现顺序 */
            wchar_t *cols[JMAXCOL];
            int ncol = 0;
            for (int i = 0; i < keep->n && ncol < JMAXCOL; i++)
            {
                JV *o = keep->it[i];
                if (o->k != 5) continue;
                for (int k = 0; k < o->nk && ncol < JMAXCOL; k++)
                {
                    int dup = 0;
                    for (int q = 0; q < ncol; q++) if (wcscmp(cols[q], o->key[k]) == 0) { dup = 1; break; }
                    if (!dup) cols[ncol++] = o->key[k];
                }
            }
            int rows = FitRows(keep->n + 1);
            QRefReset(s, rows, FitCols(ncol));
            for (int c = 0; c < ncol && c < JMAXCOL; c++) QRefSetCell(s, 0, c, cols[c]);
            for (int i = 0; i < keep->n && i + 1 < rows; i++)
            {
                JV *o = keep->it[i];
                if (o->k != 5) continue;
                for (int k = 0; k < o->nk; k++)
                {
                    int c = -1;
                    for (int q = 0; q < ncol; q++) if (wcscmp(cols[q], o->key[k]) == 0) { c = q; break; }
                    if (c < 0) continue;
                    wchar_t buf[1024];
                    ValStr(o->val[k], buf, 1024);
                    QRefSetCell(s, i + 1, c, buf);
                }
            }
            JFree(root);
            free(t);
            return 1;
        }

        if (arrMode)
        {
            int ncol = 0;
            for (int i = 0; i < keep->n; i++) if (keep->it[i]->n > ncol) ncol = keep->it[i]->n;
            int rows = FitRows(keep->n);
            QRefReset(s, rows, FitCols(ncol));
            for (int i = 0; i < keep->n && i < rows; i++)
            {
                JV *a = keep->it[i];
                for (int c = 0; c < a->n && c < JMAXCOL; c++)
                {
                    wchar_t buf[1024];
                    ValStr(a->it[c], buf, 1024);
                    QRefSetCell(s, i, c, buf);
                }
            }
            JFree(root);
            free(t);
            return 1;
        }
    }

    if (root->k == 4)
    {
        /* 判定：对象 / 数组 / 标量 */
        int objMode = 0, arrMode = 0;
        for (int i = 0; i < root->n; i++)
        {
            if (root->it[i]->k == 5) objMode = 1;
            else if (root->it[i]->k == 4) arrMode = 1;
        }

        if (objMode)
        {
            wchar_t *cols[JMAXCOL];
            int ncol = 0;
            for (int i = 0; i < root->n && ncol < JMAXCOL; i++)
            {
                JV *o = root->it[i];
                if (o->k != 5) continue;
                for (int k = 0; k < o->nk && ncol < JMAXCOL; k++)
                {
                    int dup = 0;
                    for (int q = 0; q < ncol; q++) if (wcscmp(cols[q], o->key[k]) == 0) { dup = 1; break; }
                    if (!dup) cols[ncol++] = o->key[k];
                }
            }
            int rows = FitRows(root->n + 1);
            QRefReset(s, rows, FitCols(ncol));
            for (int c = 0; c < ncol && c < JMAXCOL; c++) QRefSetCell(s, 0, c, cols[c]);
            for (int i = 0; i < root->n && i + 1 < rows; i++)
            {
                JV *o = root->it[i];
                if (o->k != 5) continue;
                for (int k = 0; k < o->nk; k++)
                {
                    int c = -1;
                    for (int q = 0; q < ncol; q++) if (wcscmp(cols[q], o->key[k]) == 0) { c = q; break; }
                    if (c < 0) continue;
                    wchar_t buf[1024];
                    ValStr(o->val[k], buf, 1024);
                    QRefSetCell(s, i + 1, c, buf);
                }
            }
            JFree(root);
            free(t);
            return 1;
        }

        {
            int ncol = arrMode ? 0 : 1;
            for (int i = 0; i < root->n; i++)
                if (root->it[i]->k == 4 && root->it[i]->n > ncol) ncol = root->it[i]->n;
            int rows = FitRows(root->n);
            QRefReset(s, rows, FitCols(ncol));
            for (int i = 0; i < root->n && i < rows; i++)
            {
                JV *a = root->it[i];
                if (!arrMode)
                {
                    wchar_t buf[1024];
                    ValStr(a, buf, 1024);
                    QRefSetCell(s, i, 0, buf);
                    continue;
                }
                for (int c = 0; c < a->n && c < JMAXCOL; c++)
                {
                    wchar_t buf[1024];
                    ValStr(a->it[c], buf, 1024);
                    QRefSetCell(s, i, c, buf);
                }
            }
            JFree(root);
            free(t);
            return 1;
        }
    }

    /* 单值 */
    {
        wchar_t buf[1024];
        QRefReset(s, 1, 1);
        ValStr(root, buf, 1024);
        QRefSetCell(s, 0, 0, buf);
    }
    JFree(root);
    free(t);
    return 1;
}
