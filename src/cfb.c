/*
 * cfb.c — 复合文件二进制格式读取器（纯 C，零第三方库）。
 *
 * 结构：512 字节头 → FAT 表（扇区链）→ MiniFAT（小于 4096 字节的流走这里）
 *      → 目录（每项 128 字节）→ 各流的数据按链拼出来。
 * 内存策略：整个文件读进内存，FAT / MiniFAT 常驻，流按需拼。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "cfb.h"

#define CFB_MAXFILE   (96 * 1024 * 1024)   /* 老 Office 文件再大也不该超这个 */
#define CFB_MAXENTRY  4096
#define CFB_FREESECT  0xFFFFFFFFu
#define CFB_ENDOFCHAIN 0xFFFFFFFEu
#define CFB_MAXREGSECT 0xFFFFFFFAu

typedef struct {
    wchar_t name[64];
    int type;            /* 1 storage 2 stream 5 root */
    unsigned start;
    unsigned size;
} CfbEntry;

struct Cfb {
    unsigned char *buf;      /* 整个文件 */
    int    len;
    unsigned ss;             /* 扇区大小，通常 512 */
    unsigned mss;            /* mini 扇区大小，通常 64 */
    unsigned cutoff;         /* 小于它就进 mini stream，通常 4096 */
    unsigned *fat;
    int    nfat;
    unsigned *minifat;
    int    nminifat;
    unsigned miniStart;
    int    miniLen;
    unsigned char *miniBuf;  /* root 流，即 mini stream 本体 */
    CfbEntry *ent;
    int    nent;
};

static unsigned Rd16(const unsigned char *p) { return (unsigned)p[0] | ((unsigned)p[1] << 8); }
static unsigned Rd32(const unsigned char *p)
{
    return (unsigned)p[0] | ((unsigned)p[1] << 8) | ((unsigned)p[2] << 16) | ((unsigned)p[3] << 24);
}

static void *Xalloc(size_t n)
{
    void *p = malloc(n ? n : 1);
    if (p) memset(p, 0, n ? n : 1);
    return p;
}

/* UTF-16LE → wchar_t */
static void U16ToW(const unsigned char *s, int nbytes, wchar_t *out, int cap)
{
    int k = 0;
    for (int i = 0; i + 1 < nbytes && k < cap - 1; i += 2)
    {
        unsigned c = Rd16(s + i);
        if (c == 0) break;
        out[k++] = (wchar_t)c;
    }
    out[k] = 0;
}

static int WcsEqI(const wchar_t *a, const wchar_t *b)
{
    if (!a || !b) return 0;
    while (*a && *b)
    {
        wchar_t x = *a, y = *b;
        if (x >= L'A' && x <= L'Z') x += 32;
        if (y >= L'A' && y <= L'Z') y += 32;
        if (x != y) return 0;
        a++; b++;
    }
    return *a == 0 && *b == 0;
}

/* 扇区号 → 文件偏移；越界给 -1 */
static long SectOff(const Cfb *c, unsigned sect)
{
    if (sect > CFB_MAXREGSECT) return -1;
    long off = (long)(sect + 1) * (long)c->ss;
    if (off < 0 || off + (long)c->ss > (long)c->len) return -1;
    return off;
}

