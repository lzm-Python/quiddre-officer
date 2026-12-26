/*
 * qcalc.c - 表格公式引擎（Quiddre Officer 3.0）
 *
 * 3.0 起不再是「数字表达式」：有了值类型（数字 / 文本 / 布尔 / 错误），
 * 于是 VLOOKUP、COUNTIF、LEFT/MID/LEN 这类函数才能真做，错误也能像 Excel 一样传播。
 *
 * 支持：
 *   引用     A1 / $A$1 / A$1 / $A1、区域 A1:B9、跨表前缀 Sheet1!A1（本表当成同表）
 *   运算     + - * / ^ %、& 连接、= <> < > <= >=、括号、正负号
 *   函数     SUM SUMIF COUNTIF AVERAGE MIN MAX COUNT COUNTA
 *            IF IFERROR AND OR NOT TRUE FALSE
 *            VLOOKUP HLOOKUP INDEX MATCH
 *            ROUND ROUNDUP ROUNDDOWN INT ABS MOD SQRT POWER
 *            LEN LEFT RIGHT MID TRIM UPPER LOWER EXACT CONCAT CONCATENATE
 *   错误     #DIV/0! #VALUE! #NAME? #REF! #NUM! #N/A #ERR! #CIRC!
 *
 * 纯 C，无第三方库；数字转文本手写，避开 locale。
 */
#include "qref.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define VC_MAX 640

/* 值类型 */
enum { VK_NUM = 0, VK_TXT = 1, VK_BOOL = 2, VK_ERR = 3 };

/* 错误码 */
enum { VE_NONE = 0, VE_DIV0 = 1, VE_VALUE = 2, VE_NAME = 3, VE_REF = 4, VE_NUM = 5, VE_NA = 6, VE_ERR = 7, VE_CIRC = 8 };

typedef struct {
    int     kind;
    double  n;
    int     err;
    wchar_t t[VC_MAX];
    int     tlen;
} Val;

typedef struct {
    QRef *s;
    const wchar_t *p;
    int err;          /* 0 = 没出错 */
    int depth;
} Cx;

typedef struct {
    int ok;
    int r1, c1, r2, c2;
} Rng;

static Val Expr(Cx *x);

/* ---------------- 基础工具 ---------------- */

static const wchar_t *ErrText(int e)
{
    switch (e)
    {
    case VE_DIV0: return L"#DIV/0!";
    case VE_VALUE: return L"#VALUE!";
    case VE_NAME: return L"#NAME?";
    case VE_REF: return L"#REF!";
    case VE_NUM: return L"#NUM!";
    case VE_NA: return L"#N/A";
    case VE_CIRC: return L"#CIRC!";
    default: return L"#ERR!";
    }
}

static Val VNum(double v)
{
    Val r;
    memset(&r, 0, sizeof(r));
    r.kind = VK_NUM;
    r.n = v;
    return r;
}

static Val VErr(int e)
{
    Val r;
    memset(&r, 0, sizeof(r));
    r.kind = VK_ERR;
    r.err = e;
    return r;
}

static Val VBool(int b)
{
    Val r;
    memset(&r, 0, sizeof(r));
    r.kind = VK_BOOL;
    r.n = b ? 1 : 0;
    return r;
}

static Val VTextN(const wchar_t *t, int n)
{
    Val r;
    memset(&r, 0, sizeof(r));
    r.kind = VK_TXT;
    if (!t) { r.tlen = 0; return r; }
    if (n < 0) n = (int)wcslen(t);
    if (n > VC_MAX - 1) n = VC_MAX - 1;
    memcpy(r.t, t, (size_t)n * sizeof(wchar_t));
    r.t[n] = 0;
    r.tlen = n;
    return r;
}

static Val VText(const wchar_t *t) { return VTextN(t, -1); }

static int IsErrV(Val v) { return v.kind == VK_ERR; }

/* 数值：文本里能读成数就用，读不出算 #VALUE!；空文本算 0 */
static int ToNum(Val v, double *out)
{
    if (v.kind == VK_NUM || v.kind == VK_BOOL) { *out = v.n; return 1; }
    if (v.kind == VK_TXT)
    {
        if (!v.t[0]) { *out = 0; return 1; }
        wchar_t *end = NULL;
        double d = wcstod(v.t, &end);
        if (end && end != v.t) { *out = d; return 1; }
    }
    return 0;
}

/* 文本化：数字按常规格式，布尔 TRUE/FALSE，错误给错误串 */
static const wchar_t *ToText(Val v, wchar_t *buf, int cap)
{
    if (v.kind == VK_TXT)
    {
        int n = v.tlen < cap - 1 ? v.tlen : cap - 1;
        if (n > 0) memcpy(buf, v.t, (size_t)n * sizeof(wchar_t));
        buf[n < 0 ? 0 : n] = 0;
        return buf;
    }
    if (v.kind == VK_ERR) return ErrText(v.err);
    if (v.kind == VK_BOOL) return v.n != 0 ? L"TRUE" : L"FALSE";
    QCalcNumStr(v.n, buf, cap);
    return buf;
}

/* 真值：数字非 0、布尔、非空文本都可能为真；"FALSE" 文本算假 */
static int ToBool(Val v)
{
    if (v.kind == VK_BOOL) return v.n != 0;
    if (v.kind == VK_NUM) return v.n != 0;
    if (v.kind == VK_TXT)
    {
        if (!v.t[0]) return 0;
        if (!wcscmp(v.t, L"FALSE") || !wcscmp(v.t, L"false")) return 0;
        if (!wcscmp(v.t, L"TRUE") || !wcscmp(v.t, L"true")) return 1;
        double d = 0;
        if (ToNum(v, &d)) return d != 0;
        return 1;
    }
    return 0;
}

/* 比较：数字按数值比，文本按字典序（Excel 里数字永远小于文本，这里从简） */
static int CmpVals(Val a, Val b, int *err)
{
    *err = 0;
    if (a.kind == VK_TXT || b.kind == VK_TXT)
    {
        if (a.kind == VK_TXT && b.kind == VK_TXT) return wcscmp(a.t, b.t) < 0 ? -1 : (wcscmp(a.t, b.t) > 0 ? 1 : 0);
        if (a.kind == VK_TXT) return 1;    /* 文本 > 数字 */
        return -1;
    }
    double da, db;
    if (!ToNum(a, &da) || !ToNum(b, &db)) { *err = VE_VALUE; return 0; }
    return da < db ? -1 : (da > db ? 1 : 0);
}

