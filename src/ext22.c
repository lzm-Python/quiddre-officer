/*
 * ext22.c - 2.2 新增格式实现（SYLK / DIF / dBASE / EML / StarOffice 1.x / Lotus 1-2-3）
 *
 * 全用系统调用和已有模型层，零第三方库。文件一律走 CreateFileW，
 * Linux 侧由 platform/linux/shim 提供同名实现。
 */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "qdoc.h"
#include "qref.h"
#include "qsl.h"
#include "oozip.h"
#include "odf.h"
#include "cfb.h"
#include "ext22.h"

#ifndef CP_UTF8
#define CP_UTF8 65001
#endif

/* 大小写不敏感比较（Linux shim 没有 _stricmp，自己写一份） */
static int CIcmp(const char *a, const char *b)
{
    while (*a && *b)
    {
        char ca = (*a >= 'A' && *a <= 'Z') ? (char)(*a - 'A' + 'a') : *a;
        char cb = (*b >= 'A' && *b <= 'Z') ? (char)(*b - 'A' + 'a') : *b;
        if (ca != cb) return (int)(unsigned char)ca - (int)(unsigned char)cb;
        a++; b++;
    }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

static int CIncmp(const char *a, const char *b, int n)
{
    for (int i = 0; i < n; i++)
    {
        char ca = (a[i] >= 'A' && a[i] <= 'Z') ? (char)(a[i] - 'A' + 'a') : a[i];
        char cb = (b[i] >= 'A' && b[i] <= 'Z') ? (char)(b[i] - 'A' + 'a') : b[i];
        if (ca != cb) return (int)(unsigned char)ca - (int)(unsigned char)cb;
        if (!ca) return 0;
    }
    return 0;
}

static char *CStrDup(const char *s)
{
    int n = (int)strlen(s);
    char *p = (char *)malloc((size_t)n + 1);
    if (!p) return NULL;
    memcpy(p, s, (size_t)n + 1);
    return p;
}

/* ================= 基础 IO ================= */

static int RdAll(const wchar_t *p, unsigned char **out, int *outN)
{
    HANDLE h = CreateFileW(p, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    DWORD sz = GetFileSize(h, NULL);
    if (sz == 0) { CloseHandle(h); *out = (unsigned char *)calloc(1, 1); *outN = 0; return 1; }
    if (sz > 96u * 1024u * 1024u) { CloseHandle(h); return 0; }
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

/* ---------- 字节缓冲 ---------- */

typedef struct { unsigned char *p; int n, cap; } EB;

static void EbInit(EB *b) { b->p = NULL; b->n = b->cap = 0; }
static void EbFree(EB *b) { free(b->p); b->p = NULL; b->n = b->cap = 0; }

static void EbNeed(EB *b, int extra)
{
    if (b->p && b->n + extra <= b->cap) return;
    int nc = b->cap ? b->cap : 4096;
    while (nc < b->n + extra) nc *= 2;
    unsigned char *np = (unsigned char *)realloc(b->p, (size_t)nc);
    if (!np) return;
    b->p = np;
    b->cap = nc;
}

static void EbPut(EB *b, const void *p, int n)
{
    if (n <= 0) return;
    EbNeed(b, n);
    if (!b->p) return;
    memcpy(b->p + b->n, p, (size_t)n);
    b->n += n;
}

static void EbStr(EB *b, const char *s) { EbPut(b, s, (int)strlen(s)); }

/* 宽字符 → UTF-8 追加 */
static void EbW(EB *b, const wchar_t *s, int n)
{
    if (!s || n <= 0) return;
    int len = WideCharToMultiByte(CP_UTF8, 0, s, n, NULL, 0, NULL, NULL);
    if (len <= 0) return;
    EbNeed(b, len);
    if (!b->p) return;
    WideCharToMultiByte(CP_UTF8, 0, s, n, (char *)b->p + b->n, len, NULL, NULL);
    b->n += len;
}

/* ---------- 编码判定 ---------- */

static int Utf8Strict(const unsigned char *b, int n)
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

/* 字节 → 宽字符（先试 UTF-8，不行按 GBK） */
static wchar_t *WFromBytes(const unsigned char *b, int n, int *outLen)
{
    if (n <= 0) { *outLen = 0; wchar_t *e = (wchar_t *)malloc(sizeof(wchar_t)); if (e) e[0] = 0; return e; }
    unsigned cp = Utf8Strict(b, n) ? CP_UTF8 : 936u;
    int len = MultiByteToWideChar(cp, 0, (const char *)b, n, NULL, 0);
    if (len <= 0) return NULL;
    wchar_t *w = (wchar_t *)malloc(((size_t)len + 1) * sizeof(wchar_t));
    if (!w) return NULL;
    MultiByteToWideChar(cp, 0, (const char *)b, n, w, len);
    w[len] = 0;
    *outLen = len;
    return w;
}

/* CSS 式 :把宽字符按 UTF-8 拷进静态小缓冲，给 %s 用 */
static void W2U8(const wchar_t *s, char *out, int cap)
{
    if (!s || cap <= 1) { if (cap > 0) out[0] = 0; return; }
    int len = WideCharToMultiByte(CP_UTF8, 0, s, -1, out, cap - 1, NULL, NULL);
    if (len <= 0) out[0] = 0;
}

/* ================= 表格尺寸 ================= */

static void TableSize(QRef *s, int rows, int cols)
{
    if (rows < 24) rows = 24;
    if (cols < 4) cols = 4;
    if (cols > QREF_MAXCOL) cols = QREF_MAXCOL;
    if (rows > 65535) rows = 65535;
    QRefReset(s, rows, cols);
}

static void PutCell(QRef *s, int r, int c, const wchar_t *t, int n)
{
    if (r < 0 || c < 0 || !t || n <= 0) return;
    int rows = s->rows, cols = s->cols;
    if (r >= rows || c >= cols) return;          /* 超界的不塞，省得模型里到处判 */
    QRefSetCell(s, r, c, t);
}

/* ================= SYLK（.slk） ================= */

/* 记录是一行一行，字段用 ';' 分；字符串里也可能出现 ';'，要按引号状态跳过 */
int SlkLoad(QRef *s, const wchar_t *path)
{
    unsigned char *b = NULL;
    int n = 0;
    if (!RdAll(path, &b, &n)) return 0;
    if (n == 0) { free(b); TableSize(s, 24, 4); return 1; }

    /* 先扫一遍尺寸 */
    int maxR = 0, maxC = 0;
    int r = 0, c = 0;
    int inQ = 0;
    int haveY = 0;
    for (int i = 0; i < n; i++)
    {
        unsigned ch = b[i];
        if (inQ)
        {
            if (ch == '"') inQ = 0;
            continue;
        }
        if (ch == '"') { inQ = 1; continue; }
        if (ch == '\r' || ch == '\n' || ch == ';')
        {
            if (ch == '\r' || ch == '\n') { if (haveY && r > maxR) maxR = r; haveY = 0; r = 0; }
            continue;
        }
        if ((ch == 'Y' || ch == 'y' || ch == 'X' || ch == 'x') &&
            i + 1 < n && b[i + 1] >= '0' && b[i + 1] <= '9')
        {
            int v = 0, j = i + 1;
            while (j < n && b[j] >= '0' && b[j] <= '9') { v = v * 10 + (b[j] - '0'); j++; }
            if (ch == 'Y' || ch == 'y') { r = v > 0 ? v - 1 : 0; haveY = 1; if (r > maxR) maxR = r; }
            else { c = v > 0 ? v - 1 : 0; if (c > maxC) maxC = c; }
            i = j - 1;
        }
    }
    TableSize(s, maxR + 1, maxC + 1);

    /* 再正式填格子：按记录切，逐字段解 */
    int lineStart = 0;
    for (int i = 0; i <= n; i++)
    {
        int eol = (i == n) || b[i] == '\r' || b[i] == '\n';
        if (!eol) continue;

        int li = lineStart, le = i;
        lineStart = i + 1;

        /* 去掉行首空白 */
        while (li < le && (b[li] == ' ' || b[li] == '\t')) li++;
        if (li >= le) continue;

        int curR = r, curC = c;
        char rec = (char)b[li];
        if (rec == 'E' || rec == 'e') break;          /* 结束 */

        int fieldStart = li + 1;
        for (int j = li + 1; j <= le; j++)
        {
            int fs = (j == le) || b[j] == ';';
            if (!fs) continue;
            int a = fieldStart, z = j;
            fieldStart = j + 1;
            while (a < z && (b[a] == ' ')) a++;
            while (z > a && (b[z - 1] == ' ')) z--;
            if (a >= z) continue;

            char key = (char)b[a];
            if (key == 'Y' || key == 'y')
            {
                int v = 0, q = a + 1;
                while (q < z && b[q] >= '0' && b[q] <= '9') { v = v * 10 + (b[q] - '0'); q++; }
                curR = v > 0 ? v - 1 : 0;
            }
            else if (key == 'X' || key == 'x')
            {
                int v = 0, q = a + 1;
                while (q < z && b[q] >= '0' && b[q] <= '9') { v = v * 10 + (b[q] - '0'); q++; }
                curC = v > 0 ? v - 1 : 0;
            }
            else if (key == 'K' || key == 'k')
            {
                int va = a + 1, vz = z;
                if (va < vz && b[va] == '"')
                {
                    /* 字符串：去掉首尾引号，内部 "" 还原成 " */
                    va++;
                    if (vz > va && b[vz - 1] == '"') vz--;
                    EB t;
                    EbInit(&t);
                    for (int q = va; q < vz; q++)
                    {
                        if (b[q] == '"' && q + 1 < vz && b[q + 1] == '"') { EbPut(&t, b + q, 1); q++; }
                        else EbPut(&t, b + q, 1);
                    }
                    int wn = 0;
                    wchar_t *w = WFromBytes(t.p, t.n, &wn);
                    if (w) { PutCell(s, curR, curC, w, wn); free(w); }
                    EbFree(&t);
                }
                else
                {
                    /* 数字：直接原文当文字塞，界面照样显示 */
                    int wn = 0;
                    wchar_t *w = WFromBytes(b + va, vz - va, &wn);
                    if (w) { PutCell(s, curR, curC, w, wn); free(w); }
                }
            }
        }
    }

    free(b);
    return 1;
}

int SlkSave(const QRef *s, const wchar_t *path)
{
    EB o;
    EbInit(&o);
    EbStr(&o, "ID;PQuiddre Officer\r\n");

    for (int r = 0; r < s->rows; r++)
    {
        EB line;
        EbInit(&line);
        int any = 0;
        for (int c = 0; c < s->cols; c++)
        {
            const wchar_t *t = QRefCell(s, r, c);
            if (!t || !t[0]) continue;
            if (!any) { EbStr(&line, "C"); any = 1; }
            char num[64];
            snprintf(num, sizeof(num), ";Y%d;X%d;K\"", r + 1, c + 1);
            EbStr(&line, num);
            for (const wchar_t *q = t; *q; q++)
            {
                if (*q == L'"') EbW(&line, L"\"\"", 2);      /* 内部引号成对 */
                else EbW(&line, q, 1);
            }
            EbStr(&line, "\"");
        }
        if (any) { EbPut(&o, line.p, line.n); EbStr(&o, "\r\n"); }
        EbFree(&line);
    }

    EbStr(&o, "E\r\n");
    int ok = WrAll(path, o.p, o.n);
    EbFree(&o);
    return ok;
}

/* ================= DIF ================= */

/* 一行一行读，DIF 的 head 很规整：TABLE / VECTORS / TUPLES / DATA */
typedef struct { const unsigned char *b; int n, i; } DR;

static int DLine(DR *r, int *s, int *e)
{
    while (r->i < r->n && (r->b[r->i] == '\r' || r->b[r->i] == '\n')) r->i++;
    if (r->i >= r->n) return 0;
    int a = r->i;
    while (r->i < r->n && r->b[r->i] != '\r' && r->b[r->i] != '\n') r->i++;
    *s = a;
    *e = r->i;
    return 1;
}

static void TrimQ(const unsigned char *b, int s, int e, int *s2, int *e2)
{
    while (s < e && (b[s] == ' ' || b[s] == '\t')) s++;
    while (e > s && (b[e - 1] == ' ' || b[e - 1] == '\t' || b[e - 1] == '\r')) e--;
    if (e - s >= 2 && b[s] == '"' && b[e - 1] == '"') { s++; e--; }
    *s2 = s;
    *e2 = e;
}

int DifLoad(QRef *s, const wchar_t *path)
{
    unsigned char *b = NULL;
    int n = 0;
    if (!RdAll(path, &b, &n)) return 0;
    if (n == 0) { free(b); TableSize(s, 24, 4); return 1; }

    DR r;
    r.b = b;
    r.n = n;
    r.i = 0;

    /* 第一遍：只取 VECTORS / TUPLES 的规模 */
    int nr = 0, nc = 0, sect = 0;
    int s0 = 0, e0 = 0;
    while (DLine(&r, &s0, &e0))
    {
        int a = 0, z = 0;
        TrimQ(b, s0, e0, &a, &z);
        int len = z - a;
        if (len >= 7 && CIncmp((const char *)b + a, "VECTORS", 7) == 0) { sect = 1; continue; }
        if (len >= 6 && CIncmp((const char *)b + a, "TUPLES", 6) == 0) { sect = 2; continue; }
        if (len >= 4 && CIncmp((const char *)b + a, "DATA", 4) == 0) break;
        if (sect && len > 0 && b[a] >= '0' && b[a] <= '9')
        {
            int v[3] = { 0, 0, 0 }, k = 0, q = a;
            while (q < z && k < 3)
            {
                int cur = 0, any = 0;
                while (q < z && b[q] >= '0' && b[q] <= '9') { cur = cur * 10 + (b[q] - '0'); q++; any = 1; }
                v[k++] = any ? cur : 0;
                if (q < z && b[q] == ',') q++;
            }
            if (sect == 1) nc = v[1];
            else nr = v[1];
        }
    }

    /* 表格先按头部声明建好，再往里填；否则最后再 TableSize 会把填好的格子清掉 */
    {
        int rows = nr > 0 ? nr : 24, cols = nc > 0 ? nc : 4;
        if (rows < 1) rows = 1;
        if (cols < 1) cols = 1;
        TableSize(s, rows, cols);
    }

    /* 第二遍：数据段状态机。标准 DIF 每个单元格是
       -1,0 / BOT / <类型,值> [字符串再跟一行]，行尾是 -1,0 / EOL，末尾 EOD。 */
    r.i = 0;
    int inData = 0, row = 0, col = 0, maxRow = 0, maxCol = 0;
    while (DLine(&r, &s0, &e0))
    {
        int a = 0, z = 0;
        TrimQ(b, s0, e0, &a, &z);
        int len = z - a;
        if (!inData)
        {
            if (len >= 4 && CIncmp((const char *)b + a, "DATA", 4) == 0) inData = 1;
            continue;
        }
        if (len == 0) continue;
        if (b[a] == '-')
        {
            int s1 = 0, e1 = 0;
            if (!DLine(&r, &s1, &e1)) break;
            int a1 = 0, z1 = 0;
            TrimQ(b, s1, e1, &a1, &z1);
            if (z1 <= a1) continue;
            if (b[a1] == 'B' || b[a1] == 'b')
            {
                /* 值：先一行 类型,值 */
                int s2 = 0, e2 = 0;
                if (!DLine(&r, &s2, &e2)) break;
                int a2 = 0, z2 = 0;
                TrimQ(b, s2, e2, &a2, &z2);
                if (z2 <= a2) continue;
                int t = b[a2] - '0';
                int q = a2;
                while (q < z2 && b[q] != ',') q++;
                if (q < z2) q++;
                if (t == 1)
                {
                    /* 字符串在下一行，带引号 */
                    int s3 = 0, e3 = 0;
                    if (!DLine(&r, &s3, &e3)) break;
                    int a3 = 0, z3 = 0;
                    TrimQ(b, s3, e3, &a3, &z3);
                    int wn = 0;
                    wchar_t *w = WFromBytes(b + a3, z3 - a3, &wn);
                    if (w) { PutCell(s, row, col, w, wn); free(w); }
                }
                else if (t == 2 || t == 3)
                {
                    wchar_t *w = (wchar_t *)((t == 2) ? L"TRUE" : L"FALSE");
                    PutCell(s, row, col, w, (int)wcslen(w));
                }
                else if (t == 0)
                {
                    int wn = 0;
                    wchar_t *w = WFromBytes(b + q, z2 - q, &wn);
                    if (w) { PutCell(s, row, col, w, wn); free(w); }
                }
                /* t == 4（NA）或别的：留空 */
                if (col > maxCol) maxCol = col;
                if (row > maxRow) maxRow = row;
                col++;
            }
            else if (b[a1] == 'E' || b[a1] == 'e')
            {
                /* EOL / EOD */
                if (z1 - a1 >= 3 && (b[a1 + 1] == 'O' || b[a1 + 1] == 'o') && (b[a1 + 2] == 'D' || b[a1 + 2] == 'd')) break;
                row++;
                col = 0;
            }
            continue;
        }
    }

    if (maxRow == 0 && maxCol == 0) TableSize(s, 24, 4);
    free(b);
    return 1;
}

int DifSave(const QRef *s, const wchar_t *path)
{
    EB o;
    EbInit(&o);
    char h[128];
    EbStr(&o, "TABLE\r\n0,1\r\n\"Quiddre Officer\"\r\n");
    snprintf(h, sizeof(h), "VECTORS\r\n0,%d,1\r\n\"\"\r\n", s->cols);
    EbStr(&o, h);
    snprintf(h, sizeof(h), "TUPLES\r\n0,%d,1\r\n\"\"\r\n", s->rows);
    EbStr(&o, h);
    EbStr(&o, "DATA\r\n0,0\r\n\"\"\r\n");

    for (int r = 0; r < s->rows; r++)
    {
        for (int c = 0; c < s->cols; c++)
        {
            const wchar_t *t = QRefCell(s, r, c);
            EbStr(&o, "-1,0\r\nBOT\r\n");
            if (!t || !t[0]) { EbStr(&o, "0,0\r\n"); continue; }

            char u8[512];
            W2U8(t, u8, (int)sizeof(u8));
            int isnum = 1, dots = 0, i = 0;
            if (u8[0] == '-' || u8[0] == '+') i = 1;
            if (!u8[i]) isnum = 0;
            for (; u8[i]; i++)
            {
                if (u8[i] == '.') { if (++dots > 1 || u8[i + 1] == 0 || i == 0) { isnum = 0; break; } }
                else if (u8[i] < '0' || u8[i] > '9') { isnum = 0; break; }
            }
            if (isnum)
            {
                snprintf(h, sizeof(h), "0,%s\r\n", u8);
                EbStr(&o, h);
            }
            else
            {
                EbStr(&o, "1,0\r\n\"");
                for (char *p = u8; *p; p++)
                {
                    if (*p == '"') EbStr(&o, "\"\"");     /* 引号成对 */
                    else if (*p == '\r') continue;
                    else if (*p == '\n') EbStr(&o, "\x1A");   /* DIF 里换行是 0x1A */
                    else EbPut(&o, (const unsigned char *)p, 1);
                }
                EbStr(&o, "\"\r\n");
            }
        }
        EbStr(&o, "-1,0\r\nEOL\r\n");
    }
    EbStr(&o, "EOD\r\n");
    int ok = WrAll(path, o.p, o.n);
    EbFree(&o);
    return ok;
}

/* ================= dBASE（.dbf） ================= */

int DbfLoad(QRef *s, const wchar_t *path)
{
    unsigned char *b = NULL;
    int n = 0;
    if (!RdAll(path, &b, &n)) return 0;
    if (n < 32) { free(b); return 0; }

    int nrec = (int)b[4] | ((int)b[5] << 8) | ((int)b[6] << 16) | ((int)b[7] << 24);
    int hlen = (int)b[8] | ((int)b[9] << 8);
    int rlen = (int)b[10] | ((int)b[11] << 8);
    if (hlen < 33 || hlen > n || rlen <= 1) { free(b); return 0; }

    /* 字段表：从 32 开始，每个 32 字节，0x0D 结束 */
    int nf = 0;
    int foff[QREF_MAXCOL], flen[QREF_MAXCOL], fdec[QREF_MAXCOL];
    char ftype[QREF_MAXCOL];
    wchar_t *fname[QREF_MAXCOL];
    memset(fname, 0, sizeof(fname));

    for (int p = 32; p + 32 <= hlen && nf < QREF_MAXCOL; p += 32)
    {
        if (b[p] == 0x0D) break;
        char nm[12];
        memcpy(nm, b + p, 11);
        nm[11] = 0;
        /* 去掉尾部空白 */
        for (int k = 10; k >= 0 && nm[k] == ' '; k--) nm[k] = 0;

        int len = (int)b[p + 16];
        if (b[p + 17]) len += 256;
        int dec = (int)b[p + 17];
        if (len <= 0 || len > 250) { free(b); for (int i = 0; i < nf; i++) free(fname[i]); return 0; }

        int wn = 0;
        fname[nf] = WFromBytes((const unsigned char *)nm, (int)strlen(nm), &wn);
        ftype[nf] = (char)b[p + 11];
        flen[nf] = len;
        fdec[nf] = dec;
        foff[nf] = p;     /* 只用来标记"有这一列"，实际偏移算下面的 */
        nf++;
    }

    if (nf == 0) { free(b); return 0; }

    /* 列偏移 */
    int cofs[QREF_MAXCOL];
    int acc = 1;
    for (int i = 0; i < nf; i++) { cofs[i] = acc; acc += flen[i]; }

    if (nrec <= 0) nrec = (n - hlen) / rlen;
    if (nrec < 0) nrec = 0;

    TableSize(s, nrec + 1, nf);
    for (int i = 0; i < nf; i++)
        if (fname[i]) QRefSetCell(s, 0, i, fname[i]);

    for (int r = 0; r < nrec; r++)
    {
        int base = hlen + r * rlen;
        if (base + rlen > n) break;
        if (b[base] == '*') continue;                 /* 删除标记 */
        for (int i = 0; i < nf; i++)
        {
            int a = base + cofs[i];
            int z = a + flen[i];
            if (z > n) break;
            /* 数值型去尾部/前部空白；字符型去尾部空白 */
            while (z > a && b[z - 1] == ' ') z--;
            while (a < z && (ftype[i] == 'N' || ftype[i] == 'F') && b[a] == ' ') a++;
            if (a >= z) continue;
            int wn = 0;
            wchar_t *w = WFromBytes(b + a, z - a, &wn);
            if (w) { PutCell(s, r + 1, i, w, wn); free(w); }
        }
    }

    for (int i = 0; i < nf; i++) free(fname[i]);
    free(b);
    return 1;
}

int DbfSave(const QRef *s, const wchar_t *path)
{
    /* 字段名取第 0 行；没有就叫 C1 C2 …… */
    int nf = s->cols;
    if (nf > QREF_MAXCOL) nf = QREF_MAXCOL;
    if (nf <= 0) return 0;

    char names[QREF_MAXCOL][12];
    int flen[QREF_MAXCOL];
    int rlen = 1;

    for (int c = 0; c < nf; c++)
    {
        const wchar_t *t = QRefCell(s, 0, c);
        char u8[64];
        if (t && t[0]) W2U8(t, u8, (int)sizeof(u8));
        else snprintf(u8, sizeof(u8), "C%d", c + 1);

        /* dBase 字段名只留 ASCII 字母数字下划线，最长 10 */
        int k = 0;
        for (char *p = u8; *p && k < 10; p++)
        {
            char ch = *p;
            if ((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '_')
                names[c][k++] = ch;
        }
        if (k == 0) { snprintf(names[c], sizeof(names[c]), "C%d", c + 1); k = (int)strlen(names[c]); }
        names[c][k] = 0;

        /* 宽度按内容最长决定 */
        int w = 4;
        for (int r = 1; r < s->rows; r++)
        {
            const wchar_t *v = QRefCell(s, r, c);
            int len = v ? (int)wcslen(v) : 0;
            if (len > w) w = len;
        }
        if (w > 60) w = 60;
        flen[c] = w;
        rlen += w;
    }
    if (rlen > 4000) return 0;

    int nrec = s->rows > 1 ? s->rows - 1 : 0;
    int hlen = 32 + nf * 32 + 1;

    EB o;
    EbInit(&o);
    EbNeed(&o, hlen + 1);
    if (!o.p) { EbFree(&o); return 0; }
    memset(o.p, 0, (size_t)hlen);
    o.n = 0;                             /* 头必须从头写，不能停在 hlen 后面 */

    unsigned char hdr[32];
    memset(hdr, 0, sizeof(hdr));
    hdr[0] = 0x03;                       /* dBASE III，无 memo */
    hdr[1] = 126; hdr[2] = 1; hdr[3] = 1;
    hdr[4] = (unsigned char)(nrec & 0xFF);
    hdr[5] = (unsigned char)((nrec >> 8) & 0xFF);
    hdr[6] = (unsigned char)((nrec >> 16) & 0xFF);
    hdr[7] = (unsigned char)((nrec >> 24) & 0xFF);
    hdr[8] = (unsigned char)(hlen & 0xFF);
    hdr[9] = (unsigned char)((hlen >> 8) & 0xFF);
    hdr[10] = (unsigned char)(rlen & 0xFF);
    hdr[11] = (unsigned char)((rlen >> 8) & 0xFF);
    hdr[29] = 0x00;                      /* 语言驱动：不限，读侧按 UTF-8/GBK 自己判 */
    EbPut(&o, hdr, 32);

    for (int c = 0; c < nf; c++)
    {
        unsigned char d[32];
        memset(d, 0, sizeof(d));
        memcpy(d, names[c], strlen(names[c]));
        d[11] = 'C';
        d[16] = (unsigned char)flen[c];
        d[17] = 0;
        EbPut(&o, d, 32);
    }
    unsigned char term = 0x0D;
    EbPut(&o, &term, 1);

    for (int r = 1; r <= nrec; r++)
    {
        unsigned char flag = ' ';
        EbPut(&o, &flag, 1);
        for (int c = 0; c < nf; c++)
        {
            const wchar_t *v = QRefCell(s, r, c);
            EB cell;
            EbInit(&cell);
            if (v && v[0])
            {
                int len = WideCharToMultiByte(936u, 0, v, -1, NULL, 0, NULL, NULL);
                if (len > 1)
                {
                    EbNeed(&cell, len);
                    if (cell.p)
                    {
                        WideCharToMultiByte(936u, 0, v, -1, (char *)cell.p, len, NULL, NULL);
                        cell.n = len - 1;        /* 去掉结尾 0 */
                    }
                }
            }
            int avail = flen[c];
            int use = cell.n > avail ? avail : cell.n;
            if (use > 0) EbPut(&o, cell.p, use);
            for (int k = use; k < avail; k++) { unsigned char sp = ' '; EbPut(&o, &sp, 1); }
            EbFree(&cell);
        }
    }

    unsigned char eof = 0x1A;
    EbPut(&o, &eof, 1);

    int ok = WrAll(path, o.p, o.n);
    EbFree(&o);
    return ok;
}

/* ================= 邮件（.eml） ================= */

static int B64Val(int c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

static void B64Dec(const unsigned char *b, int n, EB *o)
{
    int v = 0, bits = 0;
    for (int i = 0; i < n; i++)
    {
        int d = B64Val(b[i]);
        if (d < 0) { if (b[i] == '=') break; continue; }
        v = (v << 6) | d;
        bits += 6;
        if (bits >= 8)
        {
            bits -= 8;
            unsigned char ch = (unsigned char)((v >> bits) & 0xFF);
            EbPut(o, &ch, 1);
        }
    }
}

static void QpDec(const unsigned char *b, int n, EB *o)
{
    for (int i = 0; i < n; i++)
    {
        unsigned c = b[i];
        if (c == '=' && i + 2 < n)
        {
            int h1 = b[i + 1], h2 = b[i + 2];
            int d1 = (h1 >= '0' && h1 <= '9') ? h1 - '0' : (h1 >= 'A' && h1 <= 'F') ? h1 - 'A' + 10 : (h1 >= 'a' && h1 <= 'f') ? h1 - 'a' + 10 : -1;
            int d2 = (h2 >= '0' && h2 <= '9') ? h2 - '0' : (h2 >= 'A' && h2 <= 'F') ? h2 - 'A' + 10 : (h2 >= 'a' && h2 <= 'f') ? h2 - 'a' + 10 : -1;
            if (d1 >= 0 && d2 >= 0)
            {
                unsigned char ch = (unsigned char)(d1 * 16 + d2);
                EbPut(o, &ch, 1);
                i += 2;
                continue;
            }
            if (i + 1 < n && (b[i + 1] == '\r' || b[i + 1] == '\n')) continue;   /* 软换行 */
        }
        EbPut(o, b + i, 1);
    }
}

/* 拆 RFC2047 编码字：=?UTF-8?B?xxxx?= */
static void DecodeRfc2047(const unsigned char *b, int n, EB *o)
{
    for (int i = 0; i < n; i++)
    {
        if (b[i] == '=' && i + 2 < n && b[i + 1] == '?')
        {
            int c1 = i + 2, c2 = -1;
            for (int j = c1; j < n && j < c1 + 16; j++) if (b[j] == '?') { c2 = j; break; }
            if (c2 > c1 && c2 + 2 < n)
            {
                char enc = (char)b[c2 + 1];
                int p = c2 + 2;
                if (b[p] == '?')
                {
                    int q = p + 1, e2 = -1;
                    for (int j = q; j < n; j++)
                        if (b[j] == '?' && j + 1 < n && b[j + 1] == '=') { e2 = j; break; }
                    if (e2 > q)
                    {
                        if (enc == 'B' || enc == 'b')
                        {
                            EB raw;
                            EbInit(&raw);
                            B64Dec(b + q, e2 - q, &raw);
                            EbPut(o, raw.p, raw.n);
                            EbFree(&raw);
                        }
                        else
                        {
                            QpDec(b + q, e2 - q, o);
                        }
                        i = e2 + 1;
                        continue;
                    }
                }
            }
        }
        EbPut(o, b + i, 1);
    }
}

typedef struct { char *name; char *val; } EHdr;

static char *FindHdr(EHdr *h, int nh, const char *name)
{
    for (int i = 0; i < nh; i++)
        if (h[i].name && CIcmp(h[i].name, name) == 0) return h[i].val;
    return NULL;
}

/* 取一段字节的 charset 名 → cp 值 */
static unsigned CpOfCharset(const char *cs)
{
    if (!cs) return CP_UTF8;
    while (*cs == ' ' || *cs == '"') cs++;
    if (!*cs) return CP_UTF8;
    if (CIcmp(cs, "utf-8") == 0 || CIcmp(cs, "utf8") == 0) return CP_UTF8;
    if (CIcmp(cs, "gb2312") == 0 || CIcmp(cs, "gbk") == 0 || CIcmp(cs, "gb18030") == 0) return 936u;
    if (CIcmp(cs, "big5") == 0) return 950u;
    if (CIcmp(cs, "iso-8859-1") == 0 || CIcmp(cs, "latin1") == 0) return 1252u;
    return CP_UTF8;
}

int EmlLoad(QDoc *d, const wchar_t *path)
{
    unsigned char *b = NULL;
    int n = 0;
    if (!RdAll(path, &b, &n)) return 0;
    if (n == 0) { free(b); QDocClear(d); return 1; }

    /* 头与正文的分界：第一个空行 */
    int hs = 0, he = 0, bs = 0;
    int i = 0;
    he = n;
    while (i < n)
    {
        int ls = i;
        while (i < n && b[i] != '\r' && b[i] != '\n') i++;
        int le = i;
        if (i < n && b[i] == '\r') i++;
        if (i < n && b[i] == '\n') i++;
        if (le == ls) { he = ls; bs = i; break; }
    }
    if (bs == 0) { he = n; bs = n; }
    (void)hs;

    /* 解头 */
    EHdr h[64];
    int nh = 0;
    memset(h, 0, sizeof(h));
    i = 0;
    while (i < he && nh < 64)
    {
        int ls = i;
        while (i < he && b[i] != '\r' && b[i] != '\n') i++;
        int le = i;
        if (i < he && b[i] == '\r') i++;
        if (i < he && b[i] == '\n') i++;
        int isCont = (b[ls] == ' ' || b[ls] == '\t');
        int colon = -1;
        for (int j = ls; j < le; j++) if (b[j] == ':') { colon = j; break; }
        if (isCont && nh > 0 && colon < 0)
        {
            int plen = (int)strlen(h[nh - 1].val);
            char *nv = (char *)realloc(h[nh - 1].val, (size_t)plen + (le - ls) + 2);
            if (nv)
            {
                h[nh - 1].val = nv;
                int k = plen;
                for (int j = ls; j < le; j++) nv[k++] = (char)b[j];
                nv[k] = 0;
            }
            continue;
        }
        if (colon < 0) continue;
        char nm[64];
        int k = 0;
        for (int j = ls; j < colon && k < 63; j++) if (b[j] != ' ') nm[k++] = (char)b[j];
        nm[k] = 0;
        int vs = colon + 1, ve = le;
        while (vs < ve && (b[vs] == ' ' || b[vs] == '\t')) vs++;
        char *v = (char *)malloc((size_t)(ve - vs) + 1);
        if (!v) continue;
        memcpy(v, b + vs, (size_t)(ve - vs));
        v[ve - vs] = 0;
        h[nh].name = CStrDup(nm);
        h[nh].val = v;
        nh++;
    }

    char *subject = FindHdr(h, nh, "Subject");
    char *from = FindHdr(h, nh, "From");
    char *date = FindHdr(h, nh, "Date");
    char *ctype = FindHdr(h, nh, "Content-Type");
    char *cte = FindHdr(h, nh, "Content-Transfer-Encoding");
    char *cset = NULL;
    if (ctype)
    {
        for (char *p = ctype; *p; p++)
            if ((*p == 'c' || *p == 'C') && CIncmp(p, "charset", 7) == 0)
            {
                char *eq = strchr(p, '=');
                if (eq) { cset = eq + 1; break; }
            }
    }

    EB body;
    EbInit(&body);
    int bn = n - bs;
    if (cte && CIncmp(cte, "base64", 6) == 0) B64Dec(b + bs, bn, &body);
    else if (cte && CIncmp(cte, "quoted-printable", 16) == 0) QpDec(b + bs, bn, &body);
    else EbPut(&body, b + bs, bn);

    /* 只认正文那一段：multipart 就找第一段 text/plain，找不到就当原文 */
    unsigned cp = CpOfCharset(cset);

    QDocClear(d);
    int dirty = 0;
    {
        /* 主题 / 发件人 / 日期 三行 */
        EB hb;
        EbInit(&hb);
        if (subject && subject[0]) { EbStr(&hb, "主题："); DecodeRfc2047((unsigned char *)subject, (int)strlen(subject), &hb); }
        if (from && from[0]) { if (hb.n) EbStr(&hb, "\n"); EbStr(&hb, "发件人："); DecodeRfc2047((unsigned char *)from, (int)strlen(from), &hb); }
        if (date && date[0]) { if (hb.n) EbStr(&hb, "\n"); EbStr(&hb, "日期："); EbW(&hb, L"", 0); EbStr(&hb, date); }
        if (hb.n)
        {
            char *u8 = (char *)malloc((size_t)hb.n + 1);
            if (u8)
            {
                memcpy(u8, hb.p, (size_t)hb.n);
                u8[hb.n] = 0;
                int wn = 0;
                wchar_t *w = WFromBytes((unsigned char *)u8, hb.n, &wn);
                if (w && wn > 0)
                {
                    d->pos = d->anchor = 0;
                    QDocInsert(d, w, wn, 12, 0, 0);
                    d->pos = d->anchor = QDocTotal(d);
                    QDocSplitPara(d);        /* 头部与正文之间空一行 */
                    QDocSplitPara(d);
                    dirty = 1;
                }
                free(w);
                free(u8);
            }
        }
        EbFree(&hb);
    }

    if (body.n > 0)
    {
        int wn = 0;
        wchar_t *w = NULL;
        if (cp == CP_UTF8 && !Utf8Strict(body.p, body.n)) cp = 936u;
        int len = MultiByteToWideChar(cp, 0, (const char *)body.p, body.n, NULL, 0);
        if (len > 0)
        {
            w = (wchar_t *)malloc(((size_t)len + 1) * sizeof(wchar_t));
            if (w) { MultiByteToWideChar(cp, 0, (const char *)body.p, body.n, w, len); w[len] = 0; wn = len; }
        }
        if (w)
        {
            /* 逐行塞进段落 */
            int st = 0, first = (d->npar == 1 && d->paras[0].len == 0);
            for (int k = 0; k <= wn; k++)
            {
                int eol = (k == wn) || w[k] == L'\r' || w[k] == L'\n';
                if (!eol) continue;
                int len2 = k - st;
                if (len2 > 0)
                {
                    int par = d->npar - 1;
                    d->pos = d->anchor = QDocOffset(d, par, d->paras[par].len);
                    QDocInsert(d, w + st, len2, 12, 0, 0);
                }
                if (k < wn)
                {
                    d->pos = d->anchor = QDocTotal(d);
                    QDocSplitPara(d);
                }
                if (k < wn && w[k] == L'\r' && k + 1 < wn && w[k + 1] == L'\n') k++;
                st = k + 1;
                first = 0;
            }
            (void)first;
            dirty = 1;
            free(w);
        }
    }

    EbFree(&body);
    for (int k = 0; k < nh; k++) { free(h[k].name); free(h[k].val); }
    free(b);
    d->pos = d->anchor = 0;
    return dirty ? 1 : 0;
}

int EmlSave(const QDoc *d, const wchar_t *path)
{
    /* 拿第一段当主题，正文从第二段起（我们打开时就是这么塞的） */
    EB o;
    EbInit(&o);
    EbStr(&o, "MIME-Version: 1.0\r\n");
    EbStr(&o, "Content-Type: text/plain; charset=UTF-8\r\n");
    EbStr(&o, "Content-Transfer-Encoding: 8bit\r\n");

    EbStr(&o, "Subject: ");
    if (d->npar > 0)
    {
        const QPara *p = &d->paras[0];
        for (int j = 0; j < p->nrun; j++)
        {
            const QRun *r = &p->runs[j];
            if (r->kind != 0 || r->len <= 0) continue;
            EbW(&o, r->text, r->len);
        }
    }
    EbStr(&o, "\r\n\r\n");

    for (int i = 0; i < d->npar; i++)
    {
        const QPara *p = &d->paras[i];
        for (int j = 0; j < p->nrun; j++)
        {
            const QRun *r = &p->runs[j];
            if (r->kind != 0 || r->len <= 0) continue;
            for (int k = 0; k < r->len; k++)
            {
                wchar_t ch = r->text[k];
                if (ch == QCELL_CH) ch = L'\t';
                if (ch == QIMG_CH) continue;
                EbW(&o, &ch, 1);
            }
        }
        EbStr(&o, "\r\n");
    }

    int ok = WrAll(path, o.p, o.n);
    EbFree(&o);
    return ok;
}

/* ================= StarOffice 1.x（.sxw / .sxc / .sxi） ================= */

static char *ZipXml(OOZip *z, const char *name, int *outLen)
{
    int i = OOZipFind(z, name);
    if (i < 0) return NULL;
    int n = z->e[i].len;
    char *x = (char *)malloc((size_t)n + 1);
    if (!x) return NULL;
    if (n > 0) memcpy(x, z->e[i].data, (size_t)n);
    x[n] = 0;
    *outLen = n;
    return x;
}

static int StarLoadCommon(const wchar_t *path, OOZip *z, char **xml, int *len)
{
    char u8[1024];
    W2U8(path, u8, (int)sizeof(u8));
    if (!OOZipRead(z, u8)) return 0;
    *xml = ZipXml(z, "content.xml", len);
    if (!*xml || *len <= 0) { free(*xml); *xml = NULL; OOZipFree(z); return 0; }
    return 1;
}

int SxwLoad(QDoc *d, const wchar_t *path)
{
    OOZip z;
    memset(&z, 0, sizeof(z));
    char *xml = NULL;
    int len = 0;
    if (!StarLoadCommon(path, &z, &xml, &len)) return 0;
    QDocClear(d);
    int ok = OdtLoadBody(d, xml, len);
    free(xml);
    OOZipFree(&z);
    return ok;
}

int SxcLoad(QRef *s, const wchar_t *path)
{
    OOZip z;
    memset(&z, 0, sizeof(z));
    char *xml = NULL;
    int len = 0;
    if (!StarLoadCommon(path, &z, &xml, &len)) return 0;
    int ok = OdsLoadBody(s, xml, len);
    free(xml);
    OOZipFree(&z);
    return ok;
}

int SxiLoad(QSl *d, const wchar_t *path)
{
    OOZip z;
    memset(&z, 0, sizeof(z));
    char *xml = NULL;
    int len = 0;
    if (!StarLoadCommon(path, &z, &xml, &len)) return 0;
    int ok = OdpLoadBody(d, xml, len, &z);
    free(xml);
    OOZipFree(&z);
    return ok;
}

/* ================= Lotus 1-2-3（.wk1 / .wk3 / .123） ================= */

/* 记录式：opcode(2) + len(2) + data。v2 的单元格是 row(2)+col(2)+fmt(2)，
   v3 多一个 sheet 字节：row(2)+sheet(1)+col(2)+fmt(2)。 */
static int LotusParse(QRef *s, const unsigned char *b, int n, int v3)
{
    int rows = 24, cols = 4;
    int row = 0, col = 0, sheet = 0;
    int nsheet = 1;

    /* 第一遍：求尺寸 */
    int p = 0;
    while (p + 4 <= n)
    {
        unsigned op = b[p] | ((unsigned)b[p + 1] << 8);
        int len = (int)b[p + 2] | ((int)b[p + 3] << 8);
        p += 4;
        if (len < 0 || p + len > n) break;
        if (op == 0x01) break;                 /* EOF */
        if (op == 0x0D || op == 0x0E || op == 0x0F || op == 0x10 || op == 0x04 || op == 0x05 || op == 0x06)
        {
            if (len >= 8)
            {
                row = (int)(b[p] | ((unsigned)b[p + 1] << 8));
                int cbase = 2;
                if (v3 && len >= 9) { sheet = b[p + 2]; cbase = 3; }
                col = (int)(b[p + cbase] | ((unsigned)b[p + cbase + 1] << 8));
                if (row > rows) rows = row;
                if (col > cols) cols = col;
                if (sheet + 1 > nsheet) nsheet = sheet + 1;
            }
        }
        p += len;
    }
    if (rows > 200000) return 0;
    TableSize(s, rows, cols);

    /* 多表：v3 才可能有 */
    if (v3 && nsheet > 1 && nsheet <= QREF_MAXSHEET)
    {
        for (int i = 1; i < nsheet; i++) QRefSheetAdd(s, L"");
    }
    if (!v3) sheet = 0;

    /* 第二遍：填 */
    p = 0;
    while (p + 4 <= n)
    {
        unsigned op = b[p] | ((unsigned)b[p + 1] << 8);
        int len = (int)b[p + 2] | ((int)b[p + 3] << 8);
        p += 4;
        if (len < 0 || p + len > n) break;
        if (op == 0x01) break;
        if (op == 0x04) { p += len; continue; }   /* BLANK */

        if (op == 0x0D || op == 0x0E || op == 0x0F || op == 0x10)
        {
            int cbase = 2;
            int sz = 0;
            if (len >= 8 || (v3 && len >= 9))
            {
                row = (int)(b[p] | ((unsigned)b[p + 1] << 8));
                if (v3 && len >= 9) { sheet = b[p + 2]; cbase = 3; }
                col = (int)(b[p + cbase] | ((unsigned)b[p + cbase + 1] << 8));
                sz = cbase + 4;                    /* row + col + fmt(2) */
            }

            /* 只有当前表的内容进本体，别的表先跳过（QRef 多表未选中时读不了） */
            if (v3 && sheet != 0) { p += len; continue; }

            wchar_t txt[64];
            txt[0] = 0;
            if (op == 0x0D && len >= sz + 2)        /* INTEGER */
            {
                short v = (short)(b[p + sz] | ((unsigned)b[p + sz + 1] << 8));
                swprintf(txt, 64, L"%d", (int)v);
                PutCell(s, row - 1, col - 1, txt, (int)wcslen(txt));
            }
            else if (op == 0x0E && len >= sz + 8)   /* NUMBER */
            {
                double v;
                unsigned char tmp[8];
                memcpy(tmp, b + p + sz, 8);
                memcpy(&v, tmp, 8);
                if (v == (double)(long long)v && v > -1e15 && v < 1e15)
                    swprintf(txt, 64, L"%lld", (long long)v);
                else
                    swprintf(txt, 64, L"%.10g", v);
                PutCell(s, row - 1, col - 1, txt, (int)wcslen(txt));
            }
            else if (op == 0x0F && len >= sz + 1)   /* LABEL */
            {
                int tl = (len - sz >= 2) ? (int)(b[p + sz] | ((unsigned)b[p + sz + 1] << 8)) : 0;
                int ts = sz + 2, te = ts + tl;
                if (te > len) te = len;
                if (te > ts)
                {
                    int wn = 0;
                    wchar_t *w = WFromBytes(b + p + ts, te - ts, &wn);
                    if (w) { PutCell(s, row - 1, col - 1, w, wn); free(w); }
                }
            }
            else if (op == 0x10 && len >= sz + 8)   /* FORMULA：先放算好的结果 */
            {
                double v;
                unsigned char tmp[8];
                memcpy(tmp, b + p + sz, 8);
                memcpy(&v, tmp, 8);
                if (v == (double)(long long)v && v > -1e15 && v < 1e15)
                    swprintf(txt, 64, L"%lld", (long long)v);
                else
                    swprintf(txt, 64, L"%.10g", v);
                PutCell(s, row - 1, col - 1, txt, (int)wcslen(txt));
            }
        }
        else if (op == 0x05 || op == 0x06) { p += len; continue; }   /* 公式体 / 名字，跳过 */
        p += len;
    }
    return 1;
}

int LotusLoad(QRef *s, const wchar_t *path)
{
    unsigned char *b = NULL;
    int n = 0;
    if (!RdAll(path, &b, &n)) return 0;
    if (n == 0) { free(b); TableSize(s, 24, 4); return 1; }
    if (n < 8) { free(b); return 0; }

    /* 直接是记录流（.wk1 / .wk3）：头四字节 opcode 必须是 BOF 或已知值 */
    unsigned op0 = b[0] | ((unsigned)b[1] << 8);
    if (op0 == 0x0000 || op0 == 0x0001 || op0 == 0x0700 || op0 <= 0x0010)
    {
        /* v3 靠 BOF 记录里的版本号判：0x1000 以后是 v3 */
        int v3 = 0;
        int len0 = (int)b[2] | ((int)b[3] << 8);
        if (len0 >= 2 && 4 + len0 <= n)
        {
            unsigned ver = b[4] | ((unsigned)b[5] << 8);
            if (ver >= 0x1000) v3 = 1;
        }
        int ok = LotusParse(s, b, n, v3);
        free(b);
        return ok;
    }

    /* .123（97 以后）：CFB 容器，找一条看着像记录流的流试着解 */
    {
        unsigned char sig[8] = { 0xD0, 0xCF, 0x11, 0xE0, 0xA1, 0xB1, 0x1A, 0xE1 };
        if (memcmp(b, sig, 8) == 0)
        {
            Cfb *c = CfbOpenMem(b, n);
            free(b);
            if (!c) return 0;
            int cnt = CfbCount(c);
            int ok = 0;
            for (int i = 0; i < cnt && !ok; i++)
            {
                int ln = 0;
                unsigned char *st = CfbStream(c, i, &ln);
                if (!st || ln < 8) { free(st); continue; }
                unsigned f0 = st[0] | ((unsigned)st[1] << 8);
                int l0 = (int)st[2] | ((int)st[3] << 8);
                if (f0 == 0x0000 && l0 > 0 && 4 + l0 <= ln)
                {
                    int v3 = 0;
                    unsigned ver = st[4] | ((unsigned)st[5] << 8);
                    if (ver >= 0x1000) v3 = 1;
                    ok = LotusParse(s, st, ln, v3);
                }
                free(st);
            }
            CfbClose(c);
            return ok;
        }
    }

    free(b);
    return 0;
}
