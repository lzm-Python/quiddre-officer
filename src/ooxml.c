/*
 * ooxml.c - 三个 OOXML 写手共用的字符串/编码工具
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

#include "ooxml.h"

void SXInit(SX *b) { memset(b, 0, sizeof(*b)); }
void SXFree(SX *b) { free(b->p); memset(b, 0, sizeof(*b)); }

static int SXNeed(SX *b, int add)
{
    if (b->n + add + 1 <= b->cap) return 1;
    int nc = b->cap ? b->cap : 4096;
    while (nc < b->n + add + 1) nc *= 2;
    char *np = (char *)realloc(b->p, (size_t)nc);
    if (!np) return 0;
    b->p = np;
    b->cap = nc;
    return 1;
}

void SXs(SX *b, const char *s)
{
    int n = (int)strlen(s);
    if (!SXNeed(b, n)) return;
    memcpy(b->p + b->n, s, (size_t)n);
    b->n += n;
    b->p[b->n] = 0;
}

void SXf(SX *b, const char *fmt, ...)
{
    char tmp[2048];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    if (n <= 0) return;
    if (n >= (int)sizeof(tmp)) n = (int)sizeof(tmp) - 1;
    if (!SXNeed(b, n)) return;
    memcpy(b->p + b->n, tmp, (size_t)n);
    b->n += n;
    b->p[b->n] = 0;
}

/* ---------------- wchar → UTF-8 ---------------- */

static void PutU8(SX *b, unsigned cp)
{
    char t[4];
    int n;
    if (cp < 0x80) { t[0] = (char)cp; n = 1; }
    else if (cp < 0x800)
    {
        t[0] = (char)(0xC0 | (cp >> 6));
        t[1] = (char)(0x80 | (cp & 0x3F));
        n = 2;
    }
    else if (cp < 0x10000)
    {
        t[0] = (char)(0xE0 | (cp >> 12));
        t[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        t[2] = (char)(0x80 | (cp & 0x3F));
        n = 3;
    }
    else
    {
        t[0] = (char)(0xF0 | (cp >> 18));
        t[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
        t[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
        t[3] = (char)(0x80 | (cp & 0x3F));
        n = 4;
    }
    if (!SXNeed(b, n)) return;
    memcpy(b->p + b->n, t, (size_t)n);
    b->n += n;
    b->p[b->n] = 0;
}

void SXw(SX *b, const wchar_t *s)
{
    if (!s) return;
    for (const wchar_t *p = s; *p; p++)
    {
        unsigned cp = (unsigned)*p;
#ifdef _WIN32
        if (cp >= 0xD800 && cp <= 0xDBFF && p[1] >= 0xDC00 && p[1] <= 0xDFFF)
        {
            unsigned lo = (unsigned)p[1];
            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
            p++;
        }
#endif
        PutU8(b, cp);
    }
}

void SXwEsc(SX *b, const wchar_t *s, int n)
{
    if (!s) return;
    int i = 0;
    for (const wchar_t *p = s; *p; p++, i++)
    {
        if (n >= 0 && i >= n) break;
        unsigned cp = (unsigned)*p;
        if (cp == '<') { SXs(b, "&lt;"); continue; }
        if (cp == '>') { SXs(b, "&gt;"); continue; }
        if (cp == '&') { SXs(b, "&amp;"); continue; }
        if (cp == '"') { SXs(b, "&quot;"); continue; }
        if (cp == '\'') { SXs(b, "&apos;"); continue; }
        if (cp == '\r') continue;
        if (cp == '\n') { SXs(b, "<w:br/>"); continue; }
        if (cp == QCELL_CH) continue;
        if (cp == QIMG_CH) continue;
#ifdef _WIN32
        if (cp >= 0xD800 && cp <= 0xDBFF && p[1] >= 0xDC00 && p[1] <= 0xDFFF)
        {
            unsigned lo = (unsigned)p[1];
            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
            p++;
            i++;
        }
#endif
        if (cp < 0x20 && cp != 0x09) continue;
        PutU8(b, cp);
    }
}

/* 通用 XML 转义版本（xlsx / pptx 用）：换行写成字符引用，不留标签 */
void SXwEscX(SX *b, const wchar_t *s, int n)
{
    if (!s) return;
    int i = 0;
    for (const wchar_t *p = s; *p; p++, i++)
    {
        if (n >= 0 && i >= n) break;
        unsigned cp = (unsigned)*p;
        if (cp == '<') { SXs(b, "&lt;"); continue; }
        if (cp == '>') { SXs(b, "&gt;"); continue; }
        if (cp == '&') { SXs(b, "&amp;"); continue; }
        if (cp == '"') { SXs(b, "&quot;"); continue; }
        if (cp == '\'') { SXs(b, "&apos;"); continue; }
        if (cp == '\r') continue;
        if (cp == '\n') { SXs(b, "&#10;"); continue; }
        if (cp == QCELL_CH || cp == QIMG_CH) continue;
#ifdef _WIN32
        if (cp >= 0xD800 && cp <= 0xDBFF && p[1] >= 0xDC00 && p[1] <= 0xDFFF)
        {
            unsigned lo = (unsigned)p[1];
            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
            p++;
            i++;
        }
#endif
        if (cp < 0x20 && cp != 0x09) continue;
        PutU8(b, cp);
    }
}

/* ---------------- 图片类型 ---------------- */
int OOImgExt(const unsigned char *p, int n)
{
    if (!p || n < 8) return -1;
    static const unsigned char png[8] = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A };
    if (memcmp(p, png, 8) == 0) return 0;
    if (p[0] == 0xFF && p[1] == 0xD8) return 1;
    if (memcmp(p, "GIF8", 4) == 0) return 2;
    if (p[0] == 'B' && p[1] == 'M') return 3;
    if ((p[0] == 'I' && p[1] == 'I' && p[2] == 0x2A) || (p[0] == 'M' && p[1] == 'M' && p[2] == 0)) return 4;
    return -1;
}

const char *OOImgMime(int k)
{
    switch (k)
    {
    case 0: return "image/png";
    case 1: return "image/jpeg";
    case 2: return "image/gif";
    case 3: return "image/bmp";
    case 4: return "image/tiff";
    default: return "image/png";
    }
}

const char *OOImgSuffix(int k)
{
    switch (k)
    {
    case 0: return "png";
    case 1: return "jpeg";
    case 2: return "gif";
    case 3: return "bmp";
    case 4: return "tiff";
    default: return "png";
    }
}