/* 沿链把内容拼出来。mini=1 时单元 64 字节、来自 miniBuf/minifat */
static unsigned char *ReadChain(const Cfb *c, unsigned start, unsigned size, int mini)
{
    if (size == 0 || size > (unsigned)CFB_MAXFILE) return NULL;
    unsigned char *out = (unsigned char *)Xalloc(size);
    if (!out) return NULL;

    unsigned unit = mini ? c->mss : c->ss;
    unsigned *tbl = mini ? c->minifat : c->fat;
    int ntbl = mini ? c->nminifat : c->nfat;
    unsigned long long total = 0;   /* 累计字节，用来防超界与死循环 */

    unsigned sect = start;
    unsigned got = 0;
    int guard = 0;
    while (got < size)
    {
        if (guard++ > 1 << 23) { free(out); return NULL; }
        if (sect >= (unsigned)ntbl) { free(out); return NULL; }
        unsigned n = size - got;
        if (n > unit) n = unit;

        const unsigned char *src = NULL;
        if (mini)
        {
            unsigned long long off = (unsigned long long)sect * unit;
            if (off + n > (unsigned long long)c->miniLen) { free(out); return NULL; }
            src = c->miniBuf + off;
        }
        else
        {
            long off = SectOff(c, sect);
            if (off < 0) { free(out); return NULL; }
            src = c->buf + off;
        }
        memcpy(out + got, src, n);
        got += n;
        total += n;
        if (total > (unsigned)CFB_MAXFILE) { free(out); return NULL; }

        unsigned nx = tbl[sect];
        if (nx >= CFB_MAXREGSECT) break;   /* 到链尾 / 空闲 / 结束标记 */
        sect = nx;
    }
    if (got < size) { free(out); return NULL; }
    return out;
}

/* 收集一个扇区链里的所有扇区号，返回个数；比 ReadChain 更通用（目录、FAT 表用） */
static int CollectChain(const Cfb *c, unsigned start, unsigned **outSects)
{
    unsigned *arr = NULL;
    int n = 0, cap = 0;
    unsigned sect = start;
    int guard = 0;
    while (sect < CFB_MAXREGSECT)
    {
        if (guard++ > 1 << 23 || sect >= (unsigned)c->nfat) break;
        if (n >= cap)
        {
            int nc = cap ? cap * 2 : 16;
            unsigned *t = (unsigned *)realloc(arr, (size_t)nc * sizeof(unsigned));
            if (!t) break;
            arr = t; cap = nc;
        }
        arr[n++] = sect;
        sect = c->fat[sect];
    }
    *outSects = arr;
    return n;
}

static int LoadDir(Cfb *c, unsigned dirStart)
{
    unsigned *secs = NULL;
    int ns = CollectChain(c, dirStart, &secs);
    if (ns <= 0) { free(secs); return 0; }

    c->ent = (CfbEntry *)Xalloc(sizeof(CfbEntry) * CFB_MAXENTRY);
    if (!c->ent) { free(secs); return 0; }
    c->nent = 0;

    for (int i = 0; i < ns && c->nent < CFB_MAXENTRY; i++)
    {
        long off = SectOff(c, secs[i]);
        if (off < 0) continue;
        const unsigned char *p = c->buf + off;
        unsigned cnt = c->ss / 128;
        for (unsigned k = 0; k < cnt && c->nent < CFB_MAXENTRY; k++, p += 128)
        {
            unsigned nameLen = Rd16(p + 64);
            int type = p[66];
            if (type == 0) continue;                  /* 空项 */
            CfbEntry *e = &c->ent[c->nent];
            int nb = (int)nameLen - 2;
            if (nb < 0) nb = 0;
            if (nb > 62) nb = 62;
            U16ToW(p, nb, e->name, 64);
            e->type = type;
            e->start = Rd32(p + 116);
            e->size = Rd32(p + 120);
            c->nent++;
        }
    }
    free(secs);
    return c->nent > 0;
}

