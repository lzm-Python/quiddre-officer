/*
 * xlspg.c — 把 Quiddre Officer 的公式文本翻成 BIFF8 的 RPN 记号（ptg）序列，
 * 好让 .xls 里的公式在 Excel / WPS 里是活公式，而不是一串死数字。
 *
 * 只翻译认得准的那部分：数字、文本、单元格/区域引用、四则、幂、连接、
 * 比较、正负号、百分号，以及 SUM/AVERAGE/MIN/MAX/COUNT/IF/ROUND/ABS/INT/
 * MOD/SQRT/LEN/MID/AND/OR/NOT。翻不动就返回 -1，调用方退回"只写结果"。
 *
 * 引用一律写成绝对（$ 位为 0）：我方公式里的行号列号已经是绝对位置，
 * 这样 Excel 里算出来的值一定对，只是复制填充的语义交回用户自己处理。
 *
 * 纯 C，零第三方库。
 */
#include "xlspg.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

/* ptg 操作码（MS-XLS 2.5.198.68 起） */
#define PTG_ADD       0x03
#define PTG_SUB       0x04
#define PTG_MUL       0x05
#define PTG_DIV       0x06
#define PTG_POWER     0x07
#define PTG_CONCAT    0x08
#define PTG_LT        0x09
#define PTG_LE        0x0A
#define PTG_EQ        0x0B
#define PTG_GE        0x0C
#define PTG_GT        0x0D
#define PTG_NE        0x0E
#define PTG_UPLUS     0x12
#define PTG_UMINUS    0x13
#define PTG_PERCENT   0x14
#define PTG_STR       0x17
#define PTG_INT       0x1E
#define PTG_NUM       0x1F
#define PTG_REF       0x24
#define PTG_AREA      0x25
#define PTG_FUNC      0x41
#define PTG_FUNCVAR   0x42

/* 函数 iftab 号（只列认得的） */
typedef struct { const wchar_t *name; int id; int var; } Fn;

static const Fn FNS[] = {
    { L"COUNT",   0,  1 },
    { L"IF",      1,  1 },
    { L"SUM",     4,  1 },
    { L"AVERAGE", 5,  1 },
    { L"AVG",     5,  1 },
    { L"MIN",     6,  1 },
    { L"MAX",     7,  1 },
    { L"SQRT",    20, 0 },
    { L"ABS",     24, 0 },
    { L"INT",     25, 0 },
    { L"ROUND",   27, 1 },
    { L"MID",     31, 0 },
    { L"LEN",     32, 0 },
    { L"AND",     36, 1 },
    { L"OR",      37, 1 },
    { L"NOT",     38, 0 },
    { L"MOD",     39, 0 },
    { NULL, 0, 0 }
};

typedef struct {
    unsigned char *o;
    int n, cap;
    int err;
    const wchar_t *p;
    int depth;
} Pg;

static int Em(Pg *g, const void *d, int n)
{
    if (g->n + n > g->cap) return 0;
    memcpy(g->o + g->n, d, (size_t)n);
    g->n += n;
    return 1;
}

static int Em1(Pg *g, unsigned c)
{
    unsigned char b = (unsigned char)c;
    return Em(g, &b, 1);
}

static int Em16(Pg *g, unsigned v)
{
    unsigned char b[2];
    b[0] = (unsigned char)v;
    b[1] = (unsigned char)(v >> 8);
    return Em(g, b, 2);
}

static void SkipWs(Pg *g)
{
    while (*g->p == L' ' || *g->p == L'\t') g->p++;
}

static int ColNum(const wchar_t *w, int n, int *out)
{
    int v = 0;
    for (int i = 0; i < n; i++)
    {
        wchar_t c = w[i];
        if (c >= L'a' && c <= L'z') c -= 32;
        if (c < L'A' || c > L'Z')
        {
            /* BIFF8 只有 256 列，XFD 这种新列名翻了 Excel 97 也不认 */
            return 0;
        }
        v = v * 26 + (c - L'A' + 1);
    }
    *out = v - 1;
    return 1;
}

/* 读 A1 / $A$1，返回行列；不吃指针也无所谓，翻不动就整体退 */
static int RdRef(Pg *g, int *r, int *c)
{
    const wchar_t *q = g->p;
    if (*q == L'$') q++;
    int cn = 0;
    while ((*q >= L'A' && *q <= L'Z') || (*q >= L'a' && *q <= L'z')) { q++; cn++; }
    if (cn < 1 || cn > 3) return 0;
    if (*q == L'$') q++;
    int rn = 0;
    const wchar_t *rs = q;
    while (*q >= L'0' && *q <= L'9') { q++; rn++; }
    if (rn < 1 || rn > 5) return 0;
    int col = 0;
    if (!ColNum(g->p + (*g->p == L'$' ? 1 : 0), cn, &col)) return 0;
    int row = 0;
    for (int i = 0; i < rn; i++) row = row * 10 + (int)(rs[i] - L'0');
    row -= 1;
    if (row < 0 || row > 65535 || col < 0 || col > 255) return 0;
    *r = row;
    *c = col;
    g->p = q;
    return 1;
}

