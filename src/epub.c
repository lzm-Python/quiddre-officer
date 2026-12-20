/*
 * epub.c - EPUB 读写（1.1）
 *
 *   读侧不认 CSS、不认排版，只把正文文字按段落顺序抽出来；
 *   写侧把整篇文档做成单章节，配最小 OPF + nav，别的阅读器能开。
 *   XHTML 的标签扫描是简单状态机：块级标签开新段，行内标签只跳过，
 *   script/style 整段丢弃，实体按常见几个解码。
 *
 * © 2026 Quiddre (LZM). All Rights Reserved.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <stdarg.h>

#include "epub.h"
#include "oozip.h"
#include "ooxml.h"

#ifndef CP_UTF8
#define CP_UTF8 65001
#endif

/* ---------- 通用 ---------- */

static char *ZipCopy2(const OOZip *z, const char *name, int *outLen)
{
    int len = 0;
    const char *p = OOZipText(z, name, &len);
    if (p && len > 0)
    {
        char *b = (char *)malloc((size_t)len + 1);
        if (!b) return NULL;
        memcpy(b, p, (size_t)len);
        b[len] = 0;
        if (outLen) *outLen = len;
        return b;
    }
    unsigned char *q = OOZipGet(z, name, &len);
    if (q && len > 0)
    {
        char *b = (char *)malloc((size_t)len + 1);
        if (!b) { free(q); return NULL; }
        memcpy(b, q, (size_t)len);
        b[len] = 0;
        free(q);
        if (outLen) *outLen = len;
        return b;
    }
    free(q);
    if (outLen) *outLen = 0;
    return NULL;
}

static int EndsWithI(const char *s, const char *suf)
{
    size_t a = strlen(s), b = strlen(suf);
    if (a < b) return 0;
    for (size_t i = 0; i < b; i++)
    {
        char x = s[a - b + i], y = suf[i];
        if (x >= 'A' && x <= 'Z') x = (char)(x - 'A' + 'a');
        if (y >= 'A' && y <= 'Z') y = (char)(y - 'A' + 'a');
        if (x != y) return 0;
    }
    return 1;
}

static int CiEq(const char *a, const char *b, int n)
{
    for (int i = 0; i < n; i++)
    {
        char x = a[i], y = b[i];
        if (x >= 'A' && x <= 'Z') x = (char)(x - 'A' + 'a');
        if (y >= 'A' && y <= 'Z') y = (char)(y - 'A' + 'a');
        if (x != y) return 0;
        if (x == 0) return 1;
    }
    return 1;
}

