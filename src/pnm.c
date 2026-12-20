/*
 * pnm.c - Netpbm 位图解码，平台无关
 *
 *   规范里注释以 # 开头、到行尾，头字段之间用空白分隔。
 *   二进制的 P4/P5/P6 在头之后只允许一个空白字符，这里宽松一点：跳过整段连续空白
 *   （这些格式的像素数据不会以 ASCII 空白开头当成有效像素，实际文件也没这么干的）。
 */
#include <stdlib.h>
#include <string.h>
#include "pnm.h"

typedef struct { const unsigned char *p; int n, i; } Rd;

static int IsWS(unsigned char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == 0x0B;
}

/* 跳过空白与注释 */
static void SkipWS(Rd *r)
{
    while (r->i < r->n)
    {
        unsigned char c = r->p[r->i];
        if (IsWS(c)) { r->i++; continue; }
        if (c == '#')
        {
            while (r->i < r->n && r->p[r->i] != '\n') r->i++;
            continue;
        }
        break;
    }
}

/* 读一个 token 到 buf，返回长度；0 = 没有了 */
static int Token(Rd *r, char *buf, int cap)
{
    SkipWS(r);
    int k = 0;
    while (r->i < r->n)
    {
        unsigned char c = r->p[r->i];
        if (IsWS(c) || c == '#') break;
        if (k < cap - 1) buf[k++] = (char)c;
        r->i++;
    }
    buf[k] = 0;
    return k;
}

static int ToInt(const char *s)
{
    int v = 0, i = 0;
    if (!s || !s[0]) return -1;
    while (s[i] >= '0' && s[i] <= '9') { v = v * 10 + (s[i] - '0'); i++; if (v > 100000000) return -1; }
    if (s[i]) return -1;        /* 有非数字 → 坏头 */
    return v;
}

int PnmIsPnm(const unsigned char *b, int n)
{
    return b && n >= 2 && b[0] == 'P' && b[1] >= '1' && b[1] <= '6';
}

int PnmDecode(const unsigned char *b, int n, unsigned char **rgba, int *w, int *h)
{
    if (!b || !rgba || !w || !h) return 0;
    Rd r = { b, n, 0 };
    char t[64];

    if (Token(&r, t, sizeof(t)) < 2 || t[0] != 'P') return 0;
    int kind = t[1] - '0';
    if (kind < 1 || kind > 6) return 0;

    if (ToInt((Token(&r, t, sizeof(t)), t)) < 0) return 0;
    int W = ToInt(t);
    if (ToInt((Token(&r, t, sizeof(t)), t)) < 0) return 0;
    int H = ToInt(t);

    int maxv = 1;
    if (kind != 1 && kind != 4)
    {
        if (ToInt((Token(&r, t, sizeof(t)), t)) < 0) return 0;
        maxv = ToInt(t);
        if (maxv <= 0) return 0;
    }
    if (W <= 0 || H <= 0 || W > 30000 || H > 30000) return 0;
    if ((long long)W * H > 64LL * 1000 * 1000) return 0;

    long long tot = (long long)W * H * 4;
    unsigned char *o = (unsigned char *)malloc((size_t)tot);
    if (!o) return 0;

    if (kind <= 3)
    {
        /* ASCII */
        int ch = (kind == 3) ? 3 : 1;
        for (int i = 0; i < W * H; i++)
        {
            int v[3] = { 0, 0, 0 };
            for (int c = 0; c < ch; c++)
            {
                if (!Token(&r, t, sizeof(t))) { free(o); return 0; }
                int x = ToInt(t);
                if (x < 0) { free(o); return 0; }
                v[c] = x;
            }
            unsigned char *q = o + (size_t)i * 4;
            if (kind == 1)
            {
                unsigned char g = v[0] ? 0 : 255;   /* PBM：1 = 黑 */
                q[0] = q[1] = q[2] = g;
            }
            else if (kind == 2)
            {
                int g = maxv > 1 ? v[0] * 255 / maxv : (v[0] ? 255 : 0);
                if (g < 0) g = 0;
                if (g > 255) g = 255;
                q[0] = q[1] = q[2] = (unsigned char)g;
            }
            else
            {
                for (int c = 0; c < 3; c++)
                {
                    int s = maxv > 1 ? v[c] * 255 / maxv : v[c];
                    if (s < 0) s = 0;
                    if (s > 255) s = 255;
                    q[c] = (unsigned char)s;
                }
            }
            q[3] = 255;
        }
    }
    else
    {
        /* 二进制：头之后跳过空白 */
        SkipWS(&r);
        const unsigned char *d = r.p + r.i;
        int avail = r.n - r.i;
        int wide = (maxv > 255) ? 1 : 0;        /* 样本 2 字节大端 */

        if (kind == 4)
        {
            int rowb = (W + 7) / 8;
            if ((long long)rowb * H > avail) { free(o); return 0; }
            for (int y = 0; y < H; y++)
            {
                const unsigned char *row = d + (size_t)y * rowb;
                for (int x = 0; x < W; x++)
                {
                    int bit = (row[x >> 3] >> (7 - (x & 7))) & 1;
                    unsigned char g = bit ? 0 : 255;
                    unsigned char *q = o + ((size_t)y * W + x) * 4;
                    q[0] = q[1] = q[2] = g;
                    q[3] = 255;
                }
            }
        }
        else
        {
            int ch = (kind == 6) ? 3 : 1;
            long long need = (long long)W * H * ch * (wide ? 2 : 1);
            if (need > avail) { free(o); return 0; }
            const unsigned char *s = d;
            for (int i = 0; i < W * H; i++)
            {
                unsigned char *q = o + (size_t)i * 4;
                int v[3] = { 0, 0, 0 };
                for (int c = 0; c < ch; c++)
                {
                    int x = wide ? ((s[0] << 8) | s[1]) : s[0];
                    s += (wide ? 2 : 1);
                    v[c] = x;
                }
                if (kind == 5)
                {
                    int g = maxv > 1 ? v[0] * 255 / maxv : 255;
                    if (g > 255) g = 255;
                    q[0] = q[1] = q[2] = (unsigned char)g;
                }
                else
                {
                    for (int c = 0; c < 3; c++)
                    {
                        int x = maxv > 1 ? v[c] * 255 / maxv : v[c];
                        if (x > 255) x = 255;
                        q[c] = (unsigned char)x;
                    }
                }
                q[3] = 255;
            }
        }
    }

    *rgba = o;
    *w = W;
    *h = H;
    return 1;
}
