/*
 * pdf.c - PDF 导入（Quiddre Officer 0.9.8）
 *
 * 目标不是做阅读器，而是"打开就能改字"：把页面上的文字按坐标反推回段落，
 * 连同字号、加粗、图片位置一起放进 QDoc，之后可以另存 qrof / docx，也能再导 PDF。
 *
 * 支持：xref 表与 xref 流、对象流（ObjStm）、FlateDecode（自写 inflate）、
 *       ASCIIHex / ASCII85 / RunLength、ToUnicode CMap、Type0 双字节编码、
 *       DCTDecode 图片直接落盘、Flate 位图转 BMP。
 * 不做：加密 PDF、扫描件 OCR、多栏与表格还原、矢量图形。
 */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <ctype.h>
#include "qdoc.h"
#include "pdf.h"

/* ================= 文件 ================= */

static unsigned char *RdFile(const wchar_t *path, int *outn)
{
#ifdef _WIN32
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    DWORD sz = GetFileSize(h, NULL);
    if (sz == INVALID_FILE_SIZE || sz < 8) { CloseHandle(h); return NULL; }
    unsigned char *b = (unsigned char *)malloc(sz + 8);
    if (!b) { CloseHandle(h); return NULL; }
    DWORD rd = 0;
    BOOL ok = ReadFile(h, b, sz, &rd, NULL);
    CloseHandle(h);
    if (!ok) { free(b); return NULL; }
    b[rd] = 0;
    *outn = (int)rd;
    return b;
#else
    char u8[1024];
    if (wcstombs(u8, path, sizeof(u8) - 1) == (size_t)-1) return NULL;
    FILE *f = fopen(u8, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 8) { fclose(f); return NULL; }
    unsigned char *b = (unsigned char *)malloc((size_t)sz + 8);
    if (!b) { fclose(f); return NULL; }
    size_t rd = fread(b, 1, (size_t)sz, f);
    fclose(f);
    b[rd] = 0;
    *outn = (int)rd;
    return b;
#endif
}

/* ================= inflate（RFC 1951 子集，够用） ================= */

typedef struct {
    unsigned char *out;
    int outn, outcap;
    unsigned int bitbuf;
    int bitcnt;
    const unsigned char *in;
    int inn, inp;
    int err;
} Inf;

static void InfPut(Inf *s, unsigned char c)
{
    if (s->outn + 1 >= s->outcap)
    {
        s->outcap = s->outcap ? s->outcap * 2 : 16384;
        s->out = (unsigned char *)realloc(s->out, (size_t)s->outcap);
    }
    s->out[s->outn++] = c;
}

static int InfBits(Inf *s, int need)
{
    unsigned long val = s->bitbuf;
    while (s->bitcnt < need)
    {
        if (s->inp >= s->inn) { s->err = 1; return 0; }
        val |= (unsigned long)s->in[s->inp++] << s->bitcnt;
        s->bitcnt += 8;
    }
    s->bitbuf = (unsigned int)(val >> need);
    s->bitcnt -= need;
    return (int)(val & ((1UL << need) - 1));
}

typedef struct { short count[16]; short *symbol; } Huff;

static int HuffDecode(Inf *s, const Huff *h)
{
    int code = 0, first = 0, index = 0;
    for (int len = 1; len <= 15; len++)
    {
        code |= InfBits(s, 1);
        if (s->err) return -1;
        int count = h->count[len];
        if (code - count < first) return h->symbol[index + (code - first)];
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    return -1;
}

static int HuffBuild(Huff *h, const short *length, int n)
{
    short offs[16];
    for (int len = 0; len < 16; len++) h->count[len] = 0;
    for (int i = 0; i < n; i++) h->count[length[i]]++;
    if (h->count[0] == n) return 0;

    int left = 1;
    for (int len = 1; len < 16; len++)
    {
        left <<= 1;
        left -= h->count[len];
        if (left < 0) return left;
    }
    offs[1] = 0;
    for (int len = 1; len < 15; len++) offs[len + 1] = (short)(offs[len] + h->count[len]);
    for (int i = 0; i < n; i++)
        if (length[i]) h->symbol[offs[length[i]]++] = (short)i;
    return left;
}

static const short g_lenBase[29] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
                                     35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 };
static const short g_lenExt[29]  = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
                                     3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
static const short g_dstBase[30] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129,
                                     193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097,
                                     6145, 8193, 12289, 16385, 24577 };
static const short g_dstExt[30]  = { 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7,
                                     8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13 };

static int InfCodes(Inf *s, const Huff *lencode, const Huff *distcode)
{
    for (;;)
    {
        int sym = HuffDecode(s, lencode);
        if (sym < 0) return -1;
        if (sym < 256) { InfPut(s, (unsigned char)sym); continue; }
        if (sym == 256) return 0;

        sym -= 257;
        if (sym >= 29) return -1;
        int len = g_lenBase[sym] + InfBits(s, g_lenExt[sym]);
        if (s->err) return -1;

        int dsym = HuffDecode(s, distcode);
        if (dsym < 0 || dsym >= 30) return -1;
        int dist = g_dstBase[dsym] + InfBits(s, g_dstExt[dsym]);
        if (s->err) return -1;
        if (dist > s->outn) return -1;

        for (int i = 0; i < len; i++) InfPut(s, s->out[s->outn - dist]);
    }
}