static void SkipWs(Cx *x)
{
    while (*x->p == L' ' || *x->p == L'\t' || *x->p == L'\n' || *x->p == L'\r') x->p++;
}

static int Eat(Cx *x, int ch)
{
    SkipWs(x);
    if ((int)*x->p == ch) { x->p++; return 1; }
    return 0;
}

static int ColFromName(const wchar_t *w, int n)
{
    if (n <= 0 || n > 3) return -1;
    int v = 0;
    for (int i = 0; i < n; i++)
    {
        wchar_t c = w[i];
        if (c >= L'a' && c <= L'z') c -= 32;
        if (c < L'A' || c > L'Z') return -1;
        v = v * 26 + (c - L'A' + 1);
    }
    return v - 1;
}

/* 读一个引用：$A$1 之类，$ 只记下绝对/相对，单格求值时不影响结果 */
static int ReadRef(Cx *x, int *r, int *c)
{
    SkipWs(x);
    const wchar_t *q = x->p;
    if (*q == L'$') q++;
    int cn = 0;
    while ((*q >= L'A' && *q <= L'Z') || (*q >= L'a' && *q <= L'z')) { q++; cn++; }
    if (cn == 0) return 0;
    if (*q == L'$') q++;
    const wchar_t *rs = q;
    int rn = 0;
    while (*q >= L'0' && *q <= L'9') { q++; rn++; }
    if (rn == 0) return 0;
    const wchar_t *cs = x->p;
    if (*cs == L'$') cs++;
    int col = ColFromName(cs, cn);
    if (col < 0) return 0;
    int row = 0;
    for (int i = 0; i < rn; i++) row = row * 10 + (int)(rs[i] - L'0');
    row -= 1;
    if (row < 0) return 0;
    *r = row; *c = col;
    x->p = q;
    return 1;
}

/* ---------------- 单元格取值 ---------------- */

static Val EvalCell(QRef *s, int r, int c);

/* 不带公式的格：文本能读成数就当数字，否则文本；空格给 0 */
static Val PlainCell(const QRefCellT *x)
{
    if (!x || !x->t || !x->len) return VNum(0);
    double d = 0;
    wchar_t *end = NULL;
    d = wcstod(x->t, &end);
    if (end && end != x->t && *end == 0) return VNum(d);
    return VTextN(x->t, x->len);
}

/* 读格（含公式格，走求值缓存） */
static Val CellVal(QRef *s, int r, int c)
{
    if (r < 0 || c < 0 || r >= s->rows || c >= s->cols) return VErr(VE_REF);
    QRefCellT *x = &s->c[(size_t)r * s->cols + c];
    if (x->f && x->flen) return EvalCell(s, r, c);
    return PlainCell(x);
}

/* ---------------- 区域 ---------------- */

static void RngNorm(Rng *g)
{
    if (g->r1 > g->r2) { int t = g->r1; g->r1 = g->r2; g->r2 = t; }
    if (g->c1 > g->c2) { int t = g->c1; g->c1 = g->c2; g->c2 = t; }
}

/* 试着把当前位置读成 区域/单格；不是引用就把指针还原 */
static int TryRange(Cx *x, Rng *g)
{
    const wchar_t *save = x->p;
    int r1 = 0, c1 = 0, r2 = 0, c2 = 0;
    memset(g, 0, sizeof(*g));
    if (!ReadRef(x, &r1, &c1)) { x->p = save; return 0; }
    if (*x->p == L'!')   /* Sheet1!A1 这种前缀，反正只有一个表 */
    {
        x->p++;
        if (!ReadRef(x, &r1, &c1)) { x->p = save; return 0; }
    }
    SkipWs(x);
    if (*x->p == L':')
    {
        x->p++;
        if (!ReadRef(x, &r2, &c2))
        {
            /* A1:A 这种残缺区域，当单格 */
            x->p = save;
            return 0;
        }
        if (*x->p == L'!')
        {
            x->p++;
            if (!ReadRef(x, &r2, &c2)) { x->p = save; return 0; }
        }
        g->ok = 2;
    }
    else g->ok = 1;
    g->r1 = r1; g->c1 = c1;
    g->r2 = r2; g->c2 = c2;
    if (g->ok == 1) { g->r2 = r1; g->c2 = c1; }
    RngNorm(g);
    return 1;
}

/* ---------------- 函数参数 ---------------- */

/* 读一个参数，可能是区域、也可能是表达式；返回区域在 rg 里（有就算） */
static Val Arg(Cx *x, Rng *rg)
{
    Rng g;
    const wchar_t *save = x->p;
    if (TryRange(x, &g))
    {
        SkipWs(x);
        /* 区域后面还接着运算符，就不是纯区域参数（例如 SUM(A1:A3)+1 不会出现，
           但 IF(A1:A3,B1,C1) 这种数组语义不支持），退回表达式 */
        if (*x->p == 0 || *x->p == L',' || *x->p == L')')
        {
            *rg = g;
            /* 单格引用在标量上下文里要拿它的值（IFERROR(A1,...) 这类靠这个） */
            if (g.r1 == g.r2 && g.c1 == g.c2) return CellVal(x->s, g.r1, g.c1);
            return VNum(0);
        }
        x->p = save;
    }
    memset(rg, 0, sizeof(*rg));
    return Expr(x);
}

/* 遍历区域里的格，把统计需要的都攒起来 */
typedef struct {
    double sum;
    int    cnt;      /* 数字个数 */
    int    cnta;     /* 非空个数 */
    double mn, mx;
} Acc;

static void AccAddNum(Acc *a, double v)
{
    if (a->cnt == 0) { a->mn = a->mx = v; }
    else { if (v < a->mn) a->mn = v; if (v > a->mx) a->mx = v; }
    a->sum += v;
    a->cnt++;
    a->cnta++;
}