static int EmRef(Pg *g, int r1, int c1, int r2, int c2, int isArea)
{
    if (!isArea)
    {
        if (!Em1(g, PTG_REF)) return 0;
        if (!Em16(g, (unsigned)r1)) return 0;
        return Em16(g, (unsigned)c1);
    }
    if (!Em1(g, PTG_AREA)) return 0;
    if (!Em16(g, (unsigned)r1)) return 0;
    if (!Em16(g, (unsigned)r2)) return 0;
    if (!Em16(g, (unsigned)c1)) return 0;
    return Em16(g, (unsigned)c2);
}

static int EmStr(Pg *g, const wchar_t *s, int n)
{
    if (n > 255) return 0;
    if (!Em1(g, PTG_STR)) return 0;
    if (!Em1(g, (unsigned)n)) return 0;     /* cch */
    if (!Em1(g, 1)) return 0;               /* grbitFrt = fHighByte(1) */
    for (int i = 0; i < n; i++)
    {
        unsigned u = (unsigned)s[i];
        if (u > 0xFFFF) u = 0x3F;
        if (!Em16(g, u)) return 0;
    }
    return 1;
}

static int EmNum(Pg *g, double v)
{
    if (v >= 0 && v <= 65535 && v == (double)(long)v)
    {
        if (!Em1(g, PTG_INT)) return 0;
        return Em16(g, (unsigned)(long)v);
    }
    if (!Em1(g, PTG_NUM)) return 0;
    unsigned char b[8];
    memcpy(b, &v, 8);
    return Em(g, b, 8);
}

static void EmExpr(Pg *g);

/* 一个"原子"：数字 / 文本 / 引用 / 区域 / 函数 / 括号 */
static void EmPrim(Pg *g)
{
    SkipWs(g);
    int ch = (int)*g->p;

    if (ch == L'(')
    {
        g->p++;
        EmExpr(g);
        SkipWs(g);
        if (*g->p == L')') g->p++;
        else g->err = 1;
        return;
    }
    if (ch == L'"')
    {
        g->p++;
        const wchar_t *s = g->p;
        int n = 0;
        while (*g->p && *g->p != L'"') { g->p++; n++; }
        if (*g->p != L'"') { g->err = 1; return; }
        if (!EmStr(g, s, n)) g->err = 1;
        g->p++;
        return;
    }
    if ((ch >= L'0' && ch <= L'9') || ch == L'.')
    {
        wchar_t *end = NULL;
        double v = wcstod(g->p, &end);
        if (!end || end == g->p) { g->err = 1; return; }
        g->p = end;
        if (!EmNum(g, v)) g->err = 1;
        return;
    }
    if (ch == L'$' || (ch >= L'A' && ch <= L'Z') || (ch >= L'a' && ch <= L'z'))
    {
        /* 函数？ */
        const wchar_t *q = g->p;
        if (*q == L'$') q++;
        int nn = 0;
        while ((*q >= L'A' && *q <= L'Z') || (*q >= L'a' && *q <= L'z')) { q++; nn++; }
        if (nn > 0 && *q == L'(')
        {
            const Fn *fn = NULL;
            for (int i = 0; FNS[i].name; i++)
            {
                int ln = (int)wcslen(FNS[i].name);
                if (ln != nn) continue;
                int same = 1;
                for (int k = 0; k < nn; k++)
                {
                    wchar_t a = g->p[k];
                    if (a >= L'a' && a <= L'z') a -= 32;
                    if (a != FNS[i].name[k]) { same = 0; break; }
                }
                if (same) { fn = &FNS[i]; break; }
            }
            if (!fn) { g->err = 1; return; }
            g->p = q + 1;
            int argc = 0;
            SkipWs(g);
            if (*g->p == L')')
            {
                g->p++;
            }
            else
            {
                for (;;)
                {
                    EmExpr(g);
                    argc++;
                    if (g->err) return;
                    SkipWs(g);
                    if (*g->p == L',') { g->p++; continue; }
                    if (*g->p == L')') { g->p++; break; }
                    g->err = 1;
                    return;
                }
            }
            /* 一律用 ptgFuncVar（带参数个数），固定参数函数也认，
               省得在 ptgFunc 的字节长度上猜错把文件写坏 */
            if (!Em1(g, PTG_FUNCVAR)) { g->err = 1; return; }
            if (!Em1(g, (unsigned)(argc | (fn->var ? 0x80 : 0)))) { g->err = 1; return; }
            if (!Em16(g, (unsigned)fn->id)) { g->err = 1; return; }
            return;
        }
        /* 引用 / 区域 */
        int r1 = 0, c1 = 0;
        if (!RdRef(g, &r1, &c1)) { g->err = 1; return; }
        SkipWs(g);
        if (*g->p == L'!') { g->err = 1; return; }   /* 跨表引用这一版不翻 */
        if (*g->p == L':')
        {
            g->p++;
            int r2 = 0, c2 = 0;
            if (!RdRef(g, &r2, &c2)) { g->err = 1; return; }
            if (r1 > r2) { int t = r1; r1 = r2; r2 = t; }
            if (c1 > c2) { int t = c1; c1 = c2; c2 = t; }
            if (!EmRef(g, r1, c1, r2, c2, 1)) g->err = 1;
            return;
        }
        if (!EmRef(g, r1, c1, c1, c1, 0)) g->err = 1;
        return;
    }
    g->err = 1;
}