/* XHTML 实体解码：把 &xxx; 转成宽字符 */
static void UnescapeAppend(wchar_t **out, int *n, int *cap, const char *s, int len)
{
    int i = 0;
    while (i < len)
    {
        if (s[i] == '&')
        {
            int j = i + 1;
            while (j < len && j - i < 12 && s[j] != ';') j++;
            if (j < len && s[j] == ';')
            {
                wchar_t ch = 0;
                int ok = 1;
                int sl = j - i - 1;
                const char *e = s + i + 1;
                if (sl == 3 && !strncmp(e, "amp", 3)) ch = L'&';
                else if (sl == 2 && !strncmp(e, "lt", 2)) ch = L'<';
                else if (sl == 2 && !strncmp(e, "gt", 2)) ch = L'>';
                else if (sl == 4 && !strncmp(e, "quot", 4)) ch = L'"';
                else if (sl == 4 && !strncmp(e, "apos", 4)) ch = L'\'';
                else if (sl == 4 && !strncmp(e, "nbsp", 4)) ch = L' ';
                else if (sl == 6 && !strncmp(e, "mdash", 5)) ch = 0x2014;
                else if (sl == 6 && !strncmp(e, "ndash", 5)) ch = 0x2013;
                else if (sl == 7 && !strncmp(e, "hellip", 6)) ch = 0x2026;
                else if (sl > 1 && e[0] == '#')
                {
                    long v = 0;
                    if (e[1] == 'x' || e[1] == 'X')
                    {
                        for (int k = 2; k < sl; k++)
                        {
                            char c = e[k];
                            int d = (c >= '0' && c <= '9') ? c - '0'
                                  : (c >= 'a' && c <= 'f') ? c - 'a' + 10
                                  : (c >= 'A' && c <= 'F') ? c - 'A' + 10 : -1;
                            if (d < 0) { ok = 0; break; }
                            v = v * 16 + d;
                        }
                    }
                    else
                    {
                        for (int k = 1; k < sl; k++)
                        {
                            char c = e[k];
                            if (c < '0' || c > '9') { ok = 0; break; }
                            v = v * 10 + (c - '0');
                        }
                    }
                    ch = ok ? (wchar_t)v : 0;
                }
                else ok = 0;

                if (ok && ch)
                {
                    if (*n + 1 >= *cap)
                    {
                        int nc = *cap ? *cap * 2 : 256;
                        wchar_t *nb = (wchar_t *)realloc(*out, sizeof(wchar_t) * (size_t)nc);
                        if (!nb) return;
                        *out = nb; *cap = nc;
                    }
                    (*out)[(*n)++] = ch;
                }
                i = j + 1;
                continue;
            }
        }
        /* 普通 UTF-8 字符 */
        unsigned char c = (unsigned char)s[i];
        int extra = (c < 0x80) ? 0 : (c >> 5) == 6 ? 1 : (c >> 4) == 14 ? 2 : (c >> 3) == 30 ? 3 : 0;
        int k = 1 + extra;
        if (i + k > len) k = len - i;
        wchar_t w = 0;
        int got = MultiByteToWideChar(CP_UTF8, 0, s + i, k, &w, 1);
        if (got > 0)
        {
            if (*n + 1 >= *cap)
            {
                int nc = *cap ? *cap * 2 : 256;
                wchar_t *nb = (wchar_t *)realloc(*out, sizeof(wchar_t) * (size_t)nc);
                if (!nb) return;
                *out = nb; *cap = nc;
            }
            (*out)[(*n)++] = w;
        }
        i += k;
    }
}

/* ---------- XHTML → 段落 ---------- */

typedef struct {
    QDoc *d;
    int ital, vert;      /* 1.2：当前 <i>/<sup> 状态（电子书正文不做嵌套） */
    int   first;
    int   dirty;
} ECtx;


/* 收尾整理：清段首空白、删尾部空段 */
static void TidyParas(QDoc *d)
{
    for (int i = 0; i < d->npar; i++)
    {
        QPara *pa = &d->paras[i];
        for (int r = 0; r < pa->nrun; r++)
        {
            QRun *rn = &pa->runs[r];
            if (rn->kind != 0 || rn->len <= 0) continue;
            int s = 0;
            while (s < rn->len && (rn->text[s] == L' ' || rn->text[s] == L'\n' ||
                                   rn->text[s] == L'\t' || rn->text[s] == L'\r')) s++;
            if (s > 0)
            {
                memmove(rn->text, rn->text + s, sizeof(wchar_t) * (size_t)(rn->len - s));
                rn->len -= s;
                rn->text[rn->len] = 0;
            }
            if (rn->len > 0) break;
        }
    }
    while (d->npar > 1)
    {
        QPara *lp = &d->paras[d->npar - 1];
        int blank = 1;
        for (int r = 0; r < lp->nrun; r++)
        {
            QRun *rn = &lp->runs[r];
            if (rn->kind != 0 || rn->len > 0) { blank = 0; break; }
        }
        if (!blank) break;
        free(lp->runs);
        d->npar--;
    }
    for (int i2 = 0; i2 < d->npar; i2++)
    {
        int s2 = 0;
        for (int r2 = 0; r2 < d->paras[i2].nrun; r2++) s2 += d->paras[i2].runs[r2].len;
        d->paras[i2].len = s2;
    }
    d->pos = d->anchor = 0;
}