/* 区域统计：只吃数字的（SUM/AVG/MIN/MAX/COUNT），文本跳过 */
static Acc WalkNums(QRef *s, const Rng *g)
{
    Acc a;
    memset(&a, 0, sizeof(a));
    for (int r = g->r1; r <= g->r2; r++)
        for (int c = g->c1; c <= g->c2; c++)
        {
            if (r < 0 || c < 0 || r >= s->rows || c >= s->cols) continue;
            Val v = CellVal(s, r, c);
            if (v.kind == VK_ERR) continue;
            if (v.kind == VK_NUM || (v.kind == VK_BOOL)) AccAddNum(&a, v.n);
            else if (v.kind == VK_TXT && v.t[0])
            {
                double d = 0;
                wchar_t *end = NULL;
                d = wcstod(v.t, &end);
                if (end && end != v.t && *end == 0) AccAddNum(&a, d);
                else a.cnta++;   /* 文本算"非空"，不算数字 */
            }
        }
    return a;
}

/* COUNTIF / SUMIF 的条件：">10"、"<=5"、"<>x"、"x"、数字 */
typedef struct {
    int    op;      /* 0 = 等于 1 = 大于 2 = 小于 3 = >= 4 = <= 5 = <> */
    Val    v;
    int    isNum;
} Crit;

static Crit MakeCrit(QRef *s, Val raw)
{
    Crit k;
    memset(&k, 0, sizeof(k));
    wchar_t buf[VC_MAX];
    const wchar_t *t = ToText(raw, buf, VC_MAX);
    k.v = VText(t);
    if (t[0] == L'>' && t[1] == L'=') { k.op = 3; t += 2; }
    else if (t[0] == L'<' && t[1] == L'=') { k.op = 4; t += 2; }
    else if (t[0] == L'<' && t[1] == L'>') { k.op = 5; t += 2; }
    else if (t[0] == L'>') { k.op = 1; t += 1; }
    else if (t[0] == L'<') { k.op = 2; t += 1; }
    else if (t[0] == L'=') { k.op = 0; t += 1; }
    else k.op = 0;
    while (*t == L' ') t++;
    k.v = VText(t);
    wchar_t *end = NULL;
    wcstod(t, &end);
    k.isNum = (end && end != t && *end == 0);
    (void)s;
    return k;
}

static int CritHit(const Crit *k, Val v)
{
    if (v.kind == VK_ERR) return 0;
    if (k->isNum)
    {
        double d = 0;
        if (!ToNum(v, &d)) return 0;
        double c = wcstod(k->v.t, NULL);
        switch (k->op)
        {
        case 0: return d == c;
        case 1: return d > c;
        case 2: return d < c;
        case 3: return d >= c;
        case 4: return d <= c;
        case 5: return d != c;
        }
        return 0;
    }
    wchar_t buf[VC_MAX];
    const wchar_t *t = ToText(v, buf, VC_MAX);
    int eq = !wcscmp(t, k->v.t);
    switch (k->op)
    {
    case 0: return eq;
    case 5: return !eq;
    default:
    {
        int cmp = wcscmp(t, k->v.t);
        if (k->op == 1) return cmp > 0;
        if (k->op == 2) return cmp < 0;
        if (k->op == 3) return cmp >= 0;
        if (k->op == 4) return cmp <= 0;
        return 0;
    }
    }
}

/* ---------------- 函数实现 ---------------- */

static int EqName(const wchar_t *name, int n, const wchar_t *lit)
{
    int ln = (int)wcslen(lit);
    if (n != ln) return 0;
    for (int i = 0; i < n; i++)
    {
        wchar_t a = name[i], b = lit[i];
        if (a >= L'a' && a <= L'z') a -= 32;
        if (a != b) return 0;
    }
    return 1;
}

/* 读函数名后面的 "("，读完名和括号 */
static int ReadName(Cx *x, const wchar_t **nm, int *nn)
{
    SkipWs(x);
    const wchar_t *q = x->p;
    int n = 0;
    while ((*q >= L'A' && *q <= L'Z') || (*q >= L'a' && *q <= L'z')) { q++; n++; }
    if (n == 0 || n > 20) return 0;
    *nm = x->p;
    *nn = n;
    if (*q != L'(') return 0;    /* 名字后面必须紧跟括号才算函数（Excel 允许空格，这里不认） */
    x->p = q + 1;
    return 1;
}