Cfb *CfbOpenMem(const unsigned char *data, int len)
{
    if (!data || len < 512) return NULL;
    static const unsigned char SIG[8] = { 0xD0, 0xCF, 0x11, 0xE0, 0xA1, 0xB1, 0x1A, 0xE1 };
    if (memcmp(data, SIG, 8) != 0) return NULL;

    Cfb *c = (Cfb *)Xalloc(sizeof(Cfb));
    if (!c) return NULL;
    c->buf = (unsigned char *)Xalloc((size_t)len);
    if (!c->buf) { free(c); return NULL; }
    memcpy(c->buf, data, (size_t)len);
    c->len = len;

    unsigned shift = Rd16(data + 30);
    if (shift < 7 || shift > 12) { CfbClose(c); return NULL; }
    c->ss = 1u << shift;
    unsigned mshift = Rd16(data + 32);
    if (mshift < 4 || mshift > 12) mshift = 6;
    c->mss = 1u << mshift;
    if (c->ss <= 512) { c->ss = 512; }        /* v3 一律 512 */
    c->cutoff = Rd32(data + 56);
    if (c->cutoff == 0) c->cutoff = 4096;
    unsigned dirStart = Rd32(data + 48);
    unsigned firstMiniFat = Rd32(data + 60);
    unsigned numMiniFat = Rd32(data + 64);
    unsigned firstDifat = Rd32(data + 68);
    unsigned numDifat = Rd32(data + 72);

    /* ---- 收集 FAT 扇区号：头里 109 项 + 后续 DIFAT 链 ---- */
    unsigned *fatSects = NULL;
    int nFatSects = 0, capFat = 0;
#define PUSH_FAT(v) do { \
        if ((v) < CFB_MAXREGSECT) { \
            if (nFatSects >= capFat) { \
                int nc = capFat ? capFat * 2 : 128; \
                unsigned *t = (unsigned *)realloc(fatSects, (size_t)nc * sizeof(unsigned)); \
                if (!t) break; \
                fatSects = t; capFat = nc; \
            } \
            fatSects[nFatSects++] = (v); \
        } } while (0)

    for (int i = 0; i < 109; i++) PUSH_FAT(Rd32(data + 76 + i * 4));

    /* 先按已有 FAT 表建 fat 数组，才能走 DIFAT 链 */
    c->nfat = nFatSects * (int)(c->ss / 4);
    if (c->nfat > 0)
    {
        c->fat = (unsigned *)Xalloc(sizeof(unsigned) * (size_t)c->nfat);
        if (!c->fat) { free(fatSects); CfbClose(c); return NULL; }
        for (int i = 0; i < nFatSects; i++)
        {
            long off = SectOff(c, fatSects[i]);
            if (off < 0) continue;
            const unsigned char *p = c->buf + off;
            unsigned cnt = c->ss / 4;
            for (unsigned k = 0; k < cnt; k++)
                c->fat[i * (int)cnt + k] = Rd32(p + k * 4);
        }

        /* DIFAT 链：每个 DIFAT 扇区末尾 4 字节指向下一个 */
        unsigned ds = firstDifat;
        int guard = 0;
        while (ds < CFB_MAXREGSECT && guard++ < (int)numDifat + 8)
        {
            long off = SectOff(c, ds);
            if (off < 0) break;
            const unsigned char *p = c->buf + off;
            unsigned cnt = c->ss / 4 - 1;
            for (unsigned k = 0; k < cnt; k++)
            {
                unsigned v = Rd32(p + k * 4);
                if (v >= CFB_MAXREGSECT) continue;
                long o2 = SectOff(c, v);
                if (o2 < 0) continue;
                int base = c->nfat;
                c->nfat += (int)(c->ss / 4);
                unsigned *nf = (unsigned *)realloc(c->fat, sizeof(unsigned) * (size_t)c->nfat);
                if (!nf) break;
                c->fat = nf;
                for (unsigned j = 0; j < c->ss / 4; j++)
                    c->fat[base + (int)j] = Rd32(c->buf + o2 + j * 4);
                PUSH_FAT(v);
            }
            ds = Rd32(p + (c->ss / 4 - 1) * 4);
        }
    }
    free(fatSects);