static void EmPow(Pg *g)
{
    EmPrim(g);
    for (;;)
    {
        SkipWs(g);
        if (*g->p == L'^')
        {
            g->p++;
            EmPrim(g);
            if (g->err) return;
            if (!Em1(g, PTG_POWER)) g->err = 1;
        }
        else return;
    }
}

static void EmMul(Pg *g)
{
    SkipWs(g);
    if (*g->p == L'-') { g->p++; EmMul(g); if (!Em1(g, PTG_UMINUS)) g->err = 1; return; }
    if (*g->p == L'+') { g->p++; EmMul(g); if (!Em1(g, PTG_UPLUS)) g->err = 1; return; }
    EmPow(g);
    for (;;)
    {
        SkipWs(g);
        if (*g->p == L'*') { g->p++; EmPow(g); if (g->err) return; if (!Em1(g, PTG_MUL)) g->err = 1; }
        else if (*g->p == L'/') { g->p++; EmPow(g); if (g->err) return; if (!Em1(g, PTG_DIV)) g->err = 1; }
        else return;
    }
}

static void EmAdd(Pg *g)
{
    EmMul(g);
    for (;;)
    {
        SkipWs(g);
        if (*g->p == L'+') { g->p++; EmMul(g); if (g->err) return; if (!Em1(g, PTG_ADD)) g->err = 1; }
        else if (*g->p == L'-' && g->p[1] != L'=') { g->p++; EmMul(g); if (g->err) return; if (!Em1(g, PTG_SUB)) g->err = 1; }
        else return;
    }
}

static void EmCat(Pg *g)
{
    EmAdd(g);
    while (*g->p == L'&')
    {
        g->p++;
        EmAdd(g);
        if (g->err) return;
        if (!Em1(g, PTG_CONCAT)) g->err = 1;
    }
}

static void EmCmp(Pg *g)
{
    EmCat(g);
    SkipWs(g);
    int op = 0;
    const wchar_t *p = g->p;
    if (p[0] == L'<' && p[1] == L'>') { op = PTG_NE; g->p += 2; }
    else if (p[0] == L'<' && p[1] == L'=') { op = PTG_LE; g->p += 2; }
    else if (p[0] == L'>' && p[1] == L'=') { op = PTG_GE; g->p += 2; }
    else if (p[0] == L'<') { op = PTG_LT; g->p += 1; }
    else if (p[0] == L'>') { op = PTG_GT; g->p += 1; }
    else if (p[0] == L'=') { op = PTG_EQ; g->p += 1; }
    if (!op) return;
    EmCat(g);
    if (g->err) return;
    if (!Em1(g, (unsigned)op)) g->err = 1;
}

static void EmExpr(Pg *g)
{
    if (g->depth++ > 200) { g->err = 1; g->depth--; return; }
    EmCmp(g);
    g->depth--;
}

/* 百分号：只处理"原子后面直接跟 %"的简单情形 */
static void EmTop(Pg *g)
{
    EmExpr(g);
    while (*g->p == L'%')
    {
        g->p++;
        if (!Em1(g, PTG_PERCENT)) { g->err = 1; return; }
    }
}

int XlsPtg(const wchar_t *formula, unsigned char *out, int cap)
{
    if (!formula || !out || cap <= 0) return -1;
    Pg g;
    memset(&g, 0, sizeof(g));
    g.o = out;
    g.cap = cap;
    g.p = formula;
    while (*g.p == L'=' || *g.p == L' ') g.p++;
    EmTop(&g);
    SkipWs(&g);
    if (g.err || *g.p) return -1;
    if (g.n <= 0) return -1;
    return g.n;
}