static void EpPara(ECtx *c)
{
    QDoc *d = c->d;
    if (c->first) { c->first = 0; return; }
    if (!c->dirty) return;                            /* 这一轮没进新字就不分 */
    if (d->npar <= 0) return;
    if (QDocParaLen(d, d->npar - 1) <= 0) return;
    c->dirty = 0;
    d->pos = d->anchor = QDocTotal(d);
    QDocSplitPara(d);
}

static void EpText(ECtx *c, const wchar_t *w, int n)
{
    if (n <= 0) return;
    QDoc *d = c->d;
    d->curSize = 12;
    d->curBold = 0;
    d->curUnder = 0;
    d->curItalic = c->ital;      /* 1.2 */
    d->curVert = c->vert;
    for (int i = 0; i < n; i++)
    {
        wchar_t ch = w[i];
        if (ch == L'\r') continue;
        if (ch == L'\n' || ch == L'\t') ch = L' ';
        QDocAppendChar(d, ch);
        c->dirty = 1;
    }
}

/* 抽一章的正文 */
static void EplChapter(ECtx *c, const char *s, int len)
{
    int i = 0;
    int skip = 0;          /* 1 = 在 script/style 里 */
    int inBody = 0;
    wchar_t *buf = NULL;
    int bn = 0, bcap = 0;

    while (i < len)
    {
        if (s[i] == '<')
        {
            int j = i + 1;
            while (j < len && s[j] != '>') j++;
            if (j >= len) break;
            int cl = j - i - 1;
            const char *t = s + i + 1;

            /* 收尾：把已攒下的文字落进去 */
            const char *name = t;
            int nl = 0;
            while (nl < cl && ((t[nl] >= 'a' && t[nl] <= 'z') || (t[nl] >= 'A' && t[nl] <= 'Z') ||
                               (t[nl] >= '0' && t[nl] <= '9') || t[nl] == ':')) nl++;

            int closing = (cl > 0 && t[0] == '/');
            const char *nm = closing ? t + 1 : t;
            int nn = 0;
            while (nn < cl - (closing ? 1 : 0) &&
                   ((nm[nn] >= 'a' && nm[nn] <= 'z') || (nm[nn] >= 'A' && nm[nn] <= 'Z') ||
                    (nm[nn] >= '0' && nm[nn] <= '9') || nm[nn] == ':')) nn++;
            (void)name;

            int isBlock = 0;
            if (nn == 1 && (nm[0] == 'p' || nm[0] == 'P')) isBlock = 1;
            else if (nn == 2 && (CiEq(nm, "h1", 2) || CiEq(nm, "h2", 2) ||
                                 CiEq(nm, "h3", 2) || CiEq(nm, "h4", 2) ||
                                 CiEq(nm, "h5", 2) || CiEq(nm, "h6", 2) ||
                                 CiEq(nm, "li", 2) || CiEq(nm, "tr", 2) ||
                                 CiEq(nm, "td", 2) || CiEq(nm, "th", 2))) isBlock = 1;
            else if (nn == 3 && CiEq(nm, "div", 3)) isBlock = 1;
            else if (nn == 4 && (CiEq(nm, "body", 4) || CiEq(nm, "html", 4))) isBlock = 1;
            else if (nn == 2 && CiEq(nm, "br", 2)) isBlock = 2;

            /* 1.2：斜体与上下标：切换格式前先把缓冲区吐出去 */
            if (nn == 1 && (nm[0] == 'i' || nm[0] == 'I'))
            {
                if (inBody && bn > 0) { EpText(c, buf, bn); bn = 0; }
                c->ital = closing ? 0 : 1;
                i = j + 1;
                continue;
            }
            if (nn == 2 && CiEq(nm, "em", 2))
            {
                if (inBody && bn > 0) { EpText(c, buf, bn); bn = 0; }
                c->ital = closing ? 0 : 1;
                i = j + 1;
                continue;
            }
            if (nn == 3 && CiEq(nm, "sup", 3))
            {
                if (inBody && bn > 0) { EpText(c, buf, bn); bn = 0; }
                c->vert = closing ? 0 : 1;
                i = j + 1;
                continue;
            }
            if (nn == 3 && CiEq(nm, "sub", 3))
            {
                if (inBody && bn > 0) { EpText(c, buf, bn); bn = 0; }
                c->vert = closing ? 0 : -1;
                i = j + 1;
                continue;
            }

            if (!closing && nn == 6 && CiEq(nm, "script", 6)) skip = 1;
            else if (!closing && nn == 5 && CiEq(nm, "style", 5)) skip = 1;
            else if (closing && nn == 6 && CiEq(nm, "script", 6)) skip = 0;
            else if (closing && nn == 5 && CiEq(nm, "style", 5)) skip = 0;
            else if (!closing && nn == 4 && CiEq(nm, "body", 4)) { inBody = 1; bn = 0; }
            else if (closing && nn == 4 && CiEq(nm, "body", 4)) { if (bn > 0) { EpText(c, buf, bn); } bn = 0; }

            if (inBody && !skip)
            {
                if (isBlock)
                {
                    int end = bn;
                    while (end > 0 && (buf[end - 1] == L' ' || buf[end - 1] == L'\n' || buf[end - 1] == L'\t')) end--;
                    if (end > 0) EpText(c, buf, end);
                    bn = 0;
                    EpPara(c);   /* 段里已有内容就断开 */
                }
                else if (bn > 0)
                {
                    EpText(c, buf, bn);
                    bn = 0;
                }
            }
            i = j + 1;
            continue;
        }

        /* 文本段 */
        int j = i;
        while (j < len && s[j] != '<') j++;
        if (!skip && inBody)
        {
            UnescapeAppend(&buf, &bn, &bcap, s + i, j - i);
        }
        i = j;
    }

    if (bn > 0) EpText(c, buf, bn);
    free(buf);
}