#undef PUSH_FAT

    if (!c->fat || c->nfat <= 0) { CfbClose(c); return NULL; }

    /* ---- 目录 ---- */
    if (!LoadDir(c, dirStart)) { CfbClose(c); return NULL; }

    /* ---- root 的流就是 mini stream，先把它读出来 ---- */
    c->miniStart = 0; c->miniLen = 0;
    for (int i = 0; i < c->nent; i++)
        if (c->ent[i].type == 5) { c->miniStart = c->ent[i].start; c->miniLen = (int)c->ent[i].size; break; }

    if (c->miniLen > 0)
        c->miniBuf = ReadChain(c, c->miniStart, (unsigned)c->miniLen, 0);

    /* ---- MiniFAT ---- */
    if (numMiniFat > 0)
    {
        unsigned *secs = NULL;
        int ns = CollectChain(c, firstMiniFat, &secs);
        if (ns > 0)
        {
            c->nminifat = ns * (int)(c->ss / 4);
            c->minifat = (unsigned *)Xalloc(sizeof(unsigned) * (size_t)c->nminifat);
            if (c->minifat)
            {
                for (int i = 0; i < ns; i++)
                {
                    long off = SectOff(c, secs[i]);
                    if (off < 0) continue;
                    for (unsigned k = 0; k < c->ss / 4; k++)
                        c->minifat[i * (int)(c->ss / 4) + k] = Rd32(c->buf + off + k * 4);
                }
            }
        }
        free(secs);
    }
    return c;
}

Cfb *CfbOpen(const CFB_PATH path)
{
#ifdef _WIN32
    FILE *f = _wfopen(path, L"rb");
#else
    FILE *f = fopen(path, "rb");
#endif
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long n = ftell(f);
    if (n <= 0 || n > CFB_MAXFILE) { fclose(f); return NULL; }
    rewind(f);
    unsigned char *b = (unsigned char *)malloc((size_t)n);
    if (!b) { fclose(f); return NULL; }
    size_t got = fread(b, 1, (size_t)n, f);
    fclose(f);
    if ((long)got != n) { free(b); return NULL; }
    Cfb *c = CfbOpenMem(b, (int)n);
    free(b);
    return c;
}

void CfbClose(Cfb *c)
{
    if (!c) return;
    free(c->buf);
    free(c->fat);
    free(c->minifat);
    free(c->miniBuf);
    free(c->ent);
    free(c);
}

int CfbCount(const Cfb *c)
{
    int n = 0;
    for (int i = 0; i < c->nent; i++) if (c->ent[i].type == 2) n++;
    return n;
}

const wchar_t *CfbName(const Cfb *c, int i)
{
    int k = 0;
    for (int j = 0; j < c->nent; j++)
        if (c->ent[j].type == 2)
        {
            if (k == i) return c->ent[j].name;
            k++;
        }
    return L"";
}

int CfbSize(const Cfb *c, int i)
{
    int k = 0;
    for (int j = 0; j < c->nent; j++)
        if (c->ent[j].type == 2)
        {
            if (k == i) return (int)c->ent[j].size;
            k++;
        }
    return 0;
}

unsigned char *CfbStream(const Cfb *c, int i, int *outLen)
{
    if (outLen) *outLen = 0;
    int k = 0;
    for (int j = 0; j < c->nent; j++)
    {
        if (c->ent[j].type != 2) continue;
        if (k != i) { k++; continue; }
        const CfbEntry *e = &c->ent[j];
        int mini = ((int)e->size < (int)c->cutoff) && c->miniBuf && c->minifat;
        unsigned char *p = ReadChain(c, e->start, e->size, mini ? 1 : 0);
        if (p && outLen) *outLen = (int)e->size;
        return p;
    }
    return NULL;
}

int CfbHas(const Cfb *c, const wchar_t *name)
{
    for (int i = 0; i < c->nent; i++)
        if (c->ent[i].type == 2 && WcsEqI(c->ent[i].name, name)) return 1;
    return 0;
}

unsigned char *CfbStreamByName(const Cfb *c, const wchar_t *name, int *outLen)
{
    if (outLen) *outLen = 0;
    for (int i = 0; i < c->nent; i++)
    {
        if (c->ent[i].type != 2) continue;
        if (!WcsEqI(c->ent[i].name, name)) continue;
        int mini = ((int)c->ent[i].size < (int)c->cutoff) && c->miniBuf && c->minifat;
        unsigned char *p = ReadChain(c, c->ent[i].start, c->ent[i].size, mini ? 1 : 0);
        if (p && outLen) *outLen = (int)c->ent[i].size;
        return p;
    }
    return NULL;
}
