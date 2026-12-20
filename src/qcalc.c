/*
 * qcalc.c - 表格公式求值（Quiddre Officer 1.2）
 *
 * 支持：单元格引用 A1 / $A$1、区域 A1:B9、四则 + - * / ^、括号、百分号、
 *       比较 = <> < > <= >=、函数 SUM AVG MIN MAX COUNT ABS INT ROUND IF。
 * 纯 C，无第三方库；数字转文本手写，避开 locale。
 */
#include "qref.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

typedef struct {
    QRef *s;
    const wchar_t *p;
    int err;
    int depth;
    double sum;
    int cnt;
} Cx;

static double Expr(Cx *x);

static void SkipWs(Cx *x)
{
    while (*x->p == L' ' || *x->p == L'\t' || *x->p == L'\n' || *x->p == L'\r') x->p++;
}

static int Peek(Cx *x)
{
    SkipWs(x);
    return (int)*x->p;
}

static int Eat(Cx *x, int ch)
{
    SkipWs(x);
    if ((int)*x->p == ch) { x->p++; return 1; }
    return 0;
}

/* 列名 A..Z,AA.. -> 0 基列号；失败 -1 */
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

/* 读一个引用/函数名：字母+数字，或 $字母$数字 */
static int ReadRef(Cx *x, int *r, int *c, int *rowAbs, int *colAbs)
{
    SkipWs(x);
    const wchar_t *q = x->p;
    int ca = 0, ra = 0;
    if (*q == L'$') { ca = 1; q++; }
    int cn = 0;
    while ((*q >= L'A' && *q <= L'Z') || (*q >= L'a' && *q <= L'z')) { q++; cn++; }
    if (cn == 0) return 0;
    if (*q == L'$') { ra = 1; q++; }
    int rn = 0;
    const wchar_t *rs = q;
    while (*q >= L'0' && *q <= L'9') { q++; rn++; }
    if (rn == 0) return 0;
    int col = ColFromName(x->p + (ca ? 1 : 0), cn);
    if (col < 0) return 0;
    int row = 0;
    for (int i = 0; i < rn; i++) row = row * 10 + (int)(rs[i] - L'0');
    row -= 1;
    if (row < 0) return 0;
    *r = row; *c = col;
    if (rowAbs) *rowAbs = ra;
    if (colAbs) *colAbs = ca;
    x->p = q;
    return 1;
}

/* 取格数值：数字文本转数值；空 0；非数字 0（COUNT 用另一路径） */
static double CellValue(QRef *s, int r, int c);

static double CellNum(QRef *s, int r, int c)
{
    const wchar_t *t = QRefCell(s, r, c);
    if (!t || !t[0]) return 0;
    if (t[0] == L'=') return 0;   /* 纯文本开头，交给 Recalc 后不会走到这 */
    wchar_t *end = NULL;
    double v = wcstod(t, &end);
    if (end == t) return 0;
    return v;
}

static int IsNumText(const wchar_t *t)
{
    if (!t || !t[0]) return 0;
    wchar_t *end = NULL;
    wcstod(t, &end);
    return end && end != t;
}