/* 从 OPF 里按 spine 顺序取 href；失败返回 0 */
static int EplSpine(const OOZip *z, const char *opfPath, char hrefs[][256], int maxHref)
{
    int len = 0;
    char *opf = ZipCopy2(z, opfPath, &len);
    if (!opf || len <= 0) { free(opf); return 0; }

    int n = 0;
    const char *p = opf, *end = opf + len;

    /* manifest：id → href */
    typedef struct { char id[64]; char href[256]; } Item;
    Item items[512];
    int ni = 0;

    while (p < end && ni < 512)
    {
        const char *it = strstr(p, "<item ");
        if (!it || it >= end) break;
        const char *te = memchr(it, '>', (size_t)(end - it));
        if (!te) break;
        /* 取 id 与 href */
        char id[64] = { 0 }, href[256] = { 0 };
        const char *q = it;
        while (q < te)
        {
            if (!strncmp(q, "id=\"", 4))
            {
                q += 4;
                int k = 0;
                while (q < te && *q != '"' && k < 63) id[k++] = *q++;
                id[k] = 0;
            }
            else if (!strncmp(q, "href=\"", 6))
            {
                q += 6;
                int k = 0;
                while (q < te && *q != '"' && k < 255) href[k++] = *q++;
                href[k] = 0;
            }
            else q++;
        }
        if (id[0] && href[0])
        {
            snprintf(items[ni].id, sizeof(items[ni].id), "%s", id);
            snprintf(items[ni].href, sizeof(items[ni].href), "%s", href);
            ni++;
        }
        p = te + 1;
    }

    /* spine：idref 顺序 */
    const char *sp = strstr(opf, "<spine");
    if (!sp) { free(opf); return 0; }
    const char *spe = strstr(sp, "</spine>");
    if (!spe) spe = end;

    const char *q = sp;
    while (q < spe && n < maxHref)
    {
        const char *ir = strstr(q, "idref=\"");
        if (!ir || ir >= spe) break;
        ir += 7;
        char id[64] = { 0 };
        int k = 0;
        while (ir < spe && *ir != '"' && k < 63) id[k++] = *ir++;
        id[k] = 0;
        for (int i = 0; i < ni; i++)
        {
            if (strcmp(items[i].id, id) == 0)
            {
                /* OPF 所在目录 + href */
                char dir[256] = { 0 };
                const char *slash = strrchr(opfPath, '/');
                if (slash)
                {
                    int dl = (int)(slash - opfPath) + 1;
                    if (dl > 250) dl = 250;
                    memcpy(dir, opfPath, (size_t)dl);
                    dir[dl] = 0;
                }
                snprintf(hrefs[n], 256, "%s%s", dir, items[i].href);
                n++;
                break;
            }
        }
        q = ir;
    }

    free(opf);
    return n;
}

