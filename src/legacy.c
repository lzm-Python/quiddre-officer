/*
 * legacy.c - .prc（PalmDoc / Mobipocket）与 .wri（Windows Write）读取（1.1）
 *
 *   .prc 的读法是确定的：Palm 数据库头 → 记录表 → 记录 0 的 PalmDoc 头
 *   （compression / textLength / recordCount）→ 逐条解压 → 拼成正文。
 *   压缩只有两种：1 存原文，2 是 PalmDoc 的 LZ77 变体。
 *   编码先按 UTF-8 严格试，不通过按 GBK，再不行按 Latin-1。
 *
 *   .wri 只能尽力：Write 3.x 是裸文件，正文从 0x80 起是"字符 + 属性字节"交替；
 *   Win95 之后换成 OLE 复合文档，这里没有 CFB 解析器，只把可见的 UTF-16 / ANSI
 *   文字扫出来。所以 .wri 的提示语写明"尽力解析"。
 *
 * © 2026 Quiddre (LZM). All Rights Reserved.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "legacy.h"

#ifndef CP_UTF8
#define CP_UTF8 65001
#endif
#ifndef CP_GBK
#define CP_GBK 936
#endif

/* ---------- 通用 ---------- */

static unsigned char *ReadFileAll(const wchar_t *path, int *len)
{
    char p8[1024];
    WideCharToMultiByte(CP_UTF8, 0, path, -1, p8, 1023, NULL, NULL);
    FILE *f = fopen(p8, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n <= 0 || n > 256L * 1024 * 1024) { fclose(f); return NULL; }
    unsigned char *b = (unsigned char *)malloc((size_t)n);
    if (!b) { fclose(f); return NULL; }
    int got = (int)fread(b, 1, (size_t)n, f);
    fclose(f);
    if (got <= 0) { free(b); return NULL; }
    *len = got;
    return b;
}

/* UTF-8 严格校验 */
static int IsUtf8(const unsigned char *b, int n)
{
    int i = 0;
    while (i < n)
    {
        unsigned char c = b[i];
        int k = 0;
        if (c < 0x80) k = 0;
        else if ((c & 0xE0) == 0xC0) k = 1;
        else if ((c & 0xF0) == 0xE0) k = 2;
        else if ((c & 0xF8) == 0xF0) k = 3;
        else return 0;
        if (i + k >= n) return 0;
        for (int j = 1; j <= k; j++)
            if ((b[i + j] & 0xC0) != 0x80) return 0;
        i += k + 1;
    }
    return 1;
}

/* 字节 → 宽字符，按编码猜 */
static wchar_t *BytesToW(const unsigned char *b, int n, int *wn)
{
    *wn = 0;
    if (n <= 0) return NULL;
    unsigned cp = IsUtf8(b, n) ? CP_UTF8 : CP_GBK;
    int len = MultiByteToWideChar(cp, 0, (const char *)b, n, NULL, 0);
    if (len <= 0 && cp != CP_UTF8)
    {
        cp = CP_UTF8;
        len = MultiByteToWideChar(cp, 0, (const char *)b, n, NULL, 0);
    }
    if (len <= 0)
    {
        /* Latin-1 兜底 */
        wchar_t *w = (wchar_t *)malloc(sizeof(wchar_t) * (size_t)(n + 1));
        if (!w) return NULL;
        for (int i = 0; i < n; i++) w[i] = (wchar_t)b[i];
        w[n] = 0;
        *wn = n;
        return w;
    }
    wchar_t *w = (wchar_t *)malloc(sizeof(wchar_t) * (size_t)(len + 1));
    if (!w) return NULL;
    MultiByteToWideChar(cp, 0, (const char *)b, n, w, len);
    w[len] = 0;
    *wn = len;
    return w;
}

