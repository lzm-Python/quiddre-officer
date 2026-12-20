/*
 * cfbw.c — 复合文件二进制格式写入器（纯 C，零第三方库）。
 *
 * 1.5 起 .doc / .xls / .ppt / .wri 都要能存回原格式，四种格式共用这一个容器。
 * 只做「最小但合法」：root 下平铺所有流、右链（right sibling）目录树、
 * 大流走 512 扇区、小于 4096 字节的流走 64 字节迷你扇区。
 *
 * 布局顺序（扇区号从 header 之后算 0）：
 *   大流 → 迷你流本体 → MiniFAT → 目录 → FAT
 * 目录按名字（大小写不敏感）排序后串成一条右链，读侧按有序树能走通。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>
#include "cfbw.h"

#define SECT      512u
#define MINISECT  64u
#define CUTOFF    4096u
#define FREESECT  0xFFFFFFFFu
#define ENDOFCHAIN 0xFFFFFFFEu
#define FATSECT   0xFFFFFFFDu

typedef struct {
    wchar_t name[64];
    unsigned char *data;
    int len;
} WEnt;

struct CfbW {
    WEnt *e;
    int   n, cap;
};

static void *Xalloc(size_t n)
{
    void *p = malloc(n ? n : 1);
    if (p) memset(p, 0, n ? n : 1);
    return p;
}

static void W16(unsigned char *p, unsigned v) { p[0] = (unsigned char)v; p[1] = (unsigned char)(v >> 8); }
static void W32(unsigned char *p, unsigned v)
{
    p[0] = (unsigned char)v; p[1] = (unsigned char)(v >> 8);
    p[2] = (unsigned char)(v >> 16); p[3] = (unsigned char)(v >> 24);
}

CfbW *CfbWNew(void)
{
    CfbW *w = (CfbW *)Xalloc(sizeof(CfbW));
    return w;
}

void CfbWFree(CfbW *w)
{
    if (!w) return;
    for (int i = 0; i < w->n; i++) free(w->e[i].data);
    free(w->e);
    free(w);
}

int CfbWAdd(CfbW *w, const wchar_t *name, const void *data, int len)
{
    if (!w || !name) return 0;
    if (len < 0) return 0;
    if (wcslen(name) > 31) return 0;

    for (int i = 0; i < w->n; i++)
    {
        if (wcscmp(w->e[i].name, name) == 0)
        {
            unsigned char *d = (unsigned char *)Xalloc((size_t)len);
            if (len && !d) return 0;
            if (len) memcpy(d, data, (size_t)len);
            free(w->e[i].data);
            w->e[i].data = d;
            w->e[i].len = len;
            return 1;
        }
    }
    if (w->n == w->cap)
    {
        int nc = w->cap ? w->cap * 2 : 8;
        WEnt *ne = (WEnt *)realloc(w->e, sizeof(WEnt) * (size_t)nc);
        if (!ne) return 0;
        memset(ne + w->cap, 0, sizeof(WEnt) * (size_t)(nc - w->cap));
        w->e = ne;
        w->cap = nc;
    }
    WEnt *t = &w->e[w->n];
    memset(t, 0, sizeof(WEnt));
    wcsncpy(t->name, name, 63);
    t->name[63] = 0;
    t->data = (unsigned char *)Xalloc((size_t)len);
    if (len && !t->data) return 0;
    if (len) memcpy(t->data, data, (size_t)len);
    t->len = len;
    w->n++;
    return 1;
}

/* 目录名字比较：OLE2 规定大小写不敏感 */
static int CmpName(const wchar_t *a, const wchar_t *b)
{
    while (*a && *b)
    {
        wint_t ca = towupper((wint_t)*a), cb = towupper((wint_t)*b);
        if (ca != cb) return ca < cb ? -1 : 1;
        a++; b++;
    }
    if (*a) return 1;
    if (*b) return -1;
    return 0;
}

/* 写一个目录项（128 字节） */
static void PutDir(unsigned char *p, const wchar_t *name, unsigned type,
                   unsigned start, unsigned size, unsigned left, unsigned right, unsigned child)
{
    int nb = (int)wcslen(name) + 1;
    if (nb > 32) nb = 32;
    for (int i = 0; i < nb; i++) W16(p + i * 2, (unsigned)(unsigned short)name[i]);
    W16(p + 64, (unsigned)(nb * 2));          /* 名字字节数（含结束符） */
    p[66] = (unsigned char)type;              /* 1 storage 2 stream 5 root */
    p[67] = 1;                                /* black */
    W32(p + 68, left);
    W32(p + 72, right);
    W32(p + 76, child);
    /* clsid 16 字节、state 4 字节、创建/修改时间 16 字节，全 0 */
    W32(p + 116, start);
    W32(p + 120, size);                       /* size 低 32 位 */
    W32(p + 124, 0);                          /* size 高 32 位 */
}