int EpubLoad(QDoc *d, const wchar_t *path)
{
    char p8[1024];
    WideCharToMultiByte(CP_UTF8, 0, path, -1, p8, 1023, NULL, NULL);

    OOZip z;
    if (!OOZipRead(&z, p8)) return 0;

    /* container.xml → OPF 路径 */
    char opfPath[256] = { 0 };
    int clen = 0;
    char *cont = ZipCopy2(&z, "META-INF/container.xml", &clen);
    if (cont)
    {
        const char *f = strstr(cont, "full-path=\"");
        if (f)
        {
            f += 11;
            int k = 0;
            while (*f && *f != '"' && k < 255) opfPath[k++] = *f++;
            opfPath[k] = 0;
        }
        free(cont);
    }

    char hrefs[256][256];
    int nh = 0;
    if (opfPath[0]) nh = EplSpine(&z, opfPath, hrefs, 256);

    QDocClear(d);
    ECtx c;
    memset(&c, 0, sizeof(c));
    c.d = d;
    c.dirty = 0;
    c.first = 1;

    int got = 0;
    for (int i = 0; i < nh; i++)
    {
        int len = 0;
        char *x = ZipCopy2(&z, hrefs[i], &len);
        if (!x || len <= 0) { free(x); continue; }
        EplChapter(&c, x, len);
        free(x);
        got++;
    }

    /* 没有 OPF 就退化成扫所有 html/xhtml */
    if (got == 0)
    {
        for (int i = 0; i < z.n; i++)
        {
            const char *nm = z.e[i].name;
            if (!nm) continue;
            if (!EndsWithI(nm, ".xhtml") && !EndsWithI(nm, ".html") && !EndsWithI(nm, ".htm")) continue;
            int len = 0;
            char *x = ZipCopy2(&z, nm, &len);
            if (!x || len <= 0) { free(x); continue; }
            EplChapter(&c, x, len);
            free(x);
            got++;
        }
    }

    OOZipFree(&z);
    TidyParas(d);
    return got > 0;
}

/* ---------- 写 ---------- */

typedef struct { char *b; int len, cap; } WBuf;

static void WB(WBuf *x, const char *s, int n)
{
    if (n <= 0) return;
    if (x->len + n + 1 > x->cap)
    {
        int nc = x->cap ? x->cap : 4096;
        while (nc < x->len + n + 1) nc *= 2;
        char *nb = (char *)realloc(x->b, (size_t)nc);
        if (!nb) return;
        x->b = nb; x->cap = nc;
    }
    memcpy(x->b + x->len, s, (size_t)n);
    x->len += n;
    x->b[x->len] = 0;
}

static void WBs(WBuf *x, const char *s) { WB(x, s, (int)strlen(s)); }

static void WBw(WBuf *x, const wchar_t *w, int n)
{
    for (int i = 0; i < n; i++)
    {
        wchar_t ch = w[i];
        if (ch == L'&') { WBs(x, "&amp;"); continue; }
        if (ch == L'<') { WBs(x, "&lt;"); continue; }
        if (ch == L'>') { WBs(x, "&gt;"); continue; }
        if (ch == L'"') { WBs(x, "&quot;"); continue; }
        char u8[8];
        int k = WideCharToMultiByte(CP_UTF8, 0, &ch, 1, u8, 8, NULL, NULL);
        if (k > 0) WB(x, u8, k);
    }
}