static Val FuncCall(Cx *x, const wchar_t *name, int nn)
{
    Rng g;

    /* ---- 求和类 ---- */
    if (EqName(name, nn, L"SUM") || EqName(name, nn, L"AVERAGE") || EqName(name, nn, L"AVG")
        || EqName(name, nn, L"MIN") || EqName(name, nn, L"MAX") || EqName(name, nn, L"COUNT")
        || EqName(name, nn, L"COUNTA"))
    {
        int isAvg = EqName(name, nn, L"AVERAGE") || EqName(name, nn, L"AVG");
        int isMin = EqName(name, nn, L"MIN");
        int isMax = EqName(name, nn, L"MAX");
        int isCnt = EqName(name, nn, L"COUNT");
        int isCntA = EqName(name, nn, L"COUNTA");
        Acc tot;
        memset(&tot, 0, sizeof(tot));
        int any = 0;
        do
        {
            Val v = Arg(x, &g);
            if (IsErrV(v)) return v;   /* 参数里带错误就整体报错 */
            if (g.ok)
            {
                Acc a = WalkNums(x->s, &g);
                if (!any) { tot = a; any = 1; }
                else
                {
                    if (tot.cnt == 0) { tot.mn = a.mn; tot.mx = a.mx; }
                    else if (a.cnt > 0) { if (a.mn < tot.mn) tot.mn = a.mn; if (a.mx > tot.mx) tot.mx = a.mx; }
                    tot.sum += a.sum; tot.cnt += a.cnt; tot.cnta += a.cnta;
                }
            }
            else
            {
                if (v.kind == VK_TXT)
                {
                    tot.cnta++;
                    double d = 0;
                    wchar_t *end = NULL;
                    d = wcstod(v.t, &end);
                    if (v.t[0] && end && end != v.t && *end == 0) AccAddNum(&tot, d);
                }
                else if (v.kind == VK_NUM || v.kind == VK_BOOL) AccAddNum(&tot, v.n);
                if (!any) any = 1;
            }
        } while (Eat(x, L','));
        if (isCnt) return VNum((double)tot.cnt);
        if (isCntA) return VNum((double)tot.cnta);
        if (isAvg) return VNum(tot.cnt ? tot.sum / tot.cnt : 0);
        if (isMin) return VNum(tot.cnt ? tot.mn : 0);
        if (isMax) return VNum(tot.cnt ? tot.mx : 0);
        return VNum(tot.sum);
    }

    /* ---- 条件统计 ---- */
    if (EqName(name, nn, L"COUNTIF") || EqName(name, nn, L"SUMIF"))
    {
        int isSum = EqName(name, nn, L"SUMIF");
        Rng gr;
        Val vr = Arg(x, &gr);
        if (IsErrV(vr)) return vr;
        if (!gr.ok) return VErr(VE_VALUE);
        if (!Eat(x, L',')) return VErr(VE_VALUE);
        Rng gc;
        Val vc = Arg(x, &gc);
        if (IsErrV(vc)) return vc;
        Crit k = MakeCrit(x->s, vc);
        Rng gs;
        memset(&gs, 0, sizeof(gs));
        int haveSum = 0;
        if (isSum && Eat(x, L',')) { Val vs = Arg(x, &gs); if (IsErrV(vs)) return vs; haveSum = gs.ok; }
        double sum = 0;
        int cnt = 0;
        for (int r = gr.r1; r <= gr.r2; r++)
            for (int c = gr.c1; c <= gr.c2; c++)
            {
                if (r < 0 || c < 0 || r >= x->s->rows || c >= x->s->cols) continue;
                Val v = CellVal(x->s, r, c);
                if (!CritHit(&k, v)) continue;
                cnt++;
                if (!isSum) continue;
                int rr = r - gr.r1, cc = c - gr.c1;
                if (haveSum)
                    v = CellVal(x->s, gs.r1 + rr, gs.c1 + cc);
                double d = 0;
                if (ToNum(v, &d)) sum += d;
            }
        return isSum ? VNum(sum) : VNum((double)cnt);
    }

    /* ---- 逻辑 ---- */
    if (EqName(name, nn, L"IF"))
    {
        Val c = Arg(x, &g);
        if (IsErrV(c)) return c;
        if (!Eat(x, L',')) return VErr(VE_VALUE);
        Val a = Arg(x, &g);
        int hasB = Eat(x, L',');
        Val b = hasB ? Arg(x, &g) : VBool(0);
        return ToBool(c) ? a : b;
    }
    if (EqName(name, nn, L"IFERROR"))
    {
        Val v = Arg(x, &g);
        if (!Eat(x, L',')) return VErr(VE_VALUE);
        Val alt = Arg(x, &g);
        return IsErrV(v) ? alt : v;
    }
    if (EqName(name, nn, L"AND") || EqName(name, nn, L"OR"))
    {
        int isAnd = EqName(name, nn, L"AND");
        int r0 = isAnd ? 1 : 0;
        do
        {
            Val v = Arg(x, &g);
            if (IsErrV(v)) return v;
            int b = ToBool(v);
            if (isAnd && !b) r0 = 0;
            if (!isAnd && b) r0 = 1;
        } while (Eat(x, L','));
        return VBool(r0);
    }
    if (EqName(name, nn, L"NOT"))
    {
        Val v = Arg(x, &g);
        if (IsErrV(v)) return v;
        return VBool(!ToBool(v));
    }

    /* ---- 查表 ---- */
    if (EqName(name, nn, L"VLOOKUP") || EqName(name, nn, L"HLOOKUP"))
    {
        int isH = EqName(name, nn, L"HLOOKUP");
        Val key = Arg(x, &g);
        if (IsErrV(key)) return key;
        if (!Eat(x, L',')) return VErr(VE_VALUE);
        Val vt = Arg(x, &g);
        if (IsErrV(vt)) return vt;
        Rng gt = g;
        if (!gt.ok) return VErr(VE_VALUE);
        if (!Eat(x, L',')) return VErr(VE_VALUE);
        Val vi = Arg(x, &g);
        double idx = 0;
        if (!ToNum(vi, &idx)) return VErr(VE_VALUE);
        if (Eat(x, L',')) Arg(x, &g);   /* 第 4 个参数：近似匹配开关，按精确匹配处理 */
        int k = (int)idx;
        if (k < 1) return VErr(VE_NA);
        int hit = -1;
        if (!isH)
        {
            for (int r = gt.r1; r <= gt.r2; r++)
            {
                Val v = CellVal(x->s, r, gt.c1);
                int e2 = 0;
                if (v.kind == VK_ERR) continue;
                if (CmpVals(v, key, &e2) == 0) { hit = r; break; }
            }
            if (hit < 0) return VErr(VE_NA);
            return CellVal(x->s, hit, gt.c1 + k - 1);
        }
        for (int c = gt.c1; c <= gt.c2; c++)
        {
            Val v = CellVal(x->s, gt.r1, c);
            int e2 = 0;
            if (v.kind == VK_ERR) continue;
            if (CmpVals(v, key, &e2) == 0) { hit = c; break; }
        }
        if (hit < 0) return VErr(VE_NA);
        return CellVal(x->s, gt.r1 + k - 1, hit);
    }
    if (EqName(name, nn, L"INDEX"))
    {
        Val vr = Arg(x, &g);
        if (IsErrV(vr)) return vr;
        Rng gr = g;
        if (!gr.ok) return VErr(VE_VALUE);
        double rr = 1, cc = 1;
        if (Eat(x, L','))
        {
            Val v1 = Arg(x, &g);
            if (!ToNum(v1, &rr)) return VErr(VE_VALUE);
            if (Eat(x, L','))
            {
                Val v2 = Arg(x, &g);
                if (!ToNum(v2, &cc)) return VErr(VE_VALUE);
            }
        }
        int r = gr.r1 + (int)rr - 1, c = gr.c1 + (int)cc - 1;
        if (r < gr.r1 || r > gr.r2 || c < gr.c1 || c > gr.c2) return VErr(VE_REF);
        return CellVal(x->s, r, c);
    }
    if (EqName(name, nn, L"MATCH"))
    {
        Val key = Arg(x, &g);
        if (IsErrV(key)) return key;
        if (!Eat(x, L',')) return VErr(VE_VALUE);
        Val vr = Arg(x, &g);
        if (IsErrV(vr)) return vr;
        Rng gr = g;
        if (!gr.ok) return VErr(VE_VALUE);
        if (Eat(x, L',')) Arg(x, &g);   /* 第 3 个参数：匹配方式，按精确匹配处理 */
        int idx = 0;
        for (int r = gr.r1; r <= gr.r2; r++)
            for (int c = gr.c1; c <= gr.c2; c++)
            {
                idx++;
                Val v = CellVal(x->s, r, c);
                int e2 = 0;
                if (v.kind == VK_ERR) continue;
                if (CmpVals(v, key, &e2) == 0) return VNum((double)idx);
            }
        return VErr(VE_NA);
    }

    /* ---- 数学 ---- */
    if (EqName(name, nn, L"ABS") || EqName(name, nn, L"INT") || EqName(name, nn, L"SQRT"))
    {
        Val v = Arg(x, &g);
        double d = 0;
        if (IsErrV(v)) return v;
        if (!ToNum(v, &d)) return VErr(VE_VALUE);
        if (EqName(name, nn, L"ABS")) return VNum(fabs(d));
        if (EqName(name, nn, L"INT")) return VNum(floor(d));
        if (d < 0) return VErr(VE_NUM);
        return VNum(sqrt(d));
    }
    if (EqName(name, nn, L"ROUND") || EqName(name, nn, L"ROUNDUP") || EqName(name, nn, L"ROUNDDOWN"))
    {
        Val v = Arg(x, &g);
        double d = 0, dig = 0;
        if (IsErrV(v)) return v;
        if (!ToNum(v, &d)) return VErr(VE_VALUE);
        if (Eat(x, L','))
        {
            Val vd = Arg(x, &g);
            if (IsErrV(vd)) return vd;
            if (!ToNum(vd, &dig)) return VErr(VE_VALUE);
        }
        double m = pow(10.0, dig);
        double s = d * m;
        if (EqName(name, nn, L"ROUNDUP")) return VNum((s >= 0 ? ceil(s) : floor(s)) / m);
        if (EqName(name, nn, L"ROUNDDOWN")) return VNum((s >= 0 ? floor(s) : ceil(s)) / m);
        return VNum((s >= 0 ? floor(s + 0.5) : ceil(s - 0.5)) / m);
    }
    if (EqName(name, nn, L"MOD") || EqName(name, nn, L"POWER"))
    {
        Val va = Arg(x, &g);
        double a = 0, b = 0;
        if (IsErrV(va)) return va;
        if (!ToNum(va, &a)) return VErr(VE_VALUE);
        if (!Eat(x, L',')) return VErr(VE_VALUE);
        Val vb = Arg(x, &g);
        if (IsErrV(vb)) return vb;
        if (!ToNum(vb, &b)) return VErr(VE_VALUE);
        if (EqName(name, nn, L"POWER")) return VNum(pow(a, b));
        if (b == 0) return VErr(VE_DIV0);
        double r = fmod(a, b);
        if (r != 0 && ((r < 0) != (b < 0))) r += b;
        return VNum(r);
    }

    /* ---- 文本 ---- */
    if (EqName(name, nn, L"LEN") || EqName(name, nn, L"TRIM") || EqName(name, nn, L"UPPER") || EqName(name, nn, L"LOWER"))
    {
        Val v = Arg(x, &g);
        if (IsErrV(v)) return v;
        wchar_t buf[VC_MAX];
        const wchar_t *t = ToText(v, buf, VC_MAX);
        if (EqName(name, nn, L"LEN")) return VNum((double)wcslen(t));
        if (EqName(name, nn, L"TRIM"))
        {
            wchar_t o[VC_MAX];
            int k = 0, sp = 0;
            while (*t == L' ') t++;
            for (; *t; t++)
            {
                if (*t == L' ') { sp = 1; continue; }
                if (sp && k) o[k++] = L' ';
                sp = 0;
                if (k < VC_MAX - 1) o[k++] = *t;
            }
            o[k] = 0;
            return VText(o);
        }
        wchar_t o[VC_MAX];
        int k = 0;
        for (const wchar_t *q = t; *q && k < VC_MAX - 1; q++)
        {
            wchar_t ch = *q;
            if (EqName(name, nn, L"UPPER")) { if (ch >= L'a' && ch <= L'z') ch -= 32; }
            else { if (ch >= L'A' && ch <= L'Z') ch += 32; }
            o[k++] = ch;
        }
        o[k] = 0;
        return VText(o);
    }
    if (EqName(name, nn, L"LEFT") || EqName(name, nn, L"RIGHT"))
    {
        Val v = Arg(x, &g);
        if (IsErrV(v)) return v;
        wchar_t buf[VC_MAX];
        const wchar_t *t = ToText(v, buf, VC_MAX);
        double d = 1;
        if (Eat(x, L','))
        {
            Val vn = Arg(x, &g);
            if (IsErrV(vn)) return vn;
            if (!ToNum(vn, &d)) return VErr(VE_VALUE);
        }
        int n = (int)d;
        int L = (int)wcslen(t);
        if (n < 0) return VErr(VE_VALUE);
        if (n > L) n = L;
        if (EqName(name, nn, L"LEFT")) return VTextN(t, n);
        return VTextN(t + (L - n), n);
    }
    if (EqName(name, nn, L"MID"))
    {
        Val v = Arg(x, &g);
        if (IsErrV(v)) return v;
        wchar_t buf[VC_MAX];
        const wchar_t *t = ToText(v, buf, VC_MAX);
        double st = 1, ln = 0;
        if (!Eat(x, L',')) return VErr(VE_VALUE);
        Val vs = Arg(x, &g);
        if (IsErrV(vs)) return vs;
        if (!ToNum(vs, &st)) return VErr(VE_VALUE);
        if (!Eat(x, L',')) return VErr(VE_VALUE);
        Val vl = Arg(x, &g);
        if (IsErrV(vl)) return vl;
        if (!ToNum(vl, &ln)) return VErr(VE_VALUE);
        int L = (int)wcslen(t);
        int s0 = (int)st - 1;
        if (s0 < 0 || s0 >= L || ln <= 0) return VText(L"");
        int n = (int)ln;
        if (s0 + n > L) n = L - s0;
        return VTextN(t + s0, n);
    }
    if (EqName(name, nn, L"EXACT"))
    {
        Val a = Arg(x, &g);
        if (IsErrV(a)) return a;
        if (!Eat(x, L',')) return VErr(VE_VALUE);
        Val b = Arg(x, &g);
        if (IsErrV(b)) return b;
        wchar_t b1[VC_MAX], b2[VC_MAX];
        return VBool(!wcscmp(ToText(a, b1, VC_MAX), ToText(b, b2, VC_MAX)));
    }
    if (EqName(name, nn, L"CONCAT") || EqName(name, nn, L"CONCATENATE"))
    {
        wchar_t o[VC_MAX];
        int k = 0;
        do
        {
            Val v = Arg(x, &g);
            if (IsErrV(v)) return v;
            wchar_t buf[VC_MAX];
            const wchar_t *t = ToText(v, buf, VC_MAX);
            for (const wchar_t *q = t; *q && k < VC_MAX - 1; q++) o[k++] = *q;
        } while (Eat(x, L','));
        o[k] = 0;
        return VText(o);
    }

    return VErr(VE_NAME);
}