/* 把一段宽字按 \r\n / \n 切段落进文档 */
static void PutText(QDoc *d, const wchar_t *w, int n)
{
    d->curSize = 12;
    d->curBold = 0;
    d->curUnder = 0;
    int atLine = 1;
    int any = 0;
    for (int i = 0; i < n; i++)
    {
        wchar_t c = w[i];
        if (c == L'\r') continue;
        if (c == L'\n')
        {
            d->pos = d->anchor = QDocTotal(d);
            QDocSplitPara(d);
            atLine = 1;
            any = 1;
            continue;
        }
        if (c == 0) continue;
        if (c == L'\t') c = L' ';
        QDocAppendChar(d, c);
        atLine = 0;
        any = 1;
    }
    (void)any; (void)atLine;
}

/* ================= PRC ================= */

static unsigned Be16(const unsigned char *p) { return ((unsigned)p[0] << 8) | p[1]; }
static unsigned Be32(const unsigned char *p)
{
    return ((unsigned)p[0] << 24) | ((unsigned)p[1] << 16) | ((unsigned)p[2] << 8) | p[3];
}

/* PalmDoc LZ77 解压；返回解出长度，-1 表示格式不对 */
static int PalmDocDecompress(const unsigned char *src, int n, unsigned char *dst, int cap)
{
    int o = 0, i = 0;
    while (i < n && o < cap)
    {
        unsigned c = src[i++];
        if (c == 0) { dst[o++] = 0; }
        else if (c < 9)
        {
            for (unsigned k = 0; k < c && i < n && o < cap; k++) dst[o++] = src[i++];
        }
        else if (c < 0x80) { dst[o++] = (unsigned char)c; }
        else if (c >= 0xC0) { dst[o++] = ' '; dst[o++] = (unsigned char)(c ^ 0x80); }
        else
        {
            if (i >= n) break;
            unsigned c2 = ((c << 8) | src[i++]) & 0xFFFF;
            int dist = (int)((c2 >> 3) & 0x7FF);
            int len = (int)(c2 & 7) + 3;
            if (dist <= 0 || dist > o) return -1;
            for (int k = 0; k < len && o < cap; k++)
            {
                dst[o] = dst[o - dist];
                o++;
            }
        }
    }
    return o;
}

int PrcLoad(QDoc *d, const wchar_t *path)
{
    int n = 0;
    unsigned char *b = ReadFileAll(path, &n);
    if (!b) return 0;
    if (n < 86) { free(b); return 0; }

    int nrec = (int)Be16(b + 76);
    if (nrec < 1 || nrec > 65535) { free(b); return 0; }

    int tblOff = 78;
    if (tblOff + nrec * 8 > n) { free(b); return 0; }

    /* 记录 0 的偏移 */
    unsigned r0 = Be32(b + tblOff);
    if ((int)r0 + 16 > n) { free(b); return 0; }

    unsigned compression = Be16(b + r0);
    unsigned textLen = Be32(b + r0 + 4);
    unsigned recCount = Be16(b + r0 + 8);
    int firstRec = (nrec >= 2) ? 1 : 0;          /* 记录 0 是 PalmDoc 头，正文从记录 1 起 */
    if (recCount == 0 || (int)recCount > nrec - firstRec)
        recCount = (unsigned)(nrec - firstRec);
    if (recCount < 1) recCount = 1;
    if (textLen == 0 || textLen > 64u * 1024 * 1024) textLen = 8u * 1024 * 1024;

    /* 逐条解压拼起来 */
    unsigned char *txt = (unsigned char *)malloc((size_t)textLen + 16);
    if (!txt) { free(b); return 0; }
    int outLen = 0;

    for (int k = firstRec; k < firstRec + (int)recCount && outLen < (int)textLen; k++)
    {
        unsigned off = Be32(b + tblOff + k * 8);
        unsigned off2 = (k + 1 < nrec) ? Be32(b + tblOff + (k + 1) * 8) : (unsigned)n;
        if (k == 0) off += 16;                    /* 单记录形态：头 16 字节之后才是正文 */
        if ((int)off >= n) break;
        if (off2 <= off || (int)off2 > n) off2 = (unsigned)n;
        int rlen = (int)(off2 - off);
        if (rlen <= 0) break;

        if (compression == 1)
        {
            int cp = rlen;
            if (outLen + cp > (int)textLen) cp = (int)textLen - outLen;
            memcpy(txt + outLen, b + off, (size_t)cp);
            outLen += cp;
        }
        else if (compression == 2)
        {
            int got = PalmDocDecompress(b + off, rlen, txt + outLen, (int)textLen - outLen);
            if (got <= 0) break;
            outLen += got;
        }
        else
        {
            /* HUFF/CDIC（17480）暂不支持 */
            free(txt); free(b); return 0;
        }
    }

    if (outLen <= 0) { free(txt); free(b); return 0; }

    int wn = 0;
    wchar_t *w = BytesToW(txt, outLen, &wn);
    free(txt);
    free(b);
    if (!w || wn <= 0) { free(w); return 0; }

    QDocClear(d);
    PutText(d, w, wn);
    free(w);

    while (d->npar > 1 && QDocParaLen(d, d->npar - 1) == 0) d->npar--;
    d->pos = d->anchor = 0;
    return 1;
}