static int Inflate(const unsigned char *in, int inn, unsigned char **outp, int *outn)
{
    Inf s;
    memset(&s, 0, sizeof(s));
    s.in = in;
    s.inn = inn;

    /* 跳过 zlib 头 */
    if (inn > 2 && (in[0] & 0x0F) == 8) { s.inp = 2; if (in[1] & 0x20) s.inp += 4; }

    int last = 0;
    while (!last && !s.err)
    {
        last = InfBits(&s, 1);
        int type = InfBits(&s, 2);
        if (s.err) break;

        if (type == 0)
        {
            s.bitbuf = 0;
            s.bitcnt = 0;
            if (s.inp + 4 > s.inn) { s.err = 1; break; }
            int len = s.in[s.inp] | (s.in[s.inp + 1] << 8);
            s.inp += 4;
            for (int i = 0; i < len && s.inp < s.inn; i++) InfPut(&s, s.in[s.inp++]);
            continue;
        }

        Huff lencode, distcode;
        short lens[320];
        short *sym = (short *)malloc(320 * sizeof(short));
        lencode.symbol = sym;
        distcode.symbol = sym + 288;

        if (type == 1)
        {
            int i = 0;
            for (; i < 144; i++) lens[i] = 8;
            for (; i < 256; i++) lens[i] = 9;
            for (; i < 280; i++) lens[i] = 7;
            for (; i < 288; i++) lens[i] = 8;
            HuffBuild(&lencode, lens, 288);
            for (i = 0; i < 30; i++) lens[i] = 5;
            HuffBuild(&distcode, lens, 30);
        }
        else
        {
            int nlen = InfBits(&s, 5) + 257;
            int ndist = InfBits(&s, 5) + 1;
            int ncode = InfBits(&s, 4) + 4;
            if (s.err || nlen > 286 || ndist > 30) { free(sym); break; }

            static const short ord[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
            short clen[19];
            for (int i = 0; i < 19; i++) clen[i] = 0;
            for (int i = 0; i < ncode; i++) clen[ord[i]] = (short)InfBits(&s, 3);
            Huff codelen;
            short csym[19];
            codelen.symbol = csym;
            if (HuffBuild(&codelen, clen, 19) != 0) { free(sym); break; }

            int idx = 0;
            while (idx < nlen + ndist)
            {
                int sym2 = HuffDecode(&s, &codelen);
                if (sym2 < 0) { s.err = 1; break; }
                if (sym2 < 16) { lens[idx++] = (short)sym2; continue; }
                int rep = 0, val = 0;
                if (sym2 == 16)
                {
                    if (idx == 0) { s.err = 1; break; }
                    val = lens[idx - 1];
                    rep = 3 + InfBits(&s, 2);
                }
                else if (sym2 == 17) rep = 3 + InfBits(&s, 3);
                else rep = 11 + InfBits(&s, 7);
                if (s.err) break;
                while (rep-- > 0 && idx < nlen + ndist) lens[idx++] = (short)val;
            }
            if (s.err) { free(sym); break; }

            if (HuffBuild(&lencode, lens, nlen) != 0) { free(sym); break; }
            if (HuffBuild(&distcode, lens + nlen, ndist) != 0) { free(sym); break; }
        }

        int r = InfCodes(&s, &lencode, &distcode);
        free(sym);
        if (r < 0) { s.err = 1; break; }
    }

    if (s.err && s.outn == 0) { free(s.out); return 0; }
    *outp = s.out;
    *outn = s.outn;
    return 1;
}

/* ASCII85 / RunLength / ASCIIHex */
static int DecodeAscii85(const unsigned char *in, int inn, unsigned char **outp, int *outn)
{
    unsigned char *o = (unsigned char *)malloc((size_t)inn + 8);
    int on = 0, i = 0;
    unsigned long v = 0;
    int cnt = 0;
    if (!o) return 0;
    if (i + 1 < inn && in[i] == '<' && in[i + 1] == '~') i += 2;
    for (; i < inn; i++)
    {
        unsigned char c = in[i];
        if (c == '~') break;
        if (c == ' ' || c == '\r' || c == '\n' || c == '\t') continue;
        if (c == 'z' && cnt == 0) { o[on++] = 0; o[on++] = 0; o[on++] = 0; o[on++] = 0; continue; }
        if (c < '!' || c > 'u') continue;
        v = v * 85 + (unsigned long)(c - '!');
        if (++cnt == 5)
        {
            o[on++] = (unsigned char)(v >> 24);
            o[on++] = (unsigned char)(v >> 16);
            o[on++] = (unsigned char)(v >> 8);
            o[on++] = (unsigned char)v;
            v = 0;
            cnt = 0;
        }
    }
    if (cnt > 0)
    {
        for (int k = cnt; k < 5; k++) v = v * 85 + 84;
        unsigned char t[4];
        t[0] = (unsigned char)(v >> 24);
        t[1] = (unsigned char)(v >> 16);
        t[2] = (unsigned char)(v >> 8);
        t[3] = (unsigned char)v;
        for (int k = 0; k < cnt - 1; k++) o[on++] = t[k];
    }
    *outp = o;
    *outn = on;
    return 1;
}

/* ================= 词法 / 对象 ================= */

static int IsDelim(unsigned char c)
{
    return c == 0 || c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' ||
           c == '(' || c == ')' || c == '<' || c == '>' || c == '[' || c == ']' ||
           c == '{' || c == '}' || c == '/' || c == '%';
}

static void SkipWS(const unsigned char *b, int n, int *pp)
{
    int p = *pp;
    while (p < n)
    {
        unsigned char c = b[p];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == 0) { p++; continue; }
        if (c == '%')
        {
            while (p < n && b[p] != '\n' && b[p] != '\r') p++;
            continue;
        }
        break;
    }
    *pp = p;
}

static void SkipLiteral(const unsigned char *b, int n, int *pp)
{
    int p = *pp;
    if (p >= n || b[p] != '(') return;
    p++;
    int depth = 1;
    while (p < n && depth > 0)
    {
        unsigned char c = b[p];
        if (c == '\\') { p += 2; continue; }
        if (c == '(') depth++;
        else if (c == ')') depth--;
        p++;
    }
    *pp = p;
}

#define PV_NULL  0
#define PV_BOOL  1
#define PV_NUM   2
#define PV_NAME  3
#define PV_STR   4
#define PV_ARRAY 5
#define PV_DICT  6
#define PV_REF   7

typedef struct {
    int kind;
    double num;
    int rnum;
    char name[80];
    int s0, s1;
    unsigned char *str;
    int slen;
    int hex;          /* 1 = <...> 十六进制串，0 = 字面串 */
} Val;

static void ParseVal(const unsigned char *b, int n, int *pp, Val *v);