/* ---------------- 表达式解析 ---------------- */

static Val Primary(Cx *x)
{
    SkipWs(x);
    int ch = (int)*x->p;

    if (ch == L'(')
    {
        x->p++;
        Val v = Expr(x);
        if (!Eat(x, L')') && !IsErrV(v)) return VErr(VE_VALUE);
        return v;
    }
    if (ch == L'"')
    {
        x->p++;
        const wchar_t *s0 = x->p;
        wchar_t o[VC_MAX];
        int k = 0;
        while (*x->p && *x->p != L'"')
        {
            if (k < VC_MAX - 1) o[k++] = *x->p;
            x->p++;
        }
        o[k] = 0;
        if (*x->p == L'"') x->p++;
        (void)s0;
        return VTextN(o, k);
    }
    if ((ch >= L'0' && ch <= L'9') || ch == L'.')
    {
        wchar_t *end = NULL;
        double v = wcstod(x->p, &end);
        x->p = end;
        return VNum(v);
    }
    if (ch == L'$' || (ch >= L'A' && ch <= L'Z') || (ch >= L'a' && ch <= L'z'))
    {
        /* TRUE / FALSE */
        {
            const wchar_t *q = x->p;
            int n = 0;
            while ((*q >= L'A' && *q <= L'Z') || (*q >= L'a' && *q <= L'z')) { q++; n++; }
            if (*q != L'(')
            {
                if (EqName(x->p, n, L"TRUE")) { x->p = q; return VBool(1); }
                if (EqName(x->p, n, L"FALSE")) { x->p = q; return VBool(0); }
            }
        }
        /* 函数？名字后面紧跟括号 */
        {
            const wchar_t *nm = NULL;
            int nn = 0;
            const wchar_t *save = x->p;
            if (ReadName(x, &nm, &nn))
            {
                Val v = FuncCall(x, nm, nn);
                if (!Eat(x, L')') && !IsErrV(v))
                {
                    /* 参数没读完就遇到 ')' 以外的，退回去当引用处理 */
                    x->p = save;
                    return VErr(VE_NAME);
                }
                return v;
            }
            x->p = save;
        }
        Rng g;
        if (TryRange(x, &g))
        {
            if (g.r1 == g.r2 && g.c1 == g.c2)
                return CellVal(x->s, g.r1, g.c1);
            /* 单值上下文里出现区域：取左上角，和 Excel 隐式交集近似 */
            return CellVal(x->s, g.r1, g.c1);
        }
        x->p++;
        return VNum(0);
    }
    if (ch == 0) { x->p++; return VErr(VE_VALUE); }
    x->p++;
    return VNum(0);
}