/* ================= WRI ================= */

int WriLoad(QDoc *d, const wchar_t *path)
{
    int n = 0;
    unsigned char *b = ReadFileAll(path, &n);
    if (!b) return 0;

    /* OLE 复合文档：没有 CFB 解析器，只扫可见 ANSI 文字 */
    if (n > 8 && b[0] == 0xD0 && b[1] == 0xCF && b[2] == 0x11 && b[3] == 0xE0)
    {
        unsigned char *acc = (unsigned char *)malloc((size_t)n + 1);
        if (!acc) { free(b); return 0; }
        int an = 0;
        for (int i = 0; i < n; i++)
        {
            unsigned char c = b[i];
            if (c == 0x0D || c == 0x0A) { acc[an++] = '\n'; continue; }
            if (c == 0x09) { acc[an++] = '\t'; continue; }
            if (c >= 0x20 && c != 0x7F) { acc[an++] = c; continue; }
            if (c >= 0x81) { acc[an++] = c; continue; }   /* DBCS 首字节 */
        }
        free(b);
        if (an <= 0) { free(acc); return 0; }
        int wn = 0;
        wchar_t *w = BytesToW(acc, an, &wn);
        free(acc);
        if (!w || wn <= 0) { free(w); return 0; }
        QDocClear(d);
        PutText(d, w, wn);
        free(w);
        while (d->npar > 1 && QDocParaLen(d, d->npar - 1) == 0) d->npar--;
        d->pos = d->anchor = 0;
        return 1;
    }

    /* Write 3.x：0x31 0xBE 开头，正文从 0x80 起，字符与属性字节交替 */
    if (n < 0x82 || b[0] != 0x31 || b[1] != 0xBE) { free(b); return 0; }

    unsigned char *acc = (unsigned char *)malloc((size_t)n + 1);
    if (!acc) { free(b); return 0; }
    int an = 0;

    int i = 0x80;
    while (i < n)
    {
        unsigned char c = b[i];
        if (c == 0x0D) { acc[an++] = '\n'; i += 2; continue; }
        if (c == 0x0A) { i += 2; continue; }
        if (c == 0x00) { i += 2; continue; }
        if (c < 0x20) { i += 2; continue; }

        if (c >= 0x81 && i + 1 < n)
        {
            /* DBCS：两字节字符后面仍跟一个属性字节 */
            acc[an++] = c;
            acc[an++] = b[i + 1];
            i += 3;
            continue;
        }
        acc[an++] = c;
        i += 2;
    }

    free(b);
    if (an <= 0) { free(acc); return 0; }

    int wn = 0;
    wchar_t *w = BytesToW(acc, an, &wn);
    free(acc);
    if (!w || wn <= 0) { free(w); return 0; }

    QDocClear(d);
    PutText(d, w, wn);
    free(w);
    while (d->npar > 1 && QDocParaLen(d, d->npar - 1) == 0) d->npar--;
    d->pos = d->anchor = 0;
    return 1;
}

/* ================= 1.5：写回原格式 ================= */
/*
 * 这两个格式天生只能装纯文字（PalmDoc 只有段落，Write 3.x 只有字符属性位），
 * 所以"存回"的含义是：正文一字不丢，样式降级成最接近的原始能力。
 *   段落之间：\n    表格单元格之间：|
 */