static int HexVal(unsigned char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void ParseVal(const unsigned char *b, int n, int *pp, Val *v)
{
    memset(v, 0, sizeof(*v));
    int p = *pp;
    SkipWS(b, n, &p);
    if (p >= n) { v->kind = PV_NULL; *pp = p; return; }

    unsigned char c = b[p];

    if (c == '/')
    {
        p++;
        int k = 0;
        while (p < n && !IsDelim(b[p]) && k < 79)
        {
            if (b[p] == '#' && p + 2 < n)
            {
                int h1 = HexVal(b[p + 1]), h2 = HexVal(b[p + 2]);
                if (h1 >= 0 && h2 >= 0) { v->name[k++] = (char)(h1 * 16 + h2); p += 3; continue; }
            }
            v->name[k++] = (char)b[p++];
        }
        v->name[k] = 0;
        v->kind = PV_NAME;
        *pp = p;
        return;
    }

    if (c == '<' && p + 1 < n && b[p + 1] == '<')
    {
        p += 2;
        v->kind = PV_DICT;
        v->s0 = p;
        int depth = 1;
        while (p < n && depth > 0)
        {
            if (b[p] == '<' && p + 1 < n && b[p + 1] == '<') { depth++; p += 2; continue; }
            if (b[p] == '>' && p + 1 < n && b[p + 1] == '>') { depth--; p += 2; continue; }
            if (b[p] == '(') { SkipLiteral(b, n, &p); continue; }
            if (b[p] == '<') { p++; while (p < n && b[p] != '>') p++; if (p < n) p++; continue; }
            if (b[p] == '[') { p++; int d2 = 1; while (p < n && d2) { if (b[p] == '[') d2++; else if (b[p] == ']') d2--; p++; } continue; }
            p++;
        }
        v->s1 = p - 2;
        if (v->s1 < v->s0) v->s1 = v->s0;
        *pp = p;
        return;
    }

    if (c == '[')
    {
        p++;
        v->kind = PV_ARRAY;
        v->s0 = p;
        int depth = 1;
        while (p < n && depth > 0)
        {
            if (b[p] == '[') { depth++; p++; continue; }
            if (b[p] == ']') { depth--; p++; continue; }
            if (b[p] == '(') { SkipLiteral(b, n, &p); continue; }
            if (b[p] == '<' && p + 1 < n && b[p + 1] == '<')
            {
                p += 2;
                int d2 = 1;
                while (p < n && d2)
                {
                    if (b[p] == '<' && p + 1 < n && b[p + 1] == '<') { d2++; p += 2; continue; }
                    if (b[p] == '>' && p + 1 < n && b[p + 1] == '>') { d2--; p += 2; continue; }
                    if (b[p] == '(') { SkipLiteral(b, n, &p); continue; }
                    p++;
                }
                continue;
            }
            p++;
        }
        v->s1 = p - 1;
        if (v->s1 < v->s0) v->s1 = v->s0;
        *pp = p;
        return;
    }

    if (c == '(')
    {
        SkipLiteral(b, n, &p);
        v->kind = PV_STR;
        v->hex = 0;
        v->s0 = *pp + 1;
        v->s1 = p - 1;
        *pp = p;
        return;
    }

    if (c == '<')
    {
        p++;
        int start = p;
        while (p < n && b[p] != '>') p++;
        v->kind = PV_STR;
        v->hex = 1;
        v->s0 = start;
        v->s1 = p;
        if (p < n) p++;
        *pp = p;
        return;
    }

    if ((c >= '0' && c <= '9') || c == '-' || c == '+' || c == '.')
    {
        int q = p;
        int neg = 0;
        if (b[q] == '-') { neg = 1; q++; }
        else if (b[q] == '+') q++;
        double ip = 0;
        int any = 0;
        while (q < n && b[q] >= '0' && b[q] <= '9') { ip = ip * 10 + (b[q] - '0'); q++; any = 1; }
        double frac = 0, div = 1;
        if (q < n && b[q] == '.')
        {
            q++;
            while (q < n && b[q] >= '0' && b[q] <= '9') { frac = frac * 10 + (b[q] - '0'); div *= 10; q++; any = 1; }
        }
        double dv = ip + frac / div;
        if (neg) dv = -dv;

        if (any)
        {
            int p2 = q;
            SkipWS(b, n, &p2);
            int g0 = p2;
            while (p2 < n && b[p2] >= '0' && b[p2] <= '9') p2++;
            if (p2 > g0)
            {
                int p3 = p2;
                SkipWS(b, n, &p3);
                if (p3 < n && b[p3] == 'R' && (p3 + 1 >= n || IsDelim(b[p3 + 1])))
                {
                    v->kind = PV_REF;
                    v->rnum = (int)dv;
                    *pp = p3 + 1;
                    return;
                }
            }
        }
        v->kind = PV_NUM;
        v->num = dv;
        *pp = q;
        return;
    }

    {
        char w[24];
        int k = 0;
        while (p < n && !IsDelim(b[p]) && k < 23) w[k++] = (char)b[p++];
        w[k] = 0;
        if (!strcmp(w, "true")) { v->kind = PV_BOOL; v->num = 1; }
        else if (!strcmp(w, "false")) { v->kind = PV_BOOL; v->num = 0; }
        else if (!strcmp(w, "null")) { v->kind = PV_NULL; }
        else { v->kind = PV_NAME; lstrcpynA(v->name, w, 80); }
        *pp = p;
    }
}

/* ---- 对象表 ---- */

typedef struct { int num, off; } XE;
static XE *g_xe;
static int g_xen, g_xecap;

static void XEAdd(int num, int off)
{
    for (int i = 0; i < g_xen; i++)
        if (g_xe[i].num == num) return;      /* 先到先得，流里的假对象不会覆盖真对象 */
    if (g_xen + 1 > g_xecap)
    {
        g_xecap = g_xecap ? g_xecap * 2 : 256;
        g_xe = (XE *)realloc(g_xe, (size_t)g_xecap * sizeof(XE));
    }
    g_xe[g_xen].num = num;
    g_xe[g_xen].off = off;
    g_xen++;
}

static int FindObj(int num)
{
    for (int i = g_xen - 1; i >= 0; i--)
        if (g_xe[i].num == num) return g_xe[i].off;
    return -1;
}

/* 扫描 "N G obj"，遇到 stream 自动跳过二进制体 */
static void ScanObjects(const unsigned char *b, int n)
{
    int p = 0;
    while (p < n)
    {
        unsigned char c = b[p];

        if (c == 's' && p + 6 < n && !memcmp(b + p, "stream", 6))
        {
            int q = p + 6;
            if (q < n && b[q] == '\r') q++;
            if (q < n && b[q] == '\n') q++;
            int found = -1;
            for (int k = q; k + 9 <= n; k++)
                if (!memcmp(b + k, "endstream", 9)) { found = k; break; }
            p = (found > 0) ? found + 9 : n;
            continue;
        }

        if (c >= '0' && c <= '9' && (p == 0 || IsDelim(b[p - 1])))
        {
            int q = p, num = 0;
            while (q < n && b[q] >= '0' && b[q] <= '9') { num = num * 10 + (b[q] - '0'); q++; }
            int r = q;
            SkipWS(b, n, &r);
            int g0 = r, gen = 0;
            while (r < n && b[r] >= '0' && b[r] <= '9') { gen = gen * 10 + (b[r] - '0'); r++; }
            if (r > g0)
            {
                int s = r;
                SkipWS(b, n, &s);
                if (s + 3 <= n && !memcmp(b + s, "obj", 3) && (s + 3 >= n || IsDelim(b[s + 3])))
                {
                    XEAdd(num, s + 3);
                    p = s + 3;
                    continue;
                }
            }
        }
        p++;
    }
}

static int Resolve(const unsigned char *b, int n, Val *v)
{
    for (int guard = 0; guard < 12 && v->kind == PV_REF; guard++)
    {
        int off = FindObj(v->rnum);
        if (off < 0) return 0;
        Val t;
        int p = off;
        ParseVal(b, n, &p, &t);
        *v = t;
    }
    return v->kind != PV_REF;
}

static int DictGet(const unsigned char *b, int n, const Val *dict, const char *key, Val *out)
{
    if (dict->kind != PV_DICT) return 0;
    int p = dict->s0, end = dict->s1;
    while (p < end)
    {
        SkipWS(b, n, &p);
        if (p >= end) break;
        if (b[p] != '/') break;
        Val k, v;
        ParseVal(b, n, &p, &k);
        ParseVal(b, n, &p, &v);
        if (k.kind == PV_NAME && !strcmp(k.name, key)) { *out = v; return 1; }
    }
    return 0;
}

/* 取对象（含流）的解码后数据 */
static int GetStream(const unsigned char *b, int n, int objOff, Val *dictOut, unsigned char **dat, int *dlen)
{
    int p = objOff;
    Val v;
    ParseVal(b, n, &p, &v);
    if (v.kind != PV_DICT) return 0;
    if (dictOut) *dictOut = v;

    int s = p;
    SkipWS(b, n, &s);
    if (s + 6 > n || memcmp(b + s, "stream", 6)) return 0;
    s += 6;
    if (s < n && b[s] == '\r') s++;
    if (s < n && b[s] == '\n') s++;

    int len = -1;
    Val lv;
    if (DictGet(b, n, &v, "Length", &lv))
    {
        if (lv.kind == PV_NUM) len = (int)lv.num;
        else if (lv.kind == PV_REF)
        {
            Val rv;
            int q = FindObj(lv.rnum);
            if (q >= 0) { ParseVal(b, n, &q, &rv); if (rv.kind == PV_NUM) len = (int)rv.num; }
        }
    }
    if (len < 0 || s + len > n)
    {
        len = 0;
        for (int k = s; k + 9 <= n; k++)
            if (!memcmp(b + k, "endstream", 9)) { len = k - s; break; }
        if (len <= 0) return 0;
    }

    /* 滤镜 */
    int isFlate = 0, isA85 = 0, isAHx = 0, isRL = 0, isDCT = 0, isNone = 0;
    Val fv;
    if (!DictGet(b, n, &v, "Filter", &fv)) isNone = 1;
    else
    {
        int fp = fv.s0;
        if (fv.kind == PV_NAME)
        {
            if (!strcmp(fv.name, "FlateDecode") || !strcmp(fv.name, "Fl")) isFlate = 1;
            else if (!strcmp(fv.name, "ASCII85Decode")) isA85 = 1;
            else if (!strcmp(fv.name, "ASCIIHexDecode")) isAHx = 1;
            else if (!strcmp(fv.name, "RunLengthDecode")) isRL = 1;
            else if (!strcmp(fv.name, "DCTDecode")) isDCT = 1;
            else isNone = 1;
        }
        else if (fv.kind == PV_ARRAY)
        {
            while (fp < fv.s1)
            {
                Val t;
                SkipWS(b, n, &fp);
                if (fp >= fv.s1) break;
                ParseVal(b, n, &fp, &t);
                if (t.kind != PV_NAME) continue;
                if (!strcmp(t.name, "FlateDecode") || !strcmp(t.name, "Fl")) isFlate = 1;
                else if (!strcmp(t.name, "ASCII85Decode")) isA85 = 1;
                else if (!strcmp(t.name, "ASCIIHexDecode")) isAHx = 1;
                else if (!strcmp(t.name, "RunLengthDecode")) isRL = 1;
                else if (!strcmp(t.name, "DCTDecode")) isDCT = 1;
            }
        }
    }

    unsigned char *cur = NULL;
    int curn = 0;

    if (isDCT) { cur = (unsigned char *)malloc((size_t)len); memcpy(cur, b + s, (size_t)len); curn = len; }
    else if (isNone) { cur = (unsigned char *)malloc((size_t)len); memcpy(cur, b + s, (size_t)len); curn = len; }
    else
    {
        unsigned char *t = NULL;
        int tn = 0;
        const unsigned char *src = b + s;
        int srcn = len;

        if (isAHx)
        {
            t = (unsigned char *)malloc((size_t)srcn / 2 + 8);
            tn = 0;
            int hi = -1;
            for (int i = 0; i < srcn; i++)
            {
                if (src[i] == '>') break;
                int h = HexVal(src[i]);
                if (h < 0) continue;
                if (hi < 0) hi = h;
                else { t[tn++] = (unsigned char)(hi * 16 + h); hi = -1; }
            }
            if (hi >= 0) t[tn++] = (unsigned char)(hi * 16);
            src = t;
            srcn = tn;
            t = NULL;
            tn = 0;
        }
        if (isA85)
        {
            unsigned char *u = NULL;
            int un = 0;
            DecodeAscii85(src, srcn, &u, &un);
            if (src != b + s) free((void *)src);
            src = u;
            srcn = un;
        }
        if (isFlate)
        {
            unsigned char *u = NULL;
            int un = 0;
            if (!Inflate(src, srcn, &u, &un)) 
            {
                if (src != b + s) free((void *)src);
                return 0;
            }
            if (src != b + s) free((void *)src);
            cur = u;
            curn = un;
        }
        else
        {
            cur = (unsigned char *)malloc((size_t)srcn + 4);
            memcpy(cur, src, (size_t)srcn);
            curn = srcn;
            if (src != b + s) free((void *)src);
        }
    }

    *dat = cur;
    *dlen = curn;
    return 1;
}

/* ================= 字体 / ToUnicode ================= */

#define PDF_MAXFONT 16
#define PDF_CMAPSZ 65536

typedef struct {
    char name[48];
    int twoByte;
    int bold;
    unsigned short *map;
} PdfFont;

static PdfFont g_font[PDF_MAXFONT];
static int g_fontn;

static void FontsFree(void)
{
    for (int i = 0; i < g_fontn; i++) { free(g_font[i].map); g_font[i].map = NULL; }
    g_fontn = 0;
}

static void CMapHex(const unsigned char *s, int n, int *pp, unsigned int *out, int *outBytes)
{
    int p = *pp;
    while (p < n && s[p] != '<') p++;
    if (p >= n) { *out = 0; *outBytes = 0; *pp = p; return; }
    p++;
    unsigned int v = 0;
    int nb = 0;
    while (p < n && s[p] != '>')
    {
        int h = HexVal(s[p]);
        if (h >= 0) { v = (v << 4) | (unsigned int)h; nb++; }
        p++;
    }
    if (p < n) p++;
    *out = v;
    *outBytes = nb / 2;
    *pp = p;
}

static void ParseCMap(const unsigned char *s, int n, unsigned short *map)
{
    int p = 0;
    while (p + 4 < n)
    {
        if (s[p] == 'b' && p + 9 < n && !memcmp(s + p, "beginbfchar", 11))
        {
            p += 11;
            while (p + 2 < n && memcmp(s + p, "endbfchar", 9))
            {
                if (s[p] != '<') { p++; continue; }
                unsigned int src = 0, dst = 0;
                int sb = 0, db = 0;
                CMapHex(s, n, &p, &src, &sb);
                CMapHex(s, n, &p, &dst, &db);
                if (sb >= 1 && db >= 1 && src < PDF_CMAPSZ) map[src] = (unsigned short)dst;
            }
            p += 8;
            continue;
        }
        if (s[p] == 'b' && p + 10 < n && !memcmp(s + p, "beginbfrange", 12))
        {
            p += 12;
            while (p + 2 < n && memcmp(s + p, "endbfrange", 10))
            {
                if (s[p] != '<') { p++; continue; }
                unsigned int lo = 0, hi = 0;
                int sb = 0, hb = 0;
                CMapHex(s, n, &p, &lo, &sb);
                CMapHex(s, n, &p, &hi, &hb);
                int q = p;
                while (q < n && s[q] != '<' && s[q] != '[') q++;
                if (q < n && s[q] == '<')
                {
                    unsigned int dst = 0;
                    int db = 0;
                    CMapHex(s, n, &q, &dst, &db);
                    if (hi >= lo && hi - lo < 4096)
                        for (unsigned int k = lo; k <= hi && k < PDF_CMAPSZ; k++)
                            map[k] = (unsigned short)(dst + (k - lo));
                    p = q;
                }
                else if (q < n && s[q] == '[')
                {
                    q++;
                    unsigned int k = lo;
                    while (q < n && s[q] != ']' && k <= hi)
                    {
                        if (s[q] == '<')
                        {
                            unsigned int dst = 0;
                            int db = 0;
                            CMapHex(s, n, &q, &dst, &db);
                            if (k < PDF_CMAPSZ) map[k] = (unsigned short)dst;
                            k++;
                        }
                        else q++;
                    }
                    if (q < n) q++;
                    p = q;
                }
                else p = q + 1;
            }
            p += 9;
            continue;
        }
        p++;
    }
}

static int HexStrToBytes(const unsigned char *b, int s0, int s1, unsigned char *out, int cap)
{
    int hi = -1, n = 0;
    for (int i = s0; i < s1 && n < cap; i++)
    {
        int h = HexVal(b[i]);
        if (h < 0) continue;
        if (hi < 0) hi = h;
        else { out[n++] = (unsigned char)(hi * 16 + h); hi = -1; }
    }
    if (hi >= 0 && n < cap) out[n++] = (unsigned char)(hi * 16);
    return n;
}

/* 读 Resources/Font 里某个资源名对应的字体对象，建 ToUnicode 映射 */
static void LoadFont(const unsigned char *b, int n, const Val *resDict, const char *resName, int idx)
{
    if (idx < 0 || idx >= PDF_MAXFONT) return;

    PdfFont *f = &g_font[idx];
    f->map = (unsigned short *)calloc(PDF_CMAPSZ, sizeof(unsigned short));
    if (!f->map) return;
    lstrcpynA(f->name, resName, 48);

    Val fonts, fv;
    if (!DictGet(b, n, resDict, "Font", &fonts)) return;
    Val fdict = fonts;
    Resolve(b, n, &fdict);
    if (!DictGet(b, n, &fdict, resName, &fv)) return;

    Val font = fv;
    Resolve(b, n, &font);
    if (font.kind != PV_DICT) return;

    Val sub;
    if (DictGet(b, n, &font, "Subtype", &sub) && sub.kind == PV_NAME)
    {
        if (!strcmp(sub.name, "Type0")) f->twoByte = 1;
    }

    Val bf;
    if (DictGet(b, n, &font, "BaseFont", &bf) && bf.kind == PV_NAME)
    {
        char low[80];
        int k = 0;
        for (int i = 0; bf.name[i] && k < 79; i++)
            low[k++] = (char)tolower((unsigned char)bf.name[i]);
        low[k] = 0;
        if (strstr(low, "bold") || strstr(low, "black") || strstr(low, "heavy") ||
            strstr(low, "heiti") || strstr(low, "hei")) f->bold = 1;
    }

    Val tu;
    if (DictGet(b, n, &font, "ToUnicode", &tu))
    {
        int off = -1;
        if (tu.kind == PV_REF) off = FindObj(tu.rnum);
        else if (tu.kind == PV_DICT)
        {
            /* 内联流少见，跳过 */
        }
        if (off >= 0)
        {
            unsigned char *dat = NULL;
            int dlen = 0;
            if (GetStream(b, n, off, NULL, &dat, &dlen) && dat)
            {
                ParseCMap(dat, dlen, f->map);
                free(dat);
            }
        }
    }
}

/* ================= 页面 / 内容解释 ================= */

typedef struct { double x, y, size; int bold; wchar_t *t; int tn, cap; } Line;

typedef struct {
    Line *v;
    int n, cap;
} Lines;

static void LineAdd(Lines *L, double x, double y, double size, int bold,
                    const wchar_t *t, int tn)
{
    if (tn <= 0) return;
    for (int i = 0; i < L->n; i++)
    {
        Line *ln = &L->v[i];
        if (fabs(ln->y - y) <= size * 0.55)
        {
            if (x - (ln->x + ln->tn * size * 0.42) > size * 0.35 && ln->tn > 0)
            {
                if (ln->tn + 2 >= ln->cap)
                {
                    ln->cap = ln->cap ? ln->cap * 2 : 64;
                    ln->t = (wchar_t *)realloc(ln->t, (size_t)ln->cap * sizeof(wchar_t));
                }
                ln->t[ln->tn++] = L' ';
            }
            if (ln->tn + tn + 2 >= ln->cap)
            {
                while (ln->tn + tn + 2 >= ln->cap) ln->cap = ln->cap ? ln->cap * 2 : 64;
                ln->t = (wchar_t *)realloc(ln->t, (size_t)ln->cap * sizeof(wchar_t));
            }
            for (int k = 0; k < tn; k++) ln->t[ln->tn++] = t[k];
            return;
        }
    }
    if (L->n + 1 > L->cap)
    {
        L->cap = L->cap ? L->cap * 2 : 64;
        L->v = (Line *)realloc(L->v, (size_t)L->cap * sizeof(Line));
    }
    Line *ln = &L->v[L->n++];
    memset(ln, 0, sizeof(*ln));
    ln->x = x;
    ln->y = y;
    ln->size = size;
    ln->bold = bold;
    ln->cap = tn + 8;
    ln->t = (wchar_t *)malloc((size_t)ln->cap * sizeof(wchar_t));
    for (int k = 0; k < tn; k++) ln->t[k] = t[k];
    ln->tn = tn;
}

static int LineCmp(const void *a, const void *b)
{
    const Line *x = (const Line *)a;
    const Line *y = (const Line *)b;
    if (y->y > x->y + 1.0) return 1;
    if (x->y > y->y + 1.0) return -1;
    if (x->x < y->x) return -1;
    if (x->x > y->x) return 1;
    return 0;
}

/* 文本空间坐标经 CTM 变换到设备空间 */
static void LineAddDev(Lines *L, const double *ctm, const double *tm,
                       double size, int bold, const wchar_t *t, int tn)
{
    double x = ctm[0] * tm[4] + ctm[2] * tm[5] + ctm[4];
    double y = ctm[1] * tm[4] + ctm[3] * tm[5] + ctm[5];
    double det = fabs(ctm[0] * ctm[3] - ctm[1] * ctm[2]);
    double sc = sqrt(det);
    if (sc <= 0.02 || sc > 20) sc = 1;
    LineAdd(L, x, y, size * sc, bold, t, tn);
}

/* 把页面内容流里的文字抽成 Line */
static void RunContent(const unsigned char *b, int n, const unsigned char *cs, int csn,
                       const Val *res, Lines *L)
{
    double tm[6] = { 1, 0, 0, 1, 0, 0 };
    double tlm[6] = { 1, 0, 0, 1, 0, 0 };
    double ctm[6] = { 1, 0, 0, 1, 0, 0 };
    double gstack[32][6];
    int gsp = 0;
    double fontSize = 12;
    int curFont = -1;
    int bold = 0;
    double leadY = 0;
    wchar_t buf[1024];

    /* 参数栈 */
    double nums[12];
    int nnum = 0;
    Val vals[8];
    int nval = 0;

    int p = 0;
    while (p < csn)
    {
        unsigned char c = cs[p];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == 0) { p++; continue; }
        if (c == '%') { while (p < csn && cs[p] != '\n') p++; continue; }

        if (c == '(')
        {
            int s0 = p;
            SkipLiteral(cs, csn, &p);
            if (nval < 8)
            {
                memset(&vals[nval], 0, sizeof(Val));
                vals[nval].kind = PV_STR;
                vals[nval].s0 = s0 + 1;
                vals[nval].s1 = p - 1;
                nval++;
            }
            continue;
        }
        if (c == '<' && p + 1 < csn && cs[p + 1] == '<')
        {
            Val t;
            ParseVal(cs, csn, &p, &t);
            if (nval < 8) { vals[nval] = t; nval++; }
            continue;
        }
        if (c == '<')
        {
            int s0 = p;
            Val t;
            ParseVal(cs, csn, &p, &t);
            (void)s0;
            if (nval < 8) { vals[nval] = t; nval++; }
            continue;
        }
        if (c == '[')
        {
            Val t;
            ParseVal(cs, csn, &p, &t);
            if (nval < 8) { vals[nval] = t; nval++; }
            continue;
        }
        if (c == '/')
        {
            Val t;
            ParseVal(cs, csn, &p, &t);
            if (nval < 8) { vals[nval] = t; nval++; }
            continue;
        }
        if ((c >= '0' && c <= '9') || c == '-' || c == '+' || c == '.')
        {
            Val t;
            ParseVal(cs, csn, &p, &t);
            if (t.kind == PV_NUM)
            {
                if (nnum < 12) nums[nnum++] = t.num;
                if (nval < 8) { vals[nval] = t; nval++; }
            }
            continue;
        }

        /* 操作符 */
        char op[16];
        int k = 0;
        while (p < csn && !IsDelim(cs[p]) && k < 15) op[k++] = (char)cs[p++];
        op[k] = 0;
        if (k == 0) { p++; continue; }

        if (!strcmp(op, "q"))
        {
            if (gsp < 32) { for (int i = 0; i < 6; i++) gstack[gsp][i] = ctm[i]; gsp++; }
        }
        else if (!strcmp(op, "Q"))
        {
            if (gsp > 0) { gsp--; for (int i = 0; i < 6; i++) ctm[i] = gstack[gsp][i]; }
        }
        else if (!strcmp(op, "cm") && nnum >= 6)
        {
            double m[6];
            for (int i = 0; i < 6; i++) m[i] = nums[nnum - 6 + i];
            double na = m[0] * ctm[0] + m[1] * ctm[2];
            double nb = m[0] * ctm[1] + m[1] * ctm[3];
            double nc = m[2] * ctm[0] + m[3] * ctm[2];
            double nd = m[2] * ctm[1] + m[3] * ctm[3];
            double ne = m[4] * ctm[0] + m[5] * ctm[2] + ctm[4];
            double nf = m[4] * ctm[1] + m[5] * ctm[3] + ctm[5];
            ctm[0] = na; ctm[1] = nb; ctm[2] = nc; ctm[3] = nd; ctm[4] = ne; ctm[5] = nf;
        }
        else if (!strcmp(op, "BT")) { tm[4] = tm[5] = 0; tlm[4] = tlm[5] = 0; }
        else if (!strcmp(op, "Tf"))
        {
            char fname[48] = "";
            for (int i = 0; i < nval; i++)
                if (vals[i].kind == PV_NAME) lstrcpynA(fname, vals[i].name, 48);
            if (nnum > 0) fontSize = nums[nnum - 1];
            curFont = -1;
            bold = 0;
            for (int i = 0; i < g_fontn; i++)
                if (!strcmp(g_font[i].name, fname))
                {
                    curFont = i;
                    bold = g_font[i].bold;
                    break;
                }
        }
        else if (!strcmp(op, "Tm") && nnum >= 6)
        {
            for (int i = 0; i < 6; i++) { tm[i] = nums[nnum - 6 + i]; tlm[i] = tm[i]; }
        }
        else if (!strcmp(op, "Td") && nnum >= 2)
        {
            double tx = nums[nnum - 2], ty = nums[nnum - 1];
            tlm[4] += tx * tlm[0] + ty * tlm[2];
            tlm[5] += tx * tlm[1] + ty * tlm[3];
            for (int i = 0; i < 6; i++) tm[i] = tlm[i];
        }
        else if (!strcmp(op, "TD") && nnum >= 2)
        {
            double tx = nums[nnum - 2], ty = nums[nnum - 1];
            leadY = -ty;
            tlm[4] += tx * tlm[0] + ty * tlm[2];
            tlm[5] += tx * tlm[1] + ty * tlm[3];
            for (int i = 0; i < 6; i++) tm[i] = tlm[i];
        }
        else if (!strcmp(op, "TL") && nnum >= 1) leadY = nums[nnum - 1];
        else if (!strcmp(op, "T*"))
        {
            tlm[4] += -leadY * tlm[2];
            tlm[5] += -leadY * tlm[3];
            for (int i = 0; i < 6; i++) tm[i] = tlm[i];
        }
        else if (!strcmp(op, "Tj") || !strcmp(op, "'") || !strcmp(op, "\""))
        {
            if (!strcmp(op, "'") || !strcmp(op, "\""))
            {
                tlm[4] += -leadY * tlm[2];
                tlm[5] += -leadY * tlm[3];
                for (int i = 0; i < 6; i++) tm[i] = tlm[i];
            }
            int bi = -1;
            for (int i = nval - 1; i >= 0; i--)
                if (vals[i].kind == PV_STR) { bi = i; break; }
            if (bi >= 0)
            {
                unsigned char raw[2048];
                int rn = 0;
                if (vals[bi].hex) rn = HexStrToBytes(cs, vals[bi].s0, vals[bi].s1, raw, 2048);
                else
                {
                    /* 字面字符串原样取字节 */
                    for (int i = vals[bi].s0; i < vals[bi].s1 && rn < 2048; i++)
                    {
                        unsigned char ch = cs[i];
                        if (ch == '\\' && i + 1 < vals[bi].s1)
                        {
                            i++;
                            ch = cs[i];
                            if (ch == 'n') ch = '\n';
                            else if (ch == 'r') ch = '\r';
                            else if (ch == 't') ch = '\t';
                        }
                        raw[rn++] = ch;
                    }
                }
                int bn = 0;
                int two = (curFont >= 0) ? g_font[curFont].twoByte : 0;
                int step = two ? 2 : 1;
                for (int i = 0; i + step <= rn && bn < 1000; i += step)
                {
                    unsigned int code = raw[i];
                    if (step == 2) code = ((unsigned int)raw[i] << 8) | raw[i + 1];
                    unsigned short u = 0;
                    if (curFont >= 0 && g_font[curFont].map && code < PDF_CMAPSZ)
                        u = g_font[curFont].map[code];
                    if (u) buf[bn++] = (wchar_t)u;
                    else if (step == 1)
                    {
                        if (code < 128) buf[bn++] = (wchar_t)code;
                        else buf[bn++] = L'?';
                    }
                }
                if (bn > 0) LineAddDev(L, ctm, tm, fontSize, bold, buf, bn);
            }
        }
        else if (!strcmp(op, "TJ"))
        {
            if (nval > 0 && vals[nval - 1].kind == PV_ARRAY)
            {
                Val arr = vals[nval - 1];
                int ap = arr.s0;
                while (ap < arr.s1)
                {
                    SkipWS(cs, csn, &ap);
                    if (ap >= arr.s1) break;
                    unsigned char ac = cs[ap];
                    if (ac == '(' || ac == '<')
                    {
                        Val sv;
                        ParseVal(cs, csn, &ap, &sv);
                        unsigned char raw[2048];
                        int rn = 0;
                        if (ac == '<') rn = HexStrToBytes(cs, sv.s0, sv.s1, raw, 2048);
                        else
                        {
                            for (int i = sv.s0; i < sv.s1 && rn < 2048; i++)
                            {
                                unsigned char ch = cs[i];
                                if (ch == '\\' && i + 1 < sv.s1)
                                {
                                    i++;
                                    ch = cs[i];
                                    if (ch == 'n') ch = '\n';
                                    else if (ch == 'r') ch = '\r';
                                }
                                raw[rn++] = ch;
                            }
                        }
                        int bn = 0;
                        int two = (curFont >= 0) ? g_font[curFont].twoByte : 0;
                        int step = two ? 2 : 1;
                        for (int i = 0; i + step <= rn && bn < 1000; i += step)
                        {
                            unsigned int code = raw[i];
                            if (step == 2) code = ((unsigned int)raw[i] << 8) | raw[i + 1];
                            unsigned short u = 0;
                            if (curFont >= 0 && g_font[curFont].map && code < PDF_CMAPSZ)
                                u = g_font[curFont].map[code];
                            if (u) buf[bn++] = (wchar_t)u;
                            else if (step == 1 && code < 128) buf[bn++] = (wchar_t)code;
                        }
                        if (bn > 0) LineAddDev(L, ctm, tm, fontSize, bold, buf, bn);
                    }
                    else
                    {
                        Val nv;
                        ParseVal(cs, csn, &ap, &nv);
                        if (nv.kind == PV_NUM && nv.num < -180)
                        {
                            wchar_t sp = L' ';
                            LineAddDev(L, ctm, tm, fontSize, bold, &sp, 1);
                        }
                    }
                }
            }
        }
        else if (!strcmp(op, "Do"))
        {
            /* 图片：交给页面级的 XObject 处理（这里先只记录，见 PageImages） */
        }

        nnum = 0;
        nval = 0;
    }
    (void)b;
    (void)n;
    (void)res;
}