int CfbWSave(CfbW *w, CFB_PATH path)
{
    if (!w) return 0;
    int n = w->n;

    /* 按名字排序的索引 */
    int *ord = (int *)Xalloc(sizeof(int) * (size_t)(n ? n : 1));
    if (!ord) return 0;
    for (int i = 0; i < n; i++) ord[i] = i;
    for (int i = 1; i < n; i++)
    {
        int k = ord[i], j = i - 1;
        while (j >= 0 && CmpName(w->e[ord[j]].name, w->e[k].name) > 0)
        {
            ord[j + 1] = ord[j];
            j--;
        }
        ord[j + 1] = k;
    }

    /* 分流：小于 4096 的走迷你流 */
    unsigned *start = (unsigned *)Xalloc(sizeof(unsigned) * (size_t)(n ? n : 1));
    unsigned *mstart = (unsigned *)Xalloc(sizeof(unsigned) * (size_t)(n ? n : 1));
    unsigned char *ismini = (unsigned char *)Xalloc((size_t)(n ? n : 1));
    if (!start || !mstart || !ismini) { free(ord); free(start); free(mstart); free(ismini); return 0; }

    long miniTotal = 0;
    int  miniCount = 0;
    for (int i = 0; i < n; i++)
    {
        WEnt *t = &w->e[ord[i]];
        if (t->len > 0 && t->len < (int)CUTOFF)
        {
            ismini[i] = 1;
            mstart[i] = (unsigned)miniCount;
            miniCount += (t->len + (int)MINISECT - 1) / (int)MINISECT;
        }
    }
    miniTotal = (long)miniCount * (long)MINISECT;

    /* 扇区分配 */
    unsigned cur = 0;
    for (int i = 0; i < n; i++)
    {
        WEnt *t = &w->e[ord[i]];
        if (ismini[i] || t->len == 0) { start[i] = ENDOFCHAIN; continue; }
        unsigned need = ((unsigned)t->len + SECT - 1) / SECT;
        start[i] = cur;
        cur += need;
    }
    unsigned miniStreamStart = ENDOFCHAIN;
    unsigned miniStreamSectors = 0;
    if (miniTotal > 0)
    {
        miniStreamStart = cur;
        miniStreamSectors = ((unsigned)miniTotal + SECT - 1) / SECT;
        cur += miniStreamSectors;
    }
    unsigned miniFatStart = ENDOFCHAIN;
    unsigned miniFatSectors = 0;
    if (miniCount > 0)
    {
        miniFatStart = cur;
        miniFatSectors = ((unsigned)miniCount + 127) / 128;
        cur += miniFatSectors;
    }
    int nent = n + 1;                        /* 加上 root */
    unsigned dirStart = cur;
    unsigned dirSectors = ((unsigned)nent + 3) / 4;
    cur += dirSectors;

    unsigned dataSectors = cur;
    unsigned fatSectors = 1;
    while (((dataSectors + fatSectors) + 127) / 128 > fatSectors) fatSectors++;
    unsigned fatStart = cur;

    unsigned totalSectors = dataSectors + fatSectors;
    unsigned fatEntries = fatSectors * 128;
    unsigned *fat = (unsigned *)Xalloc(sizeof(unsigned) * (size_t)fatEntries);
    if (!fat) { free(ord); free(start); free(mstart); free(ismini); return 0; }
    for (unsigned i = 0; i < fatEntries; i++) fat[i] = FREESECT;

    /* 大流链 */
    for (int i = 0; i < n; i++)
    {
        WEnt *t = &w->e[ord[i]];
        if (ismini[i] || t->len == 0) continue;
        unsigned s = start[i], need = ((unsigned)t->len + SECT - 1) / SECT;
        for (unsigned k = 0; k < need; k++)
            fat[s + k] = (k + 1 == need) ? ENDOFCHAIN : (s + k + 1);
    }
    /* 迷你流本体链 */
    for (unsigned k = 0; k < miniStreamSectors; k++)
        fat[miniStreamStart + k] = (k + 1 == miniStreamSectors) ? ENDOFCHAIN : (miniStreamStart + k + 1);
    /* MiniFAT 链 */
    for (unsigned k = 0; k < miniFatSectors; k++)
        fat[miniFatStart + k] = (k + 1 == miniFatSectors) ? ENDOFCHAIN : (miniFatStart + k + 1);
    /* 目录链 */
    for (unsigned k = 0; k < dirSectors; k++)
        fat[dirStart + k] = (k + 1 == dirSectors) ? ENDOFCHAIN : (dirStart + k + 1);
    /* FAT 扇区自己 */
    for (unsigned k = 0; k < fatSectors; k++) fat[fatStart + k] = FATSECT;

    /* 组装文件 */
    long totalLen = (long)SECT + (long)totalSectors * (long)SECT;
    unsigned char *out = (unsigned char *)Xalloc((size_t)totalLen);
    unsigned char *miniBuf = NULL;
    if (!out) { free(ord); free(start); free(mstart); free(ismini); free(fat); return 0; }
    if (miniTotal > 0)
    {
        miniBuf = (unsigned char *)Xalloc((size_t)miniTotal);
        if (!miniBuf) { free(out); free(ord); free(start); free(mstart); free(ismini); free(fat); return 0; }
    }

    /* header */
    static const unsigned char sig[8] = { 0xD0, 0xCF, 0x11, 0xE0, 0xA1, 0xB1, 0x1A, 0xE1 };
    memcpy(out, sig, 8);
    W16(out + 24, 0x003E);          /* minor */
    W16(out + 26, 0x0003);          /* major（512 扇区 / 4096 阈值） */
    W16(out + 28, 0xFFFE);          /* byte order */
    W16(out + 30, 9);               /* sector shift = 512 */
    W16(out + 32, 6);               /* mini sector shift = 64 */
    W32(out + 40, 0);               /* 目录扇区数（v3 必须 0） */
    W32(out + 44, fatSectors);
    W32(out + 48, dirStart);
    W32(out + 52, 0);               /* transaction */
    W32(out + 56, CUTOFF);
    W32(out + 60, miniFatStart);
    W32(out + 64, miniFatSectors);
    W32(out + 68, ENDOFCHAIN);      /* first DIFAT */
    W32(out + 72, 0);               /* DIFAT 扇区数 */
    for (int i = 0; i < 109; i++)
        W32(out + 76 + i * 4, (unsigned)i < fatSectors ? fatStart + (unsigned)i : FREESECT);

    /* 大流数据 */
    for (int i = 0; i < n; i++)
    {
        WEnt *t = &w->e[ord[i]];
        if (ismini[i] || t->len == 0) continue;
        memcpy(out + (long)SECT + (long)start[i] * SECT, t->data, (size_t)t->len);
    }
    /* 迷你流本体 */
    if (miniBuf)
    {
        for (int i = 0; i < n; i++)
        {
            WEnt *t = &w->e[ord[i]];
            if (!ismini[i]) continue;
            memcpy(miniBuf + (size_t)mstart[i] * MINISECT, t->data, (size_t)t->len);
        }
        memcpy(out + (long)SECT + (long)miniStreamStart * SECT, miniBuf, (size_t)miniTotal);
    }
    /* MiniFAT */
    if (miniCount > 0)
    {
        unsigned char *mf = out + (long)SECT + (long)miniFatStart * SECT;
        for (int i = 0; i < n; i++)
        {
            if (!ismini[i]) continue;
            WEnt *t = &w->e[ord[i]];
            unsigned need = ((unsigned)t->len + MINISECT - 1) / MINISECT;
            for (unsigned k = 0; k < need; k++)
                W32(mf + (mstart[i] + k) * 4,
                    (k + 1 == need) ? ENDOFCHAIN : (mstart[i] + k + 1));
        }
    }
    /* 目录 */
    {
        unsigned char *d = out + (long)SECT + (long)dirStart * SECT;
        PutDir(d, L"Root Entry", 5, miniTotal > 0 ? miniStreamStart : ENDOFCHAIN,
               (unsigned)miniTotal, FREESECT, FREESECT, n > 0 ? 1u : FREESECT);
        for (int i = 0; i < n; i++)
        {
            WEnt *t = &w->e[ord[i]];
            PutDir(d + (long)(i + 1) * 128, t->name, 2,
                   ismini[i] ? mstart[i] : start[i],
                   (unsigned)t->len, FREESECT,
                   (i + 1 < n) ? (unsigned)(i + 2) : FREESECT, FREESECT);
        }
    }
    /* FAT */
    {
        unsigned char *f = out + (long)SECT + (long)fatStart * SECT;
        for (unsigned i = 0; i < fatEntries; i++) W32(f + i * 4, fat[i]);
    }

    int ok = 0;
#ifdef _WIN32
    FILE *fp = _wfopen(path, L"wb");
#else
    FILE *fp = fopen(path, "wb");
#endif
    if (fp)
    {
        ok = fwrite(out, 1, (size_t)totalLen, fp) == (size_t)totalLen;
        fclose(fp);
    }

    free(miniBuf);
    free(out);
    free(fat);
    free(ord);
    free(start);
    free(mstart);
    free(ismini);
    return ok;
}