static FILE *OpenOut(const wchar_t *path)
{
    char p8[1024];
    WideCharToMultiByte(CP_UTF8, 0, path, -1, p8, 1023, NULL, NULL);
    return fopen(p8, "wb");
}

/* 拍平成 UTF-8 字节流；返回字节数，*out 由调用方 free */
static int FlatUtf8(const QDoc *d, unsigned char **out)
{
    *out = NULL;
    int cap = 256, n = 0;
    unsigned char *b = (unsigned char *)malloc((size_t)cap);
    if (!b) return 0;
    for (int i = 0; i < d->npar; i++)
    {
        const QPara *p = &d->paras[i];
        const QRun *r;
        int j, k;
        if (i)
        {
            if (n + 1 > cap) { cap *= 2; }
            unsigned char *t = (unsigned char *)realloc(b, (size_t)cap);
            if (!t) { free(b); return 0; }
            b = t;
            b[n++] = '\n';
        }
        for (k = 0; k < p->nrun; k++)
        {
            r = &p->runs[k];
            if (r->kind != 0 || !r->text) continue;
            for (j = 0; j < r->len; j++)
            {
                wchar_t c = r->text[j];
                char mb[8];
                int k2;
                if (c == QIMG_CH) continue;
                if (c == QCELL_CH) c = L'|';
                if (c == L'\r' || c == L'\n') c = L' ';
                k2 = WideCharToMultiByte(CP_UTF8, 0, &c, 1, mb, 8, NULL, NULL);
                if (k2 <= 0) continue;
                while (n + k2 + 1 > cap)
                {
                    cap *= 2;
                    unsigned char *t = (unsigned char *)realloc(b, (size_t)cap);
                    if (!t) { free(b); return 0; }
                    b = t;
                }
                memcpy(b + n, mb, (size_t)k2);
                n += k2;
            }
        }
    }
    *out = b;
    return n;
}

/* PDB 全是大端 */
static void BePut32(unsigned char *p, unsigned v)
{
    p[0] = (unsigned char)(v >> 24); p[1] = (unsigned char)(v >> 16);
    p[2] = (unsigned char)(v >> 8); p[3] = (unsigned char)v;
}
static void BePut16(unsigned char *p, unsigned v)
{
    p[0] = (unsigned char)(v >> 8); p[1] = (unsigned char)v;
}

/* ---- .prc：Palm 数据库头 + 记录表 + PalmDoc 头 + 不压缩正文块 ---- */
int PrcSave(const QDoc *d, const wchar_t *path)
{
    const int RECSIZE = 4096;
    unsigned char *txt = NULL;
    int n = FlatUtf8(d, &txt);
    int nrec, total, r0, r1, cur, i;
    unsigned char *hdr;
    FILE *f;

    if (n <= 0 || !txt) { free(txt); return 0; }
    nrec = (n + RECSIZE - 1) / RECSIZE;
    if (nrec < 1) nrec = 1;
    total = nrec + 1;                     /* 记录 0 = PalmDoc 头 */
    if (total > 32000) { free(txt); return 0; }

    hdr = (unsigned char *)malloc((size_t)(78 + total * 8));
    if (!hdr) { free(txt); return 0; }
    memset(hdr, 0, (size_t)(78 + total * 8));
    memcpy(hdr, "Quiddre Document", 16);
    BePut16(hdr + 34, 1);                       /* version */
    hdr[60] = 'T'; hdr[61] = 'E'; hdr[62] = 'X'; hdr[63] = 't';
    hdr[64] = 'R'; hdr[65] = 'E'; hdr[66] = 'A'; hdr[67] = 'd';
    BePut16(hdr + 76, (unsigned)total);         /* numRecords */

    r0 = 78 + total * 8 + 2;
    r1 = r0 + 16;
    BePut32(hdr + 78, (unsigned)r0);
    cur = r1;
    for (i = 0; i < nrec; i++)
    {
        unsigned char *e = hdr + 78 + (i + 1) * 8;
        int rl = (i == nrec - 1) ? (n - i * RECSIZE) : RECSIZE;
        BePut32(e, (unsigned)cur);
        e[5] = (unsigned char)((i + 1) & 0xFF);
        e[6] = (unsigned char)(((i + 1) >> 8) & 0xFF);
        cur += rl;
    }

    f = OpenOut(path);
    if (!f) { free(hdr); free(txt); return 0; }
    fwrite(hdr, 1, (size_t)(78 + total * 8), f);
    fputc(0, f); fputc(0, f);
    {
        unsigned char pd[16];
        memset(pd, 0, 16);
        BePut16(pd, 1);                               /* compression 1 = store */
        BePut32(pd + 4, (unsigned)n);                 /* textLength */
        BePut16(pd + 8, (unsigned)nrec);              /* recordCount */
        BePut16(pd + 10, 4096);                       /* recordSize */
        fwrite(pd, 1, 16, f);
    }
    for (i = 0; i < nrec; i++)
    {
        int rl = (i == nrec - 1) ? (n - i * RECSIZE) : RECSIZE;
        fwrite(txt + i * RECSIZE, 1, (size_t)rl, f);
    }
    fclose(f);
    free(hdr);
    free(txt);
    return 1;
}

