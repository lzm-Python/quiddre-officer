/*
 * pngenc.c - 最小 PNG 编码器（store deflate），平台无关
 */
#include <stdlib.h>
#include <string.h>
#include "pngenc.h"
#include "oozip.h"

typedef struct { unsigned char *p; int n, cap; } Buf;

static int BufAdd(Buf *b, const void *d, int n)
{
    if (n <= 0) return 1;
    if (b->n + n > b->cap)
    {
        int nc = b->cap ? b->cap : 1024;
        while (nc < b->n + n) nc *= 2;
        unsigned char *q = (unsigned char *)realloc(b->p, (size_t)nc);
        if (!q) return 0;
        b->p = q;
        b->cap = nc;
    }
    memcpy(b->p + b->n, d, (size_t)n);
    b->n += n;
    return 1;
}

static void PutBE32(unsigned char *p, unsigned v)
{
    p[0] = (unsigned char)(v >> 24);
    p[1] = (unsigned char)(v >> 16);
    p[2] = (unsigned char)(v >> 8);
    p[3] = (unsigned char)v;
}

static unsigned Adler32(const unsigned char *p, int n)
{
    unsigned s1 = 1, s2 = 0;
    int i = 0;
    while (i < n)
    {
        int k = n - i;
        if (k > 5552) k = 5552;      /* 5552 是 adler32 的安全块长，避免溢出 */
        for (int j = 0; j < k; j++)
        {
            s1 += p[i + j];
            s2 += s1;
        }
        s1 %= 65521u;
        s2 %= 65521u;
        i += k;
    }
    return (s2 << 16) | s1;
}

/* 写一个 PNG 块：len + type + data + crc(type+data) */
static int Chunk(Buf *b, const char *type, const unsigned char *data, int n)
{
    unsigned char hd[8];
    PutBE32(hd, (unsigned)n);
    memcpy(hd + 4, type, 4);
    if (!BufAdd(b, hd, 8)) return 0;
    if (n > 0 && !BufAdd(b, data, n)) return 0;

    unsigned char *tmp = (unsigned char *)malloc((size_t)n + 4);
    if (!tmp) return 0;
    memcpy(tmp, type, 4);
    if (n > 0) memcpy(tmp + 4, data, (size_t)n);
    unsigned crc = OOCrc32(tmp, n + 4);
    free(tmp);

    unsigned char cb[4];
    PutBE32(cb, crc);
    return BufAdd(b, cb, 4);
}

int PngEncodeRGBA(const unsigned char *rgba, int w, int h, unsigned char **out, int *outlen)
{
    if (!rgba || !out || !outlen || w <= 0 || h <= 0) return 0;
    if (w > 30000 || h > 30000) return 0;
    long long rawLenLL = (long long)h * (1LL + (long long)w * 4);
    if (rawLenLL > 512LL * 1024 * 1024) return 0;
    int rawLen = (int)rawLenLL;

    /* 扫描线：每行 1 字节滤波类型 0 + w*4 */
    unsigned char *raw = (unsigned char *)malloc((size_t)rawLen);
    if (!raw) return 0;
    for (int y = 0; y < h; y++)
    {
        unsigned char *dst = raw + (size_t)y * (1 + w * 4);
        dst[0] = 0;
        memcpy(dst + 1, rgba + (size_t)y * w * 4, (size_t)w * 4);
    }

    Buf z; z.p = NULL; z.n = 0; z.cap = 0;
    unsigned char zh[2];
    zh[0] = 0x78; zh[1] = 0x01;                 /* CMF/FLG，(0x7801)%31==0 */
    if (!BufAdd(&z, zh, 2)) { free(raw); free(z.p); return 0; }

    int off = 0;
    while (off < rawLen)
    {
        int k = rawLen - off;
        if (k > 65535) k = 65535;
        int last = (off + k >= rawLen);
        unsigned char bh[5];
        bh[0] = (unsigned char)(last ? 1 : 0);  /* BFINAL, BTYPE=00 stored */
        bh[1] = (unsigned char)(k & 0xFF);
        bh[2] = (unsigned char)((k >> 8) & 0xFF);
        bh[3] = (unsigned char)(~k & 0xFF);
        bh[4] = (unsigned char)((~k >> 8) & 0xFF);
        if (!BufAdd(&z, bh, 5) || !BufAdd(&z, raw + off, k)) { free(raw); free(z.p); return 0; }
        off += k;
    }
    unsigned char ad[4];
    PutBE32(ad, Adler32(raw, rawLen));
    if (!BufAdd(&z, ad, 4)) { free(raw); free(z.p); return 0; }
    free(raw);

    Buf b; b.p = NULL; b.n = 0; b.cap = 0;
    static const unsigned char sig[8] = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A };
    unsigned char ihdr[13];
    PutBE32(ihdr, (unsigned)w);
    PutBE32(ihdr + 4, (unsigned)h);
    ihdr[8] = 8;        /* 位深 */
    ihdr[9] = 6;        /* 真彩 + alpha */
    ihdr[10] = 0; ihdr[11] = 0; ihdr[12] = 0;

    int ok = BufAdd(&b, sig, 8) && Chunk(&b, "IHDR", ihdr, 13) &&
             Chunk(&b, "IDAT", z.p, z.n) && Chunk(&b, "IEND", NULL, 0);
    free(z.p);
    if (!ok) { free(b.p); return 0; }

    *out = b.p;
    *outlen = b.n;
    return 1;
}