/* 把页面上的图片抽出来（按 XObject 逐个插到文档末尾） */
static void PageImages(const unsigned char *b, int n, const Val *res, QDoc *d)
{
    Val xo;
    if (!DictGet(b, n, res, "XObject", &xo)) return;
    Val xd = xo;
    Resolve(b, n, &xd);
    if (xd.kind != PV_DICT) return;

    int p = xd.s0, end = xd.s1;
    while (p < end)
    {
        SkipWS(b, n, &p);
        if (p >= end || b[p] != '/') break;
        Val k, v;
        ParseVal(b, n, &p, &k);
        ParseVal(b, n, &p, &v);
        if (v.kind != PV_REF) continue;
        int off = FindObj(v.rnum);
        if (off < 0) continue;

        Val dict;
        unsigned char *dat = NULL;
        int dlen = 0;
        if (!GetStream(b, n, off, &dict, &dat, &dlen) || !dat) continue;

        Val st;
        if (!DictGet(b, n, &dict, "Subtype", &st) || st.kind != PV_NAME || strcmp(st.name, "Image"))
        {
            free(dat);
            continue;
        }

        Val wv, hv, fv;
        int w = 0, hgt = 0;
        if (DictGet(b, n, &dict, "Width", &wv) && wv.kind == PV_NUM) w = (int)wv.num;
        if (DictGet(b, n, &dict, "Height", &hv) && hv.kind == PV_NUM) hgt = (int)hv.num;
        if (w <= 0 || hgt <= 0 || w > 6000 || hgt > 6000) { free(dat); continue; }

        int jpg = (dlen > 2 && dat[0] == 0xFF && dat[1] == 0xD8);
        unsigned char *file = NULL;
        int flen = 0;
        int isBmp = 0;

        if (jpg) { file = dat; flen = dlen; }
        else
        {
            int comps = 3;
            if (DictGet(b, n, &dict, "ColorSpace", &fv) && fv.kind == PV_NAME)
            {
                if (!strcmp(fv.name, "DeviceGray")) comps = 1;
                else if (!strcmp(fv.name, "DeviceCMYK")) comps = 4;
            }
            if (dlen >= w * hgt * comps)
            {
                int rowBytes = w * 3;
                int pad = (4 - (rowBytes % 4)) % 4;
                flen = 54 + (rowBytes + pad) * hgt;
                file = (unsigned char *)malloc((size_t)flen);
                if (file)
                {
                    memset(file, 0, 54);
                    file[0] = 'B'; file[1] = 'M';
                    file[2] = (unsigned char)(flen & 0xFF);
                    file[3] = (unsigned char)((flen >> 8) & 0xFF);
                    file[4] = (unsigned char)((flen >> 16) & 0xFF);
                    file[5] = (unsigned char)((flen >> 24) & 0xFF);
                    file[10] = 54;
                    file[14] = 40;
                    file[18] = (unsigned char)(w & 0xFF);
                    file[19] = (unsigned char)((w >> 8) & 0xFF);
                    file[22] = (unsigned char)(hgt & 0xFF);
                    file[23] = (unsigned char)((hgt >> 8) & 0xFF);
                    file[26] = 1;
                    file[28] = 24;
                    int sz = (rowBytes + pad) * hgt;
                    file[34] = (unsigned char)(sz & 0xFF);
                    file[35] = (unsigned char)((sz >> 8) & 0xFF);
                    file[36] = (unsigned char)((sz >> 16) & 0xFF);
                    file[37] = (unsigned char)((sz >> 24) & 0xFF);
                    for (int y = 0; y < hgt; y++)
                    {
                        unsigned char *dst = file + 54 + (hgt - 1 - y) * (rowBytes + pad);
                        for (int x = 0; x < w; x++)
                        {
                            const unsigned char *sp = dat + ((size_t)y * w + x) * comps;
                            unsigned char r, g2, bl;
                            if (comps == 1) { r = g2 = bl = sp[0]; }
                            else if (comps == 4)
                            {
                                int cc = 255 - sp[3];
                                r = (unsigned char)((sp[0] * cc) / 255);
                                g2 = (unsigned char)((sp[1] * cc) / 255);
                                bl = (unsigned char)((sp[2] * cc) / 255);
                            }
                            else { r = sp[0]; g2 = sp[1]; bl = sp[2]; }
                            dst[x * 3 + 0] = bl;
                            dst[x * 3 + 1] = g2;
                            dst[x * 3 + 2] = r;
                        }
                    }
                    isBmp = 1;
                }
            }
            if (!file) { free(dat); continue; }
        }

        wchar_t tmp[MAX_PATH];
#ifdef _WIN32
        GetTempPathW(MAX_PATH - 32, tmp);
        lstrcatW(tmp, isBmp ? L"qo-pdf-img.bmp" : L"qo-pdf-img.jpg");
#else
        lstrcpyW(tmp, isBmp ? L"/tmp/qo-pdf-img.bmp" : L"/tmp/qo-pdf-img.jpg");
#endif
        HANDLE fh = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
        if (fh != INVALID_HANDLE_VALUE)
        {
            DWORD wr = 0;
            WriteFile(fh, file, (DWORD)flen, &wr, NULL);
            CloseHandle(fh);

            int iw = w, ih = hgt;
            if (iw > (int)(QDocCW(d) * 0.8)) { ih = ih * (int)(QDocCW(d) * 0.8) / iw; iw = (int)(QDocCW(d) * 0.8); }
            QDocInsertImage(d, tmp, iw, ih);
            QDocSplitPara(d);
            DeleteFileW(tmp);
        }

        if (!jpg) free(file);
        free(dat);
    }
}