/* ---- .wri：Write 3.x 裸文件，0x80 起"字符 + 属性字节"交替 ---- */
int WriSave(const QDoc *d, const wchar_t *path)
{
    unsigned char *txt = NULL;
    int n = FlatUtf8(d, &txt);
    unsigned char *body;
    int bn = 0, cap;
    FILE *f;
    int i;

    if (n <= 0 || !txt) { free(txt); return 0; }
    cap = n * 4 + 64;
    body = (unsigned char *)malloc((size_t)cap);
    if (!body) { free(txt); return 0; }

    i = 0;
    while (i < n)
    {
        unsigned char c = txt[i];
        if (c == '\n') { body[bn++] = 0x0D; body[bn++] = 0; i++; continue; }
        if (c < 0x80) { body[bn++] = c; body[bn++] = 0; i++; continue; }
        /* UTF-8 多字节：按 GBK 落盘，两字节字符 + 一个属性字节 */
        {
            int k = 1, code = 0;
            if ((c & 0xE0) == 0xC0) { k = 2; code = c & 0x1F; }
            else if ((c & 0xF0) == 0xE0) { k = 3; code = c & 0x0F; }
            else if ((c & 0xF8) == 0xF0) { k = 4; code = c & 0x07; }
            for (int j = 1; j < k && i + j < n; j++) code = (code << 6) | (txt[i + j] & 0x3F);
            i += k;
            {
                wchar_t w = (wchar_t)code;
                char gb[8];
                int g = WideCharToMultiByte(CP_GBK, 0, &w, 1, gb, 8, NULL, NULL);
                if (g == 2) { body[bn++] = (unsigned char)gb[0]; body[bn++] = (unsigned char)gb[1]; body[bn++] = 0; }
                else if (g == 1) { body[bn++] = (unsigned char)gb[0]; body[bn++] = 0; }
                else { body[bn++] = '?'; body[bn++] = 0; }
            }
        }
        if (bn + 8 > cap) break;
    }

    f = OpenOut(path);
    if (!f) { free(body); free(txt); return 0; }
    {
        unsigned char h[0x80];
        memset(h, 0, sizeof(h));
        h[0] = 0x31; h[1] = 0xBE;
        h[4] = (unsigned char)(0x80 + bn); h[5] = (unsigned char)((0x80 + bn) >> 8);
        h[6] = (unsigned char)((0x80 + bn) >> 16); h[7] = (unsigned char)((0x80 + bn) >> 24);
        h[0x10] = 0x01;                        /* 格式版本 3 */
        h[0x18] = 0xA0; h[0x19] = 0x0F;        /* 版心宽 4000 twips 量级 */
        h[0x1E] = 0x01;
        fwrite(h, 1, sizeof(h), f);
    }
    fwrite(body, 1, (size_t)bn, f);
    fclose(f);
    free(body);
    free(txt);
    return 1;
}