static Val Unary(Cx *x);

static Val Pow(Cx *x)
{
    Val v = Unary(x);
    while (!IsErrV(v) && Eat(x, L'^'))
    {
        Val e = Unary(x);
        double a = 0, b = 0;
        if (IsErrV(e)) return e;
        if (!ToNum(v, &a) || !ToNum(e, &b)) return VErr(VE_VALUE);
        v = VNum(pow(a, b));
    }
    return v;
}

static Val Mul(Cx *x)
{
    Val v = Pow(x);
    for (;;)
    {
        SkipWs(x);
        if (*x->p == L'*')
        {
            x->p++;
            Val r = Pow(x);
            double a = 0, b = 0;
            if (IsErrV(v)) return v;
            if (IsErrV(r)) return r;
            if (!ToNum(v, &a) || !ToNum(r, &b)) return VErr(VE_VALUE);
            v = VNum(a * b);
        }
        else if (*x->p == L'/')
        {
            x->p++;
            Val r = Pow(x);
            double a = 0, b = 0;
            if (IsErrV(v)) return v;
            if (IsErrV(r)) return r;
            if (!ToNum(v, &a) || !ToNum(r, &b)) return VErr(VE_VALUE);
            if (b == 0) return VErr(VE_DIV0);
            v = VNum(a / b);
        }
        else break;
    }
    return v;
}

static Val Add(Cx *x)
{
    Val v = Mul(x);
    for (;;)
    {
        SkipWs(x);
        if (*x->p == L'+')
        {
            x->p++;
            Val r = Mul(x);
            double a = 0, b = 0;
            if (IsErrV(v)) return v;
            if (IsErrV(r)) return r;
            if (!ToNum(v, &a) || !ToNum(r, &b)) return VErr(VE_VALUE);
            v = VNum(a + b);
        }
        else if (*x->p == L'-')
        {
            x->p++;
            Val r = Mul(x);
            double a = 0, b = 0;
            if (IsErrV(v)) return v;
            if (IsErrV(r)) return r;
            if (!ToNum(v, &a) || !ToNum(r, &b)) return VErr(VE_VALUE);
            v = VNum(a - b);
        }
        else break;
    }
    return v;
}

static Val Cat(Cx *x)
{
    Val v = Add(x);
    while (*x->p == L'&')
    {
        x->p++;
        Val r = Add(x);
        if (IsErrV(v)) return v;
        if (IsErrV(r)) return r;
        wchar_t b1[VC_MAX], b2[VC_MAX], o[VC_MAX];
        const wchar_t *t1 = ToText(v, b1, VC_MAX);
        const wchar_t *t2 = ToText(r, b2, VC_MAX);
        int k = 0;
        for (const wchar_t *q = t1; *q && k < VC_MAX - 1; q++) o[k++] = *q;
        for (const wchar_t *q = t2; *q && k < VC_MAX - 1; q++) o[k++] = *q;
        o[k] = 0;
        v = VText(o);
    }
    return v;
}