int EpubSave(const QDoc *d, const wchar_t *path)
{
    char p8[1024];
    WideCharToMultiByte(CP_UTF8, 0, path, -1, p8, 1023, NULL, NULL);

    WBuf ch;
    memset(&ch, 0, sizeof(ch));
    WBs(&ch, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n");
    WBs(&ch, "<!DOCTYPE html>\n<html xmlns=\"http://www.w3.org/1999/xhtml\">\n<head>"
             "<meta charset=\"utf-8\"/><title>Quiddre Officer</title></head>\n<body>\n");

    for (int i = 0; i < d->npar; i++)
    {
        const QPara *p = &d->paras[i];
        if (p->inTable) continue;
        WBs(&ch, "<p>");
        for (int r = 0; r < p->nrun; r++)
        {
            const QRun *rn = &p->runs[r];
            if (rn->kind != 0 || rn->len <= 0) continue;
            int strong = rn->bold, em = 0;
            (void)em;
            if (strong) WBs(&ch, "<strong>");
            if (rn->under) WBs(&ch, "<u>");
            WBw(&ch, rn->text, rn->len);
            if (rn->under) WBs(&ch, "</u>");
            if (strong) WBs(&ch, "</strong>");
        }
        WBs(&ch, "</p>\n");
    }
    WBs(&ch, "</body>\n</html>\n");

    WBuf opf;
    memset(&opf, 0, sizeof(opf));
    WBs(&opf, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n");
    WBs(&opf, "<package xmlns=\"http://www.idpf.org/2007/opf\" version=\"3.0\" unique-identifier=\"id\">\n");
    WBs(&opf, "<metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\">"
              "<dc:identifier id=\"id\">urn:uuid:quiddre-officer</dc:identifier>"
              "<dc:title>Quiddre Officer 文档</dc:title><dc:language>zh-CN</dc:language></metadata>\n");
    WBs(&opf, "<manifest><item id=\"c1\" href=\"chapter1.xhtml\" media-type=\"application/xhtml+xml\"/>"
              "<item id=\"nav\" href=\"nav.xhtml\" media-type=\"application/xhtml+xml\" properties=\"nav\"/>"
              "</manifest>\n");
    WBs(&opf, "<spine><itemref idref=\"c1\"/></spine>\n</package>\n");

    WBuf nav;
    memset(&nav, 0, sizeof(nav));
    WBs(&nav, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
              "<html xmlns=\"http://www.w3.org/1999/xhtml\" xmlns:epub=\"http://www.idpf.org/2007/ops\">\n"
              "<head><title>目录</title></head><body>\n<nav epub:type=\"toc\"><ol>"
              "<li><a href=\"chapter1.xhtml\">正文</a></li></ol></nav>\n</body></html>\n");

    WBuf cont;
    memset(&cont, 0, sizeof(cont));
    WBs(&cont, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
               "<container version=\"1.0\" xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\">\n"
               "<rootfiles><rootfile full-path=\"OEBPS/content.opf\" media-type=\"application/oebps-package+xml\"/>"
               "</rootfiles></container>\n");

    OOZip z;
    memset(&z, 0, sizeof(z));
    z.own = 1;
    const char *mime = "application/epub+zip";
    OOZipSet(&z, "mimetype", mime, (int)strlen(mime));
    OOZipSet(&z, "META-INF/container.xml", cont.b, cont.len);
    OOZipSet(&z, "OEBPS/content.opf", opf.b, opf.len);
    OOZipSet(&z, "OEBPS/nav.xhtml", nav.b, nav.len);
    OOZipSet(&z, "OEBPS/chapter1.xhtml", ch.b, ch.len);
    int ok = OOZipWrite(&z, p8);
    OOZipFree(&z);

    free(ch.b); free(opf.b); free(nav.b); free(cont.b);
    return ok;
}