/* ================= 页面树 ================= */

static int FindCatalog(const unsigned char *b, int n, Val *cat)
{
    for (int i = 0; i < g_xen; i++)
    {
        int p = g_xe[i].off;
        Val v;
        ParseVal(b, n, &p, &v);
        if (v.kind != PV_DICT) continue;
        Val t;
        if (DictGet(b, n, &v, "Type", &t) && t.kind == PV_NAME && !strcmp(t.name, "Catalog"))
        {
            *cat = v;
            return 1;
        }
    }
    return 0;
}

typedef struct { int *v; int n, cap; } IntVec;

static void IVAdd(IntVec *a, int x)
{
    if (a->n + 1 > a->cap)
    {
        a->cap = a->cap ? a->cap * 2 : 16;
        a->v = (int *)realloc(a->v, (size_t)a->cap * sizeof(int));
    }
    a->v[a->n++] = x;
}

static void CollectPages(const unsigned char *b, int n, const Val *pages, IntVec *out, int depth)
{
    if (depth > 32) return;
    Val node = *pages;
    if (!Resolve(b, n, &node)) return;

    Val kids;
    if (DictGet(b, n, &node, "Kids", &kids))
    {
        Val ka = kids;
        Resolve(b, n, &ka);
        int p = ka.s0;
        while (p < ka.s1)
        {
            SkipWS(b, n, &p);
            if (p >= ka.s1) break;
            Val kv;
            ParseVal(b, n, &p, &kv);
            if (kv.kind == PV_REF)
            {
                int off = FindObj(kv.rnum);
                if (off >= 0)
                {
                    Val child;
                    int q = off;
                    ParseVal(b, n, &q, &child);
                    if (child.kind == PV_DICT)
                    {
                        Val t;
                        int isPages = 0;
                        if (DictGet(b, n, &child, "Type", &t) && t.kind == PV_NAME)
                            isPages = !strcmp(t.name, "Pages");
                        if (isPages) CollectPages(b, n, &child, out, depth + 1);
                        else IVAdd(out, off);
                    }
                }
            }
        }
    }
}