static Val Cmp(Cx *x)
{
    Val a = Cat(x);
    SkipWs(x);
    const wchar_t *p = x->p;
    int op = 0;   /* 1 = 2 = 3 <> 4 < 5 > 6 <= 7 >= */
    if (p[0] == L'<' && p[1] == L'>') { op = 3; x->p += 2; }
    else if (p[0] == L'<' && p[1] == L'=') { op = 6; x->p += 2; }
    else if (p[0] == L'>' && p[1] == L'=') { op = 7; x->p += 2; }
    else if (p[0] == L'<') { op = 4; x->p += 1; }
    else if (p[0] == L'>') { op = 5; x->p += 1; }
    else if (p[0] == L'=') { op = 1; x->p += 1; }
    if (!op) return a;
    Val b = Cat(x);
    if (IsErrV(a)) return a;
    if (IsErrV(b)) return b;
    int e = 0;
    int c = CmpVals(a, b, &e);
    if (e) return VErr(e);
    switch (op)
    {
    case 1: return VBool(c == 0);
    case 2: return VBool(c == 0);
    case 3: return VBool(c != 0);
    case 4: return VBool(c < 0);
    case 5: return VBool(c > 0);
    case 6: return VBool(c <= 0);
    case 7: return VBool(c >= 0);
    }
    return VNum(0);
}

static Val UnaryPct(Cx *x)
{
    Val v = Primary(x);
    while (!IsErrV(v) && *x->p == L'%')
    {
        x->p++;
        double d = 0;
        if (!ToNum(v, &d)) return VErr(VE_VALUE);
        v = VNum(d / 100.0);
    }
    return v;
}

static Val Unary(Cx *x)
{
    SkipWs(x);
    if (*x->p == L'-')
    {
        x->p++;
        Val v = Unary(x);
        if (IsErrV(v)) return v;
        double d = 0;
        if (!ToNum(v, &d)) return VErr(VE_VALUE);
        return VNum(-d);
    }
    if (*x->p == L'+') { x->p++; return Unary(x); }
    return UnaryPct(x);
}

static Val Expr(Cx *x)
{
    if (++x->depth > 220) { x->depth--; return VErr(VE_ERR); }
    Val v = Cmp(x);
    x->depth--;
    return v;
}

/* ---------------- 对外接口 ---------------- */

/* 数字转文本：去掉多余的 0，免得 0.1+0.2 显示成 0.30000000000000004 */
void QCalcNumStr(double v, wchar_t *out, int cap)
{
    if (cap <= 0) return;
    if (v != v) { wcsncpy(out, L"#NUM!", (size_t)(cap - 1)); out[cap - 1] = 0; return; }
    if (v > 1e17 || v < -1e17) { swprintf(out, (size_t)cap, L"%.6e", v); return; }

    wchar_t tmp[64];
    swprintf(tmp, 64, L"%.10f", v);
    int neg = 0;
    wchar_t *p = tmp;
    if (*p == L'-') { neg = 1; p++; }
    wchar_t buf[80];
    int k = 0;
    while (*p && *p != L'.') buf[k++] = *p++;
    if (*p == L'.')
    {
        p++;
        wchar_t fr[32];
        int nf = 0;
        while (*p && nf < 31) fr[nf++] = *p++;
        while (nf > 0 && fr[nf - 1] == L'0') nf--;
        if (nf > 0)
        {
            buf[k++] = L'.';
            for (int j = 0; j < nf; j++) buf[k++] = fr[j];
        }
    }
    buf[k] = 0;
    if (k == 0) { buf[k++] = L'0'; buf[k] = 0; }
    if (neg) { out[0] = L'-'; wcsncpy(out + 1, buf, (size_t)(cap - 2)); out[cap - 1] = 0; }
    else { wcsncpy(out, buf, (size_t)(cap - 1)); out[cap - 1] = 0; }
}

double QCalcEvalExpr(QRef *s, const wchar_t *expr, int *ok)
{
    Cx x;
    memset(&x, 0, sizeof(x));
    x.s = s;
    x.p = expr;
    Val v = Expr(&x);
    SkipWs(&x);
    if (IsErrV(v) || *x.p)
    {
        if (ok) *ok = 0;
        return 0;
    }
    double d = 0;
    if (!ToNum(v, &d)) { if (ok) *ok = 0; return 0; }
    if (ok) *ok = 1;
    return d;
}

/* 按格的数字格式输出显示文本 */
void QRefFormatNum(const QRef *s, int r, int c, double v, wchar_t *out, int cap)
{
    unsigned char f = 0;
    if (r >= 0 && r < s->rows && c >= 0 && c < s->cols)
        f = s->c[(size_t)r * s->cols + c].fmt;
    switch (f)
    {
    case 1: swprintf(out, (size_t)cap, L"%.2f", v); break;
    case 2:
    {
        wchar_t t[64];
        swprintf(t, 64, L"%.2f", v);
        wchar_t u[80];
        int k = 0, neg = 0;
        const wchar_t *p = t;
        if (*p == L'-') { neg = 1; p++; }
        const wchar_t *dot = wcschr(p, L'.');
        int ip = dot ? (int)(dot - p) : (int)wcslen(p);
        for (int i = 0; i < ip; i++)
        {
            if (i && ((ip - i) % 3) == 0) u[k++] = L',';
            u[k++] = p[i];
        }
        if (dot) { u[k++] = L'.'; for (const wchar_t *q = dot + 1; *q; q++) u[k++] = *q; }
        u[k] = 0;
        if (neg) { out[0] = L'-'; wcsncpy(out + 1, u, (size_t)(cap - 2)); out[cap - 1] = 0; }
        else { wcsncpy(out, u, (size_t)(cap - 1)); out[cap - 1] = 0; }
        break;
    }
    case 3: swprintf(out, (size_t)cap, L"%.1f%%", v * 100.0); break;
    case 4:
    {
        wchar_t t[64];
        swprintf(t, 64, L"%.2f", v);
        swprintf(out, (size_t)cap, L"¥%ls", t);
        break;
    }
    case 5: swprintf(out, (size_t)cap, L"%d", (int)(v < 0 ? v - 0.5 : v + 0.5)); break;
    default: QCalcNumStr(v, out, cap); break;
    }
}

/* ---------------- 全表重算 ---------------- */

/* 每格一个状态：0 没算 1 正在算 2 算完；用堆上数组，行数再大也不会越界 */
static unsigned char *s_state;
static size_t s_stateN;
static int *s_stack;
static size_t s_stackN;
static size_t s_stackCap;