/* 解析函数参数里的区域或表达式，累加统计 */
static void RangeWalk(Cx *x, int fn)
{
    /* fn: 0 SUM 1 AVG 2 MIN 3 MAX 4 COUNT */
    SkipWs(x);
    int r1 = 0, c1 = 0, r2 = 0, c2 = 0;
    const wchar_t *save = x->p;
    int ra, ca;
    if (ReadRef(x, &r1, &c1, &ra, &ca))
    {
        SkipWs(x);
        if (*x->p == L':')
        {
            x->p++;
            if (!ReadRef(x, &r2, &c2, &ra, &ca)) { x->err = 1; return; }
            if (r1 > r2) { int t = r1; r1 = r2; r2 = t; }
            if (c1 > c2) { int t = c1; c1 = c2; c2 = t; }
            for (int r = r1; r <= r2; r++)
                for (int c = c1; c <= c2; c++)
                {
                    const wchar_t *t = QRefCell(x->s, r, c);
                    if (!IsNumText(t)) continue;
                    double v = wcstod(t, NULL);
                    if (fn == 0) x->sum += v;
                    else if (fn == 1) { x->sum += v; x->cnt++; }
                    else if (fn == 2) { if (x->cnt == 0 || v < x->sum) x->sum = v; x->cnt++; }
                    else if (fn == 3) { if (x->cnt == 0 || v > x->sum) x->sum = v; x->cnt++; }
                    else x->cnt++;
                }
            return;
        }
        /* 单个引用 */
        const wchar_t *t = QRefCell(x->s, r1, c1);
        if (IsNumText(t))
        {
            double v = wcstod(t, NULL);
            if (fn == 0) x->sum += v;
            else if (fn == 1) { x->sum += v; x->cnt++; }
            else if (fn == 2) { if (x->cnt == 0 || v < x->sum) x->sum = v; x->cnt++; }
            else if (fn == 3) { if (x->cnt == 0 || v > x->sum) x->sum = v; x->cnt++; }
            else x->cnt++;
        }
        return;
    }
    x->p = save;
    double v = Expr(x);
    if (x->err) return;
    if (fn == 0) x->sum += v;
    else if (fn == 1) { x->sum += v; x->cnt++; }
    else if (fn == 2) { if (x->cnt == 0 || v < x->sum) x->sum = v; x->cnt++; }
    else if (fn == 3) { if (x->cnt == 0 || v > x->sum) x->sum = v; x->cnt++; }
    else x->cnt++;
}

static double FuncCall(Cx *x, const wchar_t *name, int nn)
{
    int fn = -1;
    if (nn == 3 && !wcsncmp(name, L"SUM", 3)) fn = 0;
    else if ((nn == 3 && !wcsncmp(name, L"AVG", 3)) || (nn == 7 && !wcsncmp(name, L"AVERAGE", 7))) fn = 1;
    else if (nn == 3 && !wcsncmp(name, L"MIN", 3)) fn = 2;
    else if (nn == 3 && !wcsncmp(name, L"MAX", 3)) fn = 3;
    else if (nn == 5 && !wcsncmp(name, L"COUNT", 5)) fn = 4;
    else if (nn == 3 && !wcsncmp(name, L"ABS", 3))
    {
        double v = Expr(x);
        return fabs(v);
    }
    else if (nn == 3 && !wcsncmp(name, L"INT", 3))
    {
        double v = Expr(x);
        return floor(v);
    }
    else if (nn == 5 && !wcsncmp(name, L"ROUND", 5))
    {
        double v = Expr(x);
        if (!Eat(x, L',')) return floor(v + 0.5);
        double d = Expr(x);
        double m = pow(10.0, d);
        return floor(v * m + 0.5) / m;
    }
    else if (nn == 2 && !wcsncmp(name, L"IF", 2))
    {
        double c = Expr(x);
        if (!Eat(x, L',')) { x->err = 1; return 0; }
        double a = Expr(x);
        if (!Eat(x, L',')) return c != 0 ? a : 0;
        double b = Expr(x);
        return c != 0 ? a : b;
    }
    else if (nn == 4 && !wcsncmp(name, L"SQRT", 4))
    {
        double v = Expr(x);
        return v >= 0 ? sqrt(v) : 0;
    }
    else { x->err = 2; return 0; }

    x->sum = 0; x->cnt = 0;
    while (!x->err)
    {
        RangeWalk(x, fn);
        if (!Eat(x, L',')) break;
    }
    if (fn == 0) return x->sum;
    if (fn == 1) return x->cnt ? x->sum / x->cnt : 0;
    if (fn == 4) return x->cnt;
    return x->sum;   /* MIN/MAX：cnt 为 0 时 sum 为 0 */
}