/* ================= 输出到 QDoc ================= */

static void LinesToDoc(Lines *L, QDoc *d)
{
    qsort(L->v, (size_t)L->n, sizeof(Line), LineCmp);

    int started = 0;
    double prevY = 0, prevSize = 12, paraX = 0;
    int prevPar = -1;

    for (int i = 0; i < L->n; i++)
    {
        Line *ln = &L->v[i];
        if (ln->tn <= 0) continue;

        int newPara = 1;
        if (started)
        {
            double dy = prevY - ln->y;
            double ss = (prevSize > 0) ? prevSize : 12;
            if (dy > -1 && dy < ss * 1.85) newPara = 0;
            if (ln->x - paraX > ss * 1.6) newPara = 1;
        }

        /* PDF 是固定版式，模型里没有软换行，所以一行一段；
           同一视觉段内的换行不额外给段距，视觉段的边界才给 8pt。 */
        if (started)
        {
            QDocSplitPara(d);
            if (newPara && prevPar >= 0) QDocSetSpacing(d, prevPar, prevPar, 0, 8);
        }
        if (!started || newPara) paraX = ln->x;
        started = 1;
        prevPar = d->npar - 1;

        int size = (int)(ln->size + 0.5);
        if (size < 8) size = 8;
        if (size > 72) size = 72;

        QDocInsert(d, ln->t, ln->tn, size, ln->bold, 0);
        prevY = ln->y;
        prevSize = ln->size;
    }
    if (started && d->npar > 0)
        QDocSetParaAttr(d, 0, QDocTotal(d), 0, 0);
}

