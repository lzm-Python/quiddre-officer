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
    if (n < 0x100 || b[0] != 0x31 || b[1] != 0xBE) { free(b); return 0; }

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