static double Factor(Cx *x)
{
    SkipWs(x);
    int ch = (int)*x->p;

    if (ch == L'(')
    {
        x->p++;
        double v = Expr(x);
        Eat(x, L')');
        return v;
    }
    if (ch == L'-') { x->p++; return -Factor(x); }
    if (ch == L'+') { x->p++; return Factor(x); }

    if (ch >= L'0' && ch <= L'9')
    {
        wchar_t *end = NULL;
        double v = wcstod(x->p, &end);
        x->p = end;
        return v;
    }
    if (ch == L'$' || (ch >= L'A' && ch <= L'Z') || (ch >= L'a' && ch <= L'z'))
    {
        /* 先试函数名：字母后紧跟 '(' */
        const wchar_t *q = x->p;
        int adv = 0;
        while ((*q >= L'A' && *q <= L'Z') || (*q >= L'a' && *q <= L'z')) { q++; adv++; }
        if (adv > 0 && *q == L'(')
        {
            wchar_t nm[16];
            int nn = adv < 15 ? adv : 15;
            for (int i = 0; i < nn; i++) nm[i] = x->p[i];
            nm[nn] = 0;
            x->p = q + 1;
            double v = FuncCall(x, nm, nn);
            Eat(x, L')');
            return v;
        }
        int r = 0, c = 0;
        const wchar_t *save = x->p;
        if (ReadRef(x, &r, &c, NULL, NULL))
        {
            /* 跨表前缀 Sheet!A1 —— 只支持当前表，遇到 '!' 一律当同表 */
            if (*x->p == L'!') { x->p++; ReadRef(x, &r, &c, NULL, NULL); }
            if (r < 0 || c < 0 || r >= x->s->rows || c >= x->s->cols) return 0;
            return CellValue(x->s, r, c);
        }
        x->p = save + 1;
        return 0;
    }
    if (ch == L'"')
    {
        x->p++;
        while (*x->p && *x->p != L'"') x->p++;
        if (*x->p == L'"') x->p++;
        return 0;
    }
    if (ch == 0) { x->err = 3; return 0; }
    x->p++;
    return 0;
}

static double Power(Cx *x)
{
    double v = Factor(x);
    while (Eat(x, L'^')) v = pow(v, Factor(x));
    return v;
}

static double Term(Cx *x)
{
    double v = Power(x);
    for (;;)
    {
        SkipWs(x);
        if (*x->p == L'*') { x->p++; v *= Power(x); }
        else if (*x->p == L'/')
        {
            x->p++;
            double d = Power(x);
            v = d == 0 ? 0 : v / d;
        }
        else break;
    }
    return v;
}

/* 数字转文本：去掉多余的 0，避免 0.1+0.2=0.30000000000000004 */
void QCalcNumStr(double v, wchar_t *out, int cap)
{
    if (cap <= 0) return;
    if (v != v) { wcsncpy(out, L"#NUM!", cap - 1); out[cap - 1] = 0; return; }
    if (v > 1e17 || v < -1e17) { swprintf(out, cap, L"%.6e", v); return; }

    wchar_t tmp[64];
    int i = 0;
    /* 先按 10 位有效小数打印，再裁尾 0 */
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
        while (*p) fr[nf++] = *p++;
        while (nf > 0 && fr[nf - 1] == L'0') nf--;
        if (nf > 0)
        {
            buf[k++] = L'.';
            for (int j = 0; j < nf; j++) buf[k++] = fr[j];
        }
    }
    buf[k] = 0;
    if (k == 0) { buf[k++] = L'0'; buf[k] = 0; }
    if (neg) { out[0] = L'-'; wcsncpy(out + 1, buf, cap - 2); out[cap - 1] = 0; }
    else { wcsncpy(out, buf, cap - 1); out[cap - 1] = 0; }
    (void)i;
}

double QCalcEvalExpr(QRef *s, const wchar_t *expr, int *ok)
{
    Cx x;
    memset(&x, 0, sizeof(x));
    x.s = s;
    x.p = expr;
    double v = Expr(&x);
    SkipWs(&x);
    if (x.err || *x.p) { if (ok) *ok = 0; }
    else if (ok) *ok = 1;
    return v;
}

static double Expr(Cx *x);

/* 比较级：在 Expr 外层再做一层 */
static double Cmp(Cx *x)
{
    double a = Term(x);
    SkipWs(x);
    const wchar_t *p = x->p;
    if (p[0] == L'<' && p[1] == L'>') { x->p += 2; double b = Term(x); return a != b; }
    if (p[0] == L'<' && p[1] == L'=') { x->p += 2; double b = Term(x); return a <= b; }
    if (p[0] == L'>' && p[1] == L'=') { x->p += 2; double b = Term(x); return a >= b; }
    if (p[0] == L'<') { x->p++; double b = Term(x); return a < b; }
    if (p[0] == L'>') { x->p++; double b = Term(x); return a > b; }
    if (p[0] == L'=') { x->p++; double b = Term(x); return a == b; }
    return a;
}