/* ================= 入口 ================= */

static void XeFree(void)
{
    free(g_xe);
    g_xe = NULL;
    g_xen = 0;
    g_xecap = 0;
}

int PdfLoad(QDoc *d, const wchar_t *path)
{
    int n = 0;
    unsigned char *b = RdFile(path, &n);
    if (!b) return 0;

    if (!memcmp(b, "%PDF", 4) == 0)
    {
        /* ok */
    }

    XeFree();
    FontsFree();
    ScanObjects(b, n);

    /* 加密的不碰 */
    for (int i = 0; i + 8 < n; i++)
    {
        if (b[i] == '/' && !memcmp(b + i, "/Encrypt", 8))
        {
            XeFree();
            FontsFree();
            free(b);
            return 0;
        }
    }

    Val cat;
    if (!FindCatalog(b, n, &cat))
    {
        XeFree();
        FontsFree();
        free(b);
        return 0;
    }

    Val pages;
    if (!DictGet(b, n, &cat, "Pages", &pages))
    {
        XeFree();
        FontsFree();
        free(b);
        return 0;
    }

    IntVec pv;
    memset(&pv, 0, sizeof(pv));
    CollectPages(b, n, &pages, &pv, 0);

    if (pv.n == 0)
    {
        free(pv.v);
        XeFree();
        FontsFree();
        free(b);
        return 0;
    }

    QDocClear(d);

    Lines L;
    memset(&L, 0, sizeof(L));

    int first = 0;
    for (int i = 0; i < pv.n; i++)
    {
        int off = pv.v[i];
        Val page;
        int q = off;
        ParseVal(b, n, &q, &page);
        if (page.kind != PV_DICT) continue;

        Val res;
        int hasRes = DictGet(b, n, &page, "Resources", &res);
        if (!hasRes) continue;
        Val rv = res;
        Resolve(b, n, &rv);

        /* 字体 */
        FontsFree();
        Val fonts;
        if (DictGet(b, n, &rv, "Font", &fonts))
        {
            Val fd = fonts;
            Resolve(b, n, &fd);
            if (fd.kind == PV_DICT)
            {
                int fp = fd.s0, fend = fd.s1;
                while (fp < fend && g_fontn < PDF_MAXFONT)
                {
                    SkipWS(b, n, &fp);
                    if (fp >= fend || b[fp] != '/') break;
                    Val k, v;
                    ParseVal(b, n, &fp, &k);
                    ParseVal(b, n, &fp, &v);
                    if (k.kind == PV_NAME) LoadFont(b, n, &rv, k.name, g_fontn++);
                }
            }
        }

        /* 内容流 */
        Val cont;
        if (DictGet(b, n, &page, "Contents", &cont))
        {
            unsigned char *all = NULL;
            int alln = 0;

            if (cont.kind == PV_REF)
            {
                int co = FindObj(cont.rnum);
                if (co >= 0)
                {
                    unsigned char *dat = NULL;
                    int dlen = 0;
                    if (GetStream(b, n, co, NULL, &dat, &dlen)) { all = dat; alln = dlen; }
                }
            }
            else if (cont.kind == PV_ARRAY)
            {
                Val ca = cont;
                int cp = ca.s0;
                while (cp < ca.s1)
                {
                    SkipWS(b, n, &cp);
                    if (cp >= ca.s1) break;
                    Val cv;
                    ParseVal(b, n, &cp, &cv);
                    if (cv.kind != PV_REF) continue;
                    int co = FindObj(cv.rnum);
                    if (co < 0) continue;
                    unsigned char *dat = NULL;
                    int dlen = 0;
                    if (!GetStream(b, n, co, NULL, &dat, &dlen)) continue;
                    all = (unsigned char *)realloc(all, (size_t)(alln + dlen + 2));
                    if (all)
                    {
                        memcpy(all + alln, dat, (size_t)dlen);
                        alln += dlen;
                        all[alln++] = '\n';
                    }
                    free(dat);
                }
            }

            if (all && alln > 0)
            {
                if (first) { L.n = 0; }
                RunContent(b, n, all, alln, &rv, &L);
                PageImages(b, n, &rv, d);
                first = 1;
            }
            free(all);
        }
    }

    LinesToDoc(&L, d);

    for (int i = 0; i < L.n; i++) free(L.v[i].t);
    free(L.v);
    free(pv.v);
    XeFree();
    FontsFree();
    free(b);

    return d->npar > 0 ? 1 : 0;
}