static int StEnsure(QRef *s)
{
    size_t n = (size_t)s->rows * (size_t)s->cols;
    if (!n) n = 1;
    if (s_stateN >= n && s_state) return 1;
    unsigned char *p = (unsigned char *)realloc(s_state, n);
    if (!p) return 0;
    s_state = p;
    s_stateN = n;
    memset(s_state, 0, n);
    if (!s_stack)
    {
        s_stackCap = n < 4096 ? 4096 : n;
        s_stack = (int *)malloc(s_stackCap * sizeof(int));
        if (!s_stack) return 0;
    }
    return 1;
}

/* 把结果写回格子的缓存（v 文本 / vnum 数值 / vkind） */
static void StoreResult(QRef *s, int r, int c, Val v)
{
    QRefCellT *x = &s->c[(size_t)r * s->cols + c];
    if (!x->v)
    {
        x->v = (wchar_t *)malloc(72 * sizeof(wchar_t));
        if (!x->v) return;
        x->vcap = 72;
    }
    if (x->vcap < 72)
    {
        wchar_t *p = (wchar_t *)realloc(x->v, 72 * sizeof(wchar_t));
        if (!p) return;
        x->v = p;
        x->vcap = 72;
    }
    if (v.kind == VK_ERR)
    {
        const wchar_t *t = ErrText(v.err);
        size_t n = wcslen(t);
        if (n + 1 > (size_t)x->vcap) n = (size_t)(x->vcap - 1);
        memcpy(x->v, t, n * sizeof(wchar_t));
        x->v[n] = 0;
        x->vlen = (int)n;
        x->vkind = 3;
        x->verr = v.err;
        x->vnum = 0;
        return;
    }
    if (v.kind == VK_TXT)
    {
        int n = v.tlen;
        if (n + 1 > x->vcap)
        {
            wchar_t *p = (wchar_t *)realloc(x->v, (size_t)(n + 1) * sizeof(wchar_t));
            if (!p) return;
            x->v = p;
            x->vcap = n + 1;
        }
        memcpy(x->v, v.t, (size_t)n * sizeof(wchar_t));
        x->v[n] = 0;
        x->vlen = n;
        x->vkind = 1;
        x->verr = 0;
        x->vnum = 0;
        return;
    }
    double d = v.n;
    QRefFormatNum(s, r, c, d, x->v, x->vcap);
    x->vlen = (int)wcslen(x->v);
    x->vkind = (v.kind == VK_BOOL) ? 2 : 0;
    x->verr = 0;
    x->vnum = d;
}

static Val EvalCell(QRef *s, int r, int c)
{
    size_t idx = (size_t)r * s->cols + c;
    QRefCellT *x = &s->c[idx];
    if (!x->f || !x->flen) return PlainCell(x);
    if (!StEnsure(s)) return VErr(VE_ERR);
    if (idx >= s_stateN) return VErr(VE_ERR);

    if (s_state[idx] == 2)
    {
        if (x->vkind == 3) return VErr(x->verr ? x->verr : VE_ERR);
        if (x->vkind == 1) return VTextN(x->v ? x->v : L"", x->vlen);
        return VNum(x->vnum);
    }
    if (s_state[idx] == 1)
    {
        /* 循环引用：把环上所有格一起标成 #CIRC!，别只标回访的那一格 */
        for (size_t i = 0; i < s_stackN; i++)
        {
            int k = s_stack[i];
            int rr = k / s->cols, cc = k % s->cols;
            StoreResult(s, rr, cc, VErr(VE_CIRC));
            s_state[(size_t)k] = 2;
        }
        s_stackN = 0;
        return VErr(VE_CIRC);
    }

    s_state[idx] = 1;
    if (s_stackN < s_stackCap) s_stack[s_stackN++] = (int)idx;

    int ok = 1;
    const wchar_t *e = x->f;
    while (*e == L'=' || *e == L' ') e++;
    Cx cx;
    memset(&cx, 0, sizeof(cx));
    cx.s = s;
    cx.p = e;
    Val v = Expr(&cx);
    SkipWs(&cx);
    if (!IsErrV(v) && *cx.p) { v = VErr(VE_VALUE); ok = 0; }
    else ok = !IsErrV(v);

    StoreResult(s, r, c, v);
    s_state[idx] = 2;
    if (s_stackN > 0 && s_stack[s_stackN - 1] == (int)idx) s_stackN--;
    (void)ok;
    return v;
}

void QRefRecalc(QRef *s)
{
    if (!s || !s->c) return;
    s_stackN = 0;
    if (!StEnsure(s)) return;
    memset(s_state, 0, (size_t)s->rows * (size_t)s->cols);
    for (int r = 0; r < s->rows; r++)
        for (int c = 0; c < s->cols; c++)
        {
            QRefCellT *x = &s->c[(size_t)r * s->cols + c];
            if (x->f && x->flen) EvalCell(s, r, c);
        }
}

/* 文本能不能读成纯数字（显示时按格式走） */
static int IsNumText(const wchar_t *t)
{
    if (!t || !t[0]) return 0;
    wchar_t *end = NULL;
    wcstod(t, &end);
    return end && end != t && *end == 0;
}

/* 显示文本：公式显示结果，否则原文；带数字格式 */
const wchar_t *QRefDisp(const QRef *s, int r, int c, wchar_t *buf, int cap)
{
    if (r < 0 || r >= s->rows || c < 0 || c >= s->cols) { if (cap > 0) buf[0] = 0; return buf; }
    const QRefCellT *x = &s->c[(size_t)r * s->cols + c];
    if (x->f && x->flen)
    {
        if (x->v) return x->v;
        return L"";
    }
    if (x->fmt && IsNumText(x->t))
    {
        QRefFormatNum(s, r, c, wcstod(x->t, NULL), buf, cap);
        return buf;
    }
    return x->t ? x->t : L"";
}

/* 3.0：给写入器用 —— 公式格的结果数值；文本结果是 0 并把 kind 置 1 */
double QRefCellResult(const QRef *s, int r, int c, int *kind)
{
    if (kind) *kind = 0;
    if (r < 0 || r >= s->rows || c < 0 || c >= s->cols) return 0;
    const QRefCellT *x = &s->c[(size_t)r * s->cols + c];
    if (!x->f || !x->flen) return 0;
    int k = x->vkind;
    if (k == 1 || k == 2 || k == 3)
    {
        if (kind) *kind = k;
        return 0;
    }
    return x->vnum;
}