static double Expr(Cx *x)
{
    double v = Cmp(x);
    for (;;)
    {
        SkipWs(x);
        if (*x->p == L'+') { x->p++; v += Cmp(x); }
        else if (*x->p == L'-') { x->p++; v -= Cmp(x); }
        else break;
    }
    return v;
}

/* 按格的数字格式输出显示文本 */
void QRefFormatNum(const QRef *s, int r, int c, double v, wchar_t *out, int cap)
{
    unsigned char f = 0;
    if (r >= 0 && r < s->rows && c >= 0 && c < s->cols)
        f = s->c[(size_t)r * s->cols + c].fmt;
    switch (f)
    {
    case 1: swprintf(out, cap, L"%.2f", v); break;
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
        if (neg) { out[0] = L'-'; wcsncpy(out + 1, u, cap - 2); out[cap - 1] = 0; }
        else { wcsncpy(out, u, cap - 1); out[cap - 1] = 0; }
        break;
    }
    case 3: swprintf(out, cap, L"%.1f%%", v * 100.0); break;
    case 4:
    {
        wchar_t t[64];
        swprintf(t, 64, L"%.2f", v);
        swprintf(out, cap, L"¥%ls", t);
        break;
    }
    case 5: swprintf(out, cap, L"%d", (int)(v < 0 ? v - 0.5 : v + 0.5)); break;
    default: QCalcNumStr(v, out, cap); break;
    }
}

/* 重算全表：按依赖顺序用递归+缓存，visiting 防环 */
static int s_visit[4096];

static void EvalCell(QRef *s, int r, int c);

static double CellValue(QRef *s, int r, int c)
{
    if (r < 0 || c < 0 || r >= s->rows || c >= s->cols) return 0;
    QRefCellT *x = &s->c[(size_t)r * s->cols + c];
    if (x->f && x->flen)
    {
        int idx = r * s->cols + c;
        EvalCell(s, r, c);
        (void)idx;
        if (x->v) return wcstod(x->v, NULL);
        return 0;
    }
    return CellNum(s, r, c);
}

static void EvalCell(QRef *s, int r, int c)
{
    QRefCellT *x = &s->c[(size_t)r * s->cols + c];
    if (!x->f || !x->flen) return;
    int idx = r * QREF_MAXCOL + c;
    if (idx < 0 || idx >= 4096) idx = 0;
    if (s_visit[idx] == 2) return;
    if (s_visit[idx] == 1)
    {
        /* 循环引用 */
        if (!x->v) { x->v = (wchar_t *)malloc(8 * sizeof(wchar_t)); x->vcap = 8; }
        wcscpy(x->v, L"#CIRC!");
        x->vlen = 6;
        s_visit[idx] = 2;
        return;
    }
    s_visit[idx] = 1;

    int ok = 0;
    /* 去掉开头的 '=' */
    const wchar_t *e = x->f;
    while (*e == L'=' || *e == L' ') e++;
    double v = QCalcEvalExpr(s, e, &ok);

    if (!x->v) { x->v = (wchar_t *)malloc(64 * sizeof(wchar_t)); x->vcap = 64; }
    if (x->vcap < 64) { x->v = (wchar_t *)realloc(x->v, 64 * sizeof(wchar_t)); x->vcap = 64; }
    if (!ok) { wcscpy(x->v, L"#ERR!"); x->vlen = 5; }
    else
    {
        QRefFormatNum(s, r, c, v, x->v, x->vcap);
        x->vlen = (int)wcslen(x->v);
    }
    s_visit[idx] = 2;
}

void QRefRecalc(QRef *s)
{
    memset(s_visit, 0, sizeof(s_visit));
    for (int r = 0; r < s->rows; r++)
        for (int c = 0; c < s->cols; c++)
        {
            QRefCellT *x = &s->c[(size_t)r * s->cols + c];
            if (x->f && x->flen) EvalCell(s, r, c);
        }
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
