/*
 * html.c - HTML 读写（Quiddre Officer 0.9.9）
 *
 *   写：模型 → 单个 .html（CSS 内嵌、图片 base64 内嵌），浏览器 / 公众号 / 邮件里是同一副样子。
 *   读：HTML → 模型。跳过 head / script / style / 注释，认块级 p div br hr h1-h6 ul ol li
 *       blockquote pre table tr td th，内联 b strong i em u ins span(style) img。
 *   导入不追求还原网页，追求文字与结构不丢：对齐、字号、加粗、下划线、列表、
 *   表格（含 colspan / rowspan）、图片都进模型，装饰性东西直接丢。
 */
#ifndef CP_936
#define CP_936 936
#endif

#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <wchar.h>
#include "qdoc.h"
#include "html.h"

/* ================= 输出缓冲 ================= */

typedef struct { char *p; int n, cap; } HB;

static void HBInit(HB *b) { b->p = NULL; b->n = 0; b->cap = 0; }
static void HBFree(HB *b) { free(b->p); b->p = NULL; b->n = b->cap = 0; }

static void HBNeed(HB *b, int extra)
{
    if (b->p && b->n + extra + 1 <= b->cap) return;
    int nc = b->cap ? b->cap : 8192;
    while (nc < b->n + extra + 1) nc *= 2;
    char *np = (char *)realloc(b->p, (size_t)nc);
    if (!np) return;
    b->p = np;
    b->cap = nc;
}

static void HBs(HB *b, const char *s)
{
    int l = (int)strlen(s);
    HBNeed(b, l);
    if (!b->p) return;
    memcpy(b->p + b->n, s, (size_t)l);
    b->n += l;
    b->p[b->n] = 0;
}

static void HBf(HB *b, const char *fmt, ...)
{
    char tmp[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(tmp, sizeof(tmp) - 1, fmt, ap);
    tmp[sizeof(tmp) - 1] = 0;
    va_end(ap);
    HBs(b, tmp);
}

static void HBw(HB *b, const wchar_t *s, int n)
{
    if (n <= 0) return;
    int len = WideCharToMultiByte(CP_UTF8, 0, s, n, NULL, 0, NULL, NULL);
    if (len <= 0) return;
    HBNeed(b, len);
    if (!b->p) return;
    WideCharToMultiByte(CP_UTF8, 0, s, n, b->p + b->n, len, NULL, NULL);
    b->n += len;
    b->p[b->n] = 0;
}

static void HBe(HB *b, const wchar_t *s, int n)
{
    for (int i = 0; i < n; i++)
    {
        wchar_t c = s[i];
        if (c == QCELL_CH) { HBs(b, " | "); continue; }
        if (c == QIMG_CH) continue;
        if (c == L'&') HBs(b, "&amp;");
        else if (c == L'<') HBs(b, "&lt;");
        else if (c == L'>') HBs(b, "&gt;");
        else if (c == L'"') HBs(b, "&quot;");
        else if (c == L'\t') HBs(b, "    ");
        else if (c == L'\n') HBs(b, "<br>");
        else HBw(b, &c, 1);
    }
}

static const char *B64T = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static void HBb64(HB *b, const unsigned char *p, int n)
{
    int i = 0;
    while (i + 2 < n)
    {
        unsigned v = ((unsigned)p[i] << 16) | ((unsigned)p[i + 1] << 8) | p[i + 2];
        char q[5];
        q[0] = B64T[(v >> 18) & 63];
        q[1] = B64T[(v >> 12) & 63];
        q[2] = B64T[(v >> 6) & 63];
        q[3] = B64T[v & 63];
        q[4] = 0;
        HBs(b, q);
        i += 3;
    }
    if (i < n)
    {
        unsigned v = (unsigned)p[i] << 16;
        int rem = n - i;
        if (rem == 2) v |= (unsigned)p[i + 1] << 8;
        char q[5];
        q[0] = B64T[(v >> 18) & 63];
        q[1] = B64T[(v >> 12) & 63];
        q[2] = rem == 2 ? B64T[(v >> 6) & 63] : '=';
        q[3] = '=';
        q[4] = 0;
        HBs(b, q);
    }
}

static const char *ImgMime(const unsigned char *p, int n)
{
    if (n > 8 && p[0] == 0x89 && p[1] == 'P' && p[2] == 'N' && p[3] == 'G') return "image/png";
    if (n > 3 && p[0] == 0xFF && p[1] == 0xD8) return "image/jpeg";
    if (n > 6 && p[0] == 'G' && p[1] == 'I' && p[2] == 'F') return "image/gif";
    if (n > 2 && p[0] == 'B' && p[1] == 'M') return "image/bmp";
    return "image/png";
}

/* ================= 文件读写 ================= */

static int Utf8Strict(const unsigned char *b, int n)
{
    int i = 0;
    while (i < n)
    {
        unsigned c = b[i];
        if (c < 0x80) { i++; continue; }
        int need;
        if ((c & 0xE0) == 0xC0) need = 1;
        else if ((c & 0xF0) == 0xE0) need = 2;
        else if ((c & 0xF8) == 0xF0) need = 3;
        else return 0;
        if (i + need >= n) return 0;
        for (int k = 1; k <= need; k++)
            if ((b[i + k] & 0xC0) != 0x80) return 0;
        i += need + 1;
    }
    return 1;
}

static wchar_t *ReadAllW(const wchar_t *path, int *outN)
{
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    DWORD sz = GetFileSize(h, NULL);
    if (sz == 0 || sz > 64u * 1024u * 1024u) { CloseHandle(h); return NULL; }

    unsigned char *b = (unsigned char *)malloc(sz);
    if (!b) { CloseHandle(h); return NULL; }
    DWORD got = 0;
    BOOL ok = ReadFile(h, b, sz, &got, NULL);
    CloseHandle(h);
    if (!ok || got != sz) { free(b); return NULL; }

    wchar_t *w = NULL;
    int n = 0;

    if (got >= 2 && b[0] == 0xFF && b[1] == 0xFE)
    {
        n = (int)(got - 2) / 2;
        w = (wchar_t *)malloc(((size_t)n + 1) * sizeof(wchar_t));
        if (w) memcpy(w, b + 2, (size_t)n * sizeof(wchar_t));
    }
    else if (got >= 2 && b[0] == 0xFE && b[1] == 0xFF)
    {
        n = (int)(got - 2) / 2;
        w = (wchar_t *)malloc(((size_t)n + 1) * sizeof(wchar_t));
        if (w)
            for (int i = 0; i < n; i++)
                w[i] = (wchar_t)(((unsigned)b[2 + i * 2] << 8) | b[3 + i * 2]);
    }
    else
    {
        int off = (got >= 3 && b[0] == 0xEF && b[1] == 0xBB && b[2] == 0xBF) ? 3 : 0;
        const unsigned char *p = b + off;
        int pn = (int)got - off;
        unsigned cp = Utf8Strict(p, pn) ? CP_UTF8 : CP_936;
        int len = MultiByteToWideChar(cp, 0, (const char *)p, pn, NULL, 0);
        if (len > 0)
        {
            w = (wchar_t *)malloc(((size_t)len + 1) * sizeof(wchar_t));
            if (w) MultiByteToWideChar(cp, 0, (const char *)p, pn, w, len);
            n = len;
        }
    }

    free(b);
    if (!w) return NULL;
    if (n < 0) n = 0;
    w[n] = 0;
    *outN = n;
    return w;
}

static int WriteAllU8(const wchar_t *path, const char *s, int n)
{
    HANDLE h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    DWORD w = 0;
    BOOL ok = WriteFile(h, s, (DWORD)n, &w, NULL);
    CloseHandle(h);
    return (ok && (int)w == n) ? 1 : 0;
}

/* ================= 写 HTML ================= */

static void CSS(HB *b)
{
    HBs(b,
        "<!DOCTYPE html>\n<html lang=\"zh-CN\">\n<head>\n<meta charset=\"utf-8\">\n"
        "<meta name=\"generator\" content=\"Quiddre Officer 0.9.9\">\n<title>Quiddre Officer</title>\n<style>\n"
        "html,body{margin:0;padding:0;background:#f2f0eb}\n"
        ".page{box-sizing:border-box;width:794px;margin:0 auto;padding:96px;background:#fff;"
        "box-shadow:0 0 0 1px #ddd}\n"
        "body{font-family:\"Microsoft YaHei\",\"PingFang SC\",\"Noto Sans CJK SC\",sans-serif;"
        "font-size:12pt;color:#1a1a1a}\n"
        "p{margin:0}\n"
        ".qhdr{text-align:center;font-size:9pt;color:#666;border-bottom:1px solid #ddd;"
        "padding-bottom:6pt;margin-bottom:14pt}\n"
        ".qftr{text-align:center;font-size:9pt;color:#666;border-top:1px solid #ddd;"
        "padding-top:6pt;margin-top:14pt}\n"
        "table{border-collapse:collapse;margin:6pt 0;width:100%}\n"
        "td,th{border:1px solid #999;padding:3pt 6pt;vertical-align:top;font-size:11pt}\n"
        "th{background:#f6f6f4;font-weight:bold}\n"
        "ul,ol{margin:4pt 0;padding-left:26pt}\n"
        "li{margin:2pt 0}\n"
        "blockquote{margin:6pt 0;padding:2pt 0 2pt 12pt;border-left:3px solid #ccc;color:#555}\n"
        "img{max-width:100%;height:auto}\n"
        ".cellimg{max-width:96px}\n"
        "</style>\n</head>\n<body>\n<div class=\"page\">\n");
}

static void ParaStyle(HB *b, const QPara *p)
{
    HBs(b, "<p style=\"");
    if (p->align == 1) HBs(b, "text-align:center;");
    else if (p->align == 2) HBs(b, "text-align:right;");
    if (p->indent && p->list == 0) HBs(b, "text-indent:2em;");
    if (p->line == 1) HBs(b, "line-height:1.5;");
    else if (p->line == 2) HBs(b, "line-height:2;");
    else HBs(b, "line-height:1.45;");
    HBf(b, "margin:%dpt 0 %dpt 0", p->sb, p->sa);
    HBs(b, "\">");
}

static void RunHTML(HB *b, const QRun *r)
{
    if (r->kind == 1)
    {
        if (r->img && r->imglen > 0)
        {
            HBf(b, "<img src=\"data:%s;base64,", ImgMime(r->img, r->imglen));
            HBb64(b, r->img, r->imglen);
            HBs(b, "\"");
            if (r->imgW > 0) HBf(b, " width=\"%d\"", r->imgW);
            if (r->imgH > 0) HBf(b, " height=\"%d\"", r->imgH);
            HBs(b, " alt=\"\">");
        }
        return;
    }
    if (r->len <= 0) return;

    int styled = (r->size != 12) || r->bold || r->under || r->italic || r->vert || r->face || r->color;
    if (!styled) { HBe(b, r->text, r->len); return; }

    HBs(b, "<span style=\"");
    if (r->size != 12) HBf(b, "font-size:%dpt;", r->size);
    if (r->bold) HBs(b, "font-weight:bold;");
    if (r->italic) HBs(b, "font-style:italic;");
    if (r->under) HBs(b, "text-decoration:underline;");
    if (r->color) HBf(b, "color:#%06X;", r->color);
    if (r->face) HBf(b, "font-family:'%s';", QDocFaceName(r->face));
    if (r->vert == 1) HBs(b, "vertical-align:super;");
    else if (r->vert == -1) HBs(b, "vertical-align:sub;");
    HBs(b, "\">");
    HBe(b, r->text, r->len);
    HBs(b, "</span>");
}

int HtmlSave(const QDoc *d, const wchar_t *path)
{
    HB b;
    HBInit(&b);
    CSS(&b);

    if (d->header[0]) { HBs(&b, "<div class=\"qhdr\">"); HBe(&b, d->header, (int)wcslen(d->header)); HBs(&b, "</div>\n"); }

    int openList = 0;
    for (int i = 0; i < d->npar; i++)
    {
        const QPara *p = &d->paras[i];
        if (p->inTable) continue;

        if (p->list != openList)
        {
            if (openList == 1) HBs(&b, "</ul>\n");
            else if (openList == 2) HBs(&b, "</ol>\n");
            if (p->list == 1) HBs(&b, "<ul>\n");
            else if (p->list == 2) HBs(&b, "<ol>\n");
            openList = p->list;
        }

        if (openList) HBs(&b, "<li>");
        else ParaStyle(&b, p);

        int nimg = 0, ntext = 0;
        for (int j = 0; j < p->nrun; j++)
        {
            if (p->runs[j].kind == 1) nimg++;
            else ntext += p->runs[j].len;
        }
        if (ntext == 0 && nimg == 0) HBs(&b, "<br>");

        for (int j = 0; j < p->nrun; j++) RunHTML(&b, &p->runs[j]);

        HBs(&b, openList ? "</li>\n" : "</p>\n");
    }
    if (openList == 1) HBs(&b, "</ul>\n");
    else if (openList == 2) HBs(&b, "</ol>\n");

    for (int t = 0; t < d->ntbl; t++)
    {
        const QTable *tb = &d->tbls[t];
        HBs(&b, "<table>\n");
        int r = 0;
        for (int i = 0; i < d->npar; i++)
        {
            const QPara *p = &d->paras[i];
            if (!p->inTable || p->tbl != t) continue;
            HBs(&b, "<tr>");
            int c = 0;
            for (int j = 0; j < p->nrun; j++)
            {
                const QRun *run = &p->runs[j];
                if (run->kind == 1)
                {
                    if (run->img && run->imglen > 0)
                    {
                        HBs(&b, "<td class=\"cellimg\"><img class=\"cellimg\" src=\"data:");
                        HBs(&b, ImgMime(run->img, run->imglen));
                        HBs(&b, ";base64,");
                        HBb64(&b, run->img, run->imglen);
                        HBs(&b, "\" alt=\"\"></td>");
                        c++;
                    }
                    continue;
                }
                int st = 0;
                for (int k = 0; k <= run->len; k++)
                {
                    if (k == run->len || run->text[k] == QCELL_CH)
                    {
                        int span = (c < QTBL_MAXCOL) ? p->cspan[c] : 1;
                        if (span < 1) span = 1;
                        int rspan = (c < QTBL_MAXCOL) ? p->crspan[c] : 1;
                        if (rspan < 1) rspan = 1;
                        int isHdr = (r == 0 && tb->hdr > 0);
                        HBs(&b, isHdr ? "<th" : "<td");
                        if (span > 1) HBf(&b, " colspan=\"%d\"", span);
                        if (rspan > 1) HBf(&b, " rowspan=\"%d\"", rspan);
                        HBs(&b, ">");
                        HBe(&b, run->text + st, k - st);
                        HBs(&b, isHdr ? "</th>" : "</td>");
                        c++;
                        st = k + 1;
                    }
                }
            }
            HBs(&b, "</tr>\n");
            r++;
        }
        HBs(&b, "</table>\n");
    }

    if (d->footer[0]) { HBs(&b, "<div class=\"qftr\">"); HBe(&b, d->footer, (int)wcslen(d->footer)); HBs(&b, "</div>\n"); }
    HBs(&b, "</div>\n</body>\n</html>\n");

    int ok = WriteAllU8(path, b.p ? b.p : "", b.n);
    HBFree(&b);
    return ok;
}

/* ================= 读 HTML ================= */

#define HT_ROW 64
#define HT_COL 16

typedef struct {
    wchar_t *cell[HT_ROW][HT_COL];
    int      cspan[HT_ROW][HT_COL];
    int      rspan[HT_ROW][HT_COL];
    int      nres[HT_ROW];        /* 该行已确定的格数（含跳过的） */
    int      nrows;
    int      maxcol;
    int      r, c;
    wchar_t  buf[8192];
    int      bl;
    int      colspan, rowspan;
    int      hadTh;
} HTbl;

static int EqIW(const wchar_t *a, const wchar_t *b)
{
    while (*a && *b)
    {
        wchar_t x = *a, y = *b;
        if (x >= L'A' && x <= L'Z') x = (wchar_t)(x - L'A' + L'a');
        if (y >= L'A' && y <= L'Z') y = (wchar_t)(y - L'A' + L'a');
        if (x != y) return 0;
        a++; b++;
    }
    return *a == 0 && *b == 0;
}

typedef struct {
    QDoc *d;
    int   par;
    int   size, bold, under;
    int   italic, vert, face;      /* 1.2 */
    unsigned int color;
    int   align, list, indent, quote;
    int   inTbl;
    HTbl  tb;
    int   skip;
    int   pre;
    wchar_t tdir[1024];
} HCtx;

static int Isw(wchar_t c)
{
    return c == L' ' || c == L'\t' || c == L'\r' || c == L'\n' || c == 0x0B || c == 0x0C;
}

static int EqI(const wchar_t *a, int an, const char *b)
{
    int bn = (int)strlen(b);
    if (an != bn) return 0;
    for (int i = 0; i < an; i++)
    {
        wchar_t x = a[i], y = (wchar_t)b[i];
        if (x >= L'A' && x <= L'Z') x = (wchar_t)(x - L'A' + L'a');
        if (y >= L'A' && y <= L'Z') y = (wchar_t)(y - L'A' + L'a');
        if (x != y) return 0;
    }
    return 1;
}

static int HasI(const wchar_t *a, const char *b)
{
    return EqI(a, (int)wcslen(a), b);
}

static int Attr(const wchar_t *t, int tn, const char *key, wchar_t *out, int cap)
{
    int kn = (int)strlen(key);
    if (cap > 0) out[0] = 0;
    for (int i = 0; i + kn < tn; i++)
    {
        int hit = 1;
        for (int k = 0; k < kn; k++)
        {
            wchar_t x = t[i + k], y = (wchar_t)key[k];
            if (x >= L'A' && x <= L'Z') x = (wchar_t)(x - L'A' + L'a');
            if (y >= L'A' && y <= L'Z') y = (wchar_t)(y - L'A' + L'a');
            if (x != y) { hit = 0; break; }
        }
        if (!hit) continue;
        if (i > 0 && !Isw(t[i - 1])) continue;
        int j = i + kn;
        while (j < tn && Isw(t[j])) j++;
        if (j >= tn || t[j] != L'=') continue;
        j++;
        while (j < tn && Isw(t[j])) j++;
        wchar_t q = 0;
        if (j < tn && (t[j] == L'"' || t[j] == L'\'')) q = t[j++];
        int s = j;
        while (j < tn && (q ? t[j] != q : (!Isw(t[j]) && t[j] != L'/' && t[j] != L'>'))) j++;
        int len = j - s;
        if (len < 0) len = 0;
        if (len >= cap) len = cap - 1;
        for (int k = 0; k < len; k++) out[k] = t[s + k];
        if (cap > 0) out[len] = 0;
        return 1;
    }
    return 0;
}

static int StyleVal(const wchar_t *st, const char *key, wchar_t *out, int cap)
{
    int kn = (int)strlen(key);
    int n = (int)wcslen(st);
    if (cap > 0) out[0] = 0;
    for (int i = 0; i + kn < n; i++)
    {
        int hit = 1;
        for (int k = 0; k < kn; k++)
        {
            wchar_t x = st[i + k], y = (wchar_t)key[k];
            if (x >= L'A' && x <= L'Z') x = (wchar_t)(x - L'A' + L'a');
            if (y >= L'A' && y <= L'Z') y = (wchar_t)(y - L'A' + L'a');
            if (x != y) { hit = 0; break; }
        }
        if (!hit) continue;
        int j = i + kn;
        while (j < n && Isw(st[j])) j++;
        if (j >= n || st[j] != L':') continue;
        j++;
        while (j < n && Isw(st[j])) j++;
        int s = j;
        while (j < n && st[j] != L';' && st[j] != L'"') j++;
        int len = j - s;
        while (len > 0 && Isw(st[s + len - 1])) len--;
        if (len >= cap) len = cap - 1;
        for (int k = 0; k < len; k++) out[k] = st[s + k];
        if (cap > 0) out[len] = 0;
        return 1;
    }
    return 0;
}

static int PtVal(const wchar_t *v)
{
    int x = 0, i = 0;
    while (v[i] >= L'0' && v[i] <= L'9') { x = x * 10 + (v[i] - L'0'); i++; }
    return x;
}

static void Entity(wchar_t *out, int *ol, int cap, const wchar_t *s, int n, int *i)
{
    int j = *i + 1;
    int jmax = *i + 12;
    if (jmax > n) jmax = n;
    while (j < jmax && s[j] != L';') j++;
    if (j >= jmax || s[j] != L';') { if (*ol < cap) out[(*ol)++] = L'&'; (*i)++; return; }

    int len = j - *i - 1;
    if (len <= 0 || len >= 16) { if (*ol < cap) out[(*ol)++] = L'&'; (*i)++; return; }
    wchar_t name[16];
    for (int k = 0; k < len; k++) name[k] = s[*i + 1 + k];
    name[len] = 0;

    wchar_t ch = 0;
    if (name[0] == L'#')
    {
        int v = 0, bad = 0;
        if (name[1] == L'x' || name[1] == L'X')
        {
            for (int k = 2; name[k]; k++)
            {
                wchar_t c = name[k];
                if (c >= L'0' && c <= L'9') v = v * 16 + (c - L'0');
                else if (c >= L'a' && c <= L'f') v = v * 16 + (c - L'a' + 10);
                else if (c >= L'A' && c <= L'F') v = v * 16 + (c - L'A' + 10);
                else { bad = 1; break; }
            }
        }
        else
        {
            for (int k = 1; name[k]; k++)
            {
                if (name[k] < L'0' || name[k] > L'9') { bad = 1; break; }
                v = v * 10 + (name[k] - L'0');
            }
        }
        if (!bad && v > 0 && v <= 0x10FFFF) ch = (wchar_t)v;
    }
    else if (EqI(name, len, "amp")) ch = L'&';
    else if (EqI(name, len, "lt")) ch = L'<';
    else if (EqI(name, len, "gt")) ch = L'>';
    else if (EqI(name, len, "quot")) ch = L'"';
    else if (EqI(name, len, "apos")) ch = L'\'';
    else if (EqI(name, len, "nbsp")) ch = L' ';
    else if (EqI(name, len, "mdash")) ch = (wchar_t)0x2014;
    else if (EqI(name, len, "ndash")) ch = (wchar_t)0x2013;
    else if (EqI(name, len, "hellip")) ch = (wchar_t)0x2026;
    else if (EqI(name, len, "ldquo")) ch = (wchar_t)0x201C;
    else if (EqI(name, len, "rdquo")) ch = (wchar_t)0x201D;
    else if (EqI(name, len, "middot")) ch = (wchar_t)0x00B7;

    if (ch) { if (*ol < cap) out[(*ol)++] = ch; *i = j + 1; }
    else { if (*ol < cap) out[(*ol)++] = L'&'; (*i)++; }
}

/* ---- 段落开关 ---- */

static void OpenPara(HCtx *h)
{
    QDoc *d = h->d;
    if (h->par >= 0) return;
    int last = d->npar - 1;
    if (last >= 0 && d->paras[last].len == 0 && !d->paras[last].inTable)
    {
        h->par = last;
    }
    else
    {
        d->pos = d->anchor = QDocTotal(d);
        QDocSplitPara(d);
        h->par = d->npar - 1;
    }
    if (h->par >= 0)
    {
        QPara *p = &d->paras[h->par];
        p->align = h->align;
        p->list = h->list;
        p->indent = h->indent;
        if (h->quote) { p->indent = 1; }
    }
}

static void ClosePara(HCtx *h)
{
    QDoc *d = h->d;
    int p = h->par;
    if (p < 0) return;
    h->par = -1;

    QPara *pp = &d->paras[p];
    pp->align = h->align;
    if (h->list) { pp->list = h->list; pp->indent = 1; }

    if (pp->len == 0 && p > 0 && !pp->inTable)
    {
        int a = QDocOffset(d, p, 0);
        if (a > 0)
        {
            d->pos = d->anchor = a;
            QDocDeleteRange(d, a - 1, a);
        }
    }
}

static void Emit(HCtx *h, const wchar_t *s, int n)
{
    if (n <= 0) return;
    if (h->inTbl)
    {
        HTbl *t = &h->tb;
        for (int i = 0; i < n && t->bl < 8000; i++)
        {
            wchar_t c = s[i];
            if (c == L'\n' || c == L'\r' || c == L'\t') c = L' ';
            t->buf[t->bl++] = c;
        }
        return;
    }
    OpenPara(h);
    if (h->par < 0) return;
    QDoc *d = h->d;
    d->pos = d->anchor = QDocOffset(d, h->par, d->paras[h->par].len);
    d->curItalic = h->italic;
    d->curVert = h->vert;
    d->curFace = h->face;
    d->curColor = h->color;
    QDocInsert(d, s, n, h->size, h->bold, h->under);
}

static void CellEnd(HTbl *t)
{
    int r = t->r, c = t->c;
    if (r < 0 || r >= HT_ROW || c < 0 || c >= HT_COL) { t->bl = 0; t->c++; return; }

    int n = t->bl, s = 0;
    while (n > 0 && Isw(t->buf[n - 1])) n--;
    while (s < n && (t->buf[s] == L' ' || t->buf[s] == L'\t')) s++;

    wchar_t *cp = (wchar_t *)malloc(((size_t)(n - s) + 1) * sizeof(wchar_t));
    if (cp)
    {
        for (int i = 0; i < n - s; i++) cp[i] = t->buf[s + i];
        cp[n - s] = 0;
    }
    free(t->cell[r][c]);
    t->cell[r][c] = cp;
    t->cspan[r][c] = t->colspan < 1 ? 1 : t->colspan;
    t->rspan[r][c] = t->rowspan < 1 ? 1 : t->rowspan;
    if (c + 1 > t->nres[r]) t->nres[r] = c + 1;
    if (c + 1 > t->maxcol) t->maxcol = c + 1;
    t->c++;
    t->bl = 0;
    t->colspan = t->rowspan = 1;
}

static void TblFree(HTbl *t)
{
    for (int r = 0; r < HT_ROW; r++)
        for (int c = 0; c < HT_COL; c++) { free(t->cell[r][c]); t->cell[r][c] = NULL; }
    for (int r = 0; r < HT_ROW; r++) t->nres[r] = 0;
    t->nrows = t->maxcol = 0;
    t->hadTh = 0;
    t->r = t->c = 0;
    t->bl = 0;
    t->colspan = t->rowspan = 1;
}

/* 收集到的表格落进模型 */
static void TblBuild(HCtx *h)
{
    HTbl *t = &h->tb;
    QDoc *d = h->d;

    if (t->c > 0) CellEnd(t);              /* 最后一行没写 </td> 也收下 */

    int rows = t->nrows;
    int cols = t->maxcol;
    if (rows <= 0 || cols <= 0) { TblFree(t); h->inTbl = 0; return; }
    if (rows > HT_ROW) rows = HT_ROW;
    if (cols > QTBL_MAXCOL) cols = QTBL_MAXCOL;

    ClosePara(h);

    int last = d->npar - 1;
    if (last < 0 || d->paras[last].len > 0 || d->paras[last].inTable)
    {
        d->pos = d->anchor = QDocTotal(d);
        QDocSplitPara(d);
    }
    d->pos = d->anchor = QDocTotal(d);

    int cp = 0, co = 0;
    QDocLocate(d, d->pos, &cp, &co);

    int tid = QDocInsertTable(d, rows, cols);
    if (tid < 0) { TblFree(t); h->inTbl = 0; return; }

    for (int r = 0; r < rows; r++)
    {
        wchar_t buf[8192];
        int bl = 0;
        for (int c = 0; c < cols; c++)
        {
            if (c) buf[bl++] = QCELL_CH;
            const wchar_t *src = t->cell[r][c];
            if (src) for (int k = 0; src[k] && bl < 8000; k++) buf[bl++] = src[k];
        }
        int par = cp + 1 + r;
        if (par >= 0 && par < d->npar) QDocRowSetText(d, par, buf, bl);
    }

    for (int r = 0; r < rows; r++)
        for (int c = 0; c < cols; c++)
        {
            int cs = t->cspan[r][c], rs = t->rspan[r][c];
            if ((cs > 1 || rs > 1) && t->cell[r][c])
            {
                int par = cp + 1 + r;
                if (par >= 0 && par < d->npar)
                    QDocTableMerge(d, par, c, cs > 1 ? cs : 1, rs > 1 ? rs : 1);
            }
        }

    if (t->hadTh) QDocTableHeader(d, cp + 1, 1);

    int lastRow = QDocTableEnd(d, cp + 1);
    if (lastRow >= 0 && lastRow < d->npar)
    {
        int si = d->paras[lastRow].inTable, st = d->paras[lastRow].tbl, sr = d->paras[lastRow].row;
        d->paras[lastRow].inTable = 0;
        d->pos = d->anchor = QDocOffset(d, lastRow, d->paras[lastRow].len);
        QDocSplitPara(d);
        d->paras[lastRow].inTable = si;
        d->paras[lastRow].tbl = st;
        d->paras[lastRow].row = sr;
        if (lastRow + 1 < d->npar)
        {
            d->paras[lastRow + 1].inTable = 0;
            d->paras[lastRow + 1].tbl = -1;
            d->paras[lastRow + 1].row = 0;
        }
    }

    TblFree(t);
    h->inTbl = 0;
}

/* base64 解码 */
static int B64Dec(const char *s, int n, unsigned char **out)
{
    int cap = n / 4 * 3 + 4;
    unsigned char *b = (unsigned char *)malloc((size_t)cap);
    if (!b) { *out = NULL; return 0; }
    int o = 0, acc = 0, bits = 0;
    for (int i = 0; i < n; i++)
    {
        char c = s[i];
        int v;
        if (c >= 'A' && c <= 'Z') v = c - 'A';
        else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
        else if (c >= '0' && c <= '9') v = c - '0' + 52;
        else if (c == '+') v = 62;
        else if (c == '/') v = 63;
        else if (c == '=') break;
        else continue;
        acc = (acc << 6) | v;
        bits += 6;
        if (bits >= 8)
        {
            bits -= 8;
            if (o < cap) b[o++] = (unsigned char)((acc >> bits) & 0xFF);
        }
    }
    *out = b;
    return o;
}

static void DoImg(HCtx *h, const wchar_t *src)
{
    if (!src || !src[0]) return;

    unsigned char *raw = NULL;
    int len = 0;
    wchar_t tmp[1024];
    tmp[0] = 0;

    if (wcsncmp(src, L"data:", 5) == 0)
    {
        const wchar_t *p = wcschr(src, L',');
        if (!p) return;
        int bl = (int)wcslen(p + 1);
        if (bl <= 0 || bl > 24 * 1024 * 1024) return;
        char *ascii = (char *)malloc((size_t)bl + 1);
        if (!ascii) return;
        for (int i = 0; i < bl; i++)
        {
            wchar_t c = p[1 + i];
            ascii[i] = (c > 0 && c < 128) ? (char)c : '=';
        }
        ascii[bl] = 0;
        len = B64Dec(ascii, bl, &raw);
        free(ascii);
        if (len <= 0) { free(raw); return; }
#ifdef _WIN32
        wchar_t tdir[512];
        GetTempPathW(512, tdir);
        wsprintfW(tmp, L"%sqo-html-img.bin", tdir);
#else
        lstrcpyW(tmp, L"/tmp/qo-html-img.bin");
#endif
        HANDLE f = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (f == INVALID_HANDLE_VALUE) { free(raw); return; }
        DWORD wr = 0;
        WriteFile(f, raw, (DWORD)len, &wr, NULL);
        CloseHandle(f);
        free(raw);
    }
    else if (wcsncmp(src, L"http://", 7) == 0 || wcsncmp(src, L"https://", 8) == 0)
    {
        return;                                  /* 不联网抓图 */
    }
    else
    {
        if (wcschr(src, L':') || src[0] == L'/' || src[0] == L'\\')
        {
            wcsncpy(tmp, src, 1000);
            tmp[1000] = 0;
        }
        else
        {
            wcsncpy(tmp, h->tdir, 800);
            tmp[800] = 0;
            int l = (int)wcslen(tmp);
            if (l > 0 && tmp[l - 1] != L'/' && tmp[l - 1] != L'\\') { tmp[l] = L'/'; tmp[l + 1] = 0; }
            wcsncat(tmp, src, 200);
        }
    }

    int w = 0, hh = 0;
    if (!QDocImgProbe(tmp, &w, &hh)) return;

    OpenPara(h);
    if (h->par >= 0)
    {
        QDoc *d = h->d;
        d->pos = d->anchor = QDocOffset(d, h->par, d->paras[h->par].len);
        QDocInsertImage(d, tmp, w, hh);
        h->par = -1;
    }
}

/* 一个标签 */
static void HandleTag(HCtx *h, const wchar_t *t, int tn, int closing, int selfclose)
{
    int ne = 0;
    while (ne < tn && !Isw(t[ne]) && t[ne] != L'/' && t[ne] != L'>') ne++;
    wchar_t name[32];
    int nn = ne < 31 ? ne : 31;
    for (int i = 0; i < nn; i++) name[i] = t[i];
    name[nn] = 0;

    if (EqI(name, nn, "head") || EqI(name, nn, "script") || EqI(name, nn, "style") || EqI(name, nn, "title"))
    {
        if (!closing && !selfclose) h->skip++;
        else if (closing && h->skip > 0) h->skip--;
        return;
    }
    if (h->skip) return;

    wchar_t style[4096], val[512];

    if (EqI(name, nn, "table"))
    {
        if (!closing && !selfclose) { ClosePara(h); TblFree(&h->tb); h->inTbl = 1; }
        else TblBuild(h);
        return;
    }
    if (EqI(name, nn, "tr"))
    {
        if (!closing)
        {
            HTbl *x = &h->tb;
            if (closing && x->bl > 0) CellEnd(x);
            if (!closing)
            {
                if (x->nrows < HT_ROW) x->r = x->nrows++;
                else x->r = HT_ROW - 1;
                x->c = 0;
                x->bl = 0;
                x->colspan = x->rowspan = 1;
            }
        }
        return;
    }
    if (EqI(name, nn, "td") || EqI(name, nn, "th"))
    {
        if (!closing && !selfclose)
        {
            HTbl *x = &h->tb;
            x->bl = 0;
            x->colspan = 1;
            x->rowspan = 1;
            if (Attr(t, tn, "colspan", val, 512)) { int v = PtVal(val); if (v > 0) x->colspan = v; }
            if (Attr(t, tn, "rowspan", val, 512)) { int v = PtVal(val); if (v > 0) x->rowspan = v; }
            if (EqI(name, nn, "th") && x->nrows <= 1) x->hadTh = 1;
        }
        else CellEnd(&h->tb);
        return;
    }

    if (EqI(name, nn, "ul") || EqI(name, nn, "ol"))
    {
        ClosePara(h);
        if (!closing) h->list = EqI(name, nn, "ol") ? 2 : 1;
        else h->list = 0;
        return;
    }

    if (EqI(name, nn, "p") || EqI(name, nn, "div") || EqI(name, nn, "li") ||
        EqI(name, nn, "section") || EqI(name, nn, "article") || EqI(name, nn, "header") ||
        EqI(name, nn, "footer") || EqI(name, nn, "main") || EqI(name, nn, "figure") ||
        EqI(name, nn, "body") || EqI(name, nn, "html"))
    {
        if (closing || selfclose) { ClosePara(h); return; }

        ClosePara(h);
        h->size = 12;
        h->bold = 0;
        h->under = 0;
        h->align = 0;
        h->indent = 0;
        if (Attr(t, tn, "style", style, 4096))
        {
            if (StyleVal(style, "text-align", val, 512))
            {
                if (HasI(val, "center")) h->align = 1;
                else if (HasI(val, "right")) h->align = 2;
                else h->align = 0;
            }
            if (StyleVal(style, "font-size", val, 512)) { int v = PtVal(val); if (v > 0) h->size = v; }
            if (StyleVal(style, "text-indent", val, 512))
            {
                if (wcsstr(val, L"em") || PtVal(val) > 0) h->indent = 1;
            }
        }
        if (Attr(t, tn, "align", val, 512))
        {
            if (HasI(val, "center")) h->align = 1;
            else if (HasI(val, "right")) h->align = 2;
            else h->align = 0;
        }
        return;
    }

    if (EqI(name, nn, "blockquote"))
    {
        ClosePara(h);
        h->quote = closing ? 0 : 1;
        h->indent = closing ? 0 : 1;
        return;
    }
    if (EqI(name, nn, "pre"))
    {
        ClosePara(h);
        h->pre = closing ? 0 : 1;
        return;
    }

    if (nn == 2 && name[0] == L'h' && name[1] >= L'1' && name[1] <= L'6')
    {
        if (closing || selfclose) { ClosePara(h); h->size = 12; h->bold = 0; return; }
        ClosePara(h);
        {
            int hs[6] = { 22, 18, 16, 14, 13, 12 };
            h->size = hs[name[1] - L'1'];
        }
        h->bold = 1;
        h->align = 0;
        h->indent = 0;
        if (Attr(t, tn, "style", style, 4096))
        {
            if (StyleVal(style, "text-align", val, 512))
            {
                if (HasI(val, "center")) h->align = 1;
                else if (HasI(val, "right")) h->align = 2;
            }
            if (StyleVal(style, "font-size", val, 512)) { int v = PtVal(val); if (v > 0) h->size = v; }
        }
        if (Attr(t, tn, "align", val, 512))
        {
            if (HasI(val, "center")) h->align = 1;
            else if (HasI(val, "right")) h->align = 2;
        }
        return;
    }

    if (EqI(name, nn, "br"))
    {
        if (h->inTbl) { HTbl *x = &h->tb; if (x->bl < 8000) x->buf[x->bl++] = L' '; return; }
        ClosePara(h);
        return;
    }
    if (EqI(name, nn, "hr") || EqI(name, nn, "center"))
    {
        ClosePara(h);
        if (EqI(name, nn, "center") && !closing) h->align = 1;
        return;
    }

    if (EqI(name, nn, "b") || EqI(name, nn, "strong")) { h->bold = closing ? 0 : 1; return; }
    if (EqI(name, nn, "u") || EqI(name, nn, "ins")) { h->under = closing ? 0 : 1; return; }
    if (EqI(name, nn, "i") || EqI(name, nn, "em")) { h->italic = closing ? 0 : 1; return; }
    if (EqI(name, nn, "del") || EqI(name, nn, "s")) return;
    if (EqI(name, nn, "sup")) { h->vert = closing ? 0 : 1; return; }
    if (EqI(name, nn, "sub")) { h->vert = closing ? 0 : -1; return; }
    if (EqI(name, nn, "a") || EqI(name, nn, "code") || EqI(name, nn, "small") ||
        EqI(name, nn, "label")) return;

    if (EqI(name, nn, "span") || EqI(name, nn, "font"))
    {
        if (closing)
        {
            h->size = 12; h->bold = 0; h->under = 0;
            h->italic = 0; h->vert = 0; h->face = 0; h->color = 0;
            return;
        }
        if (Attr(t, tn, "style", style, 4096))
        {
            if (StyleVal(style, "font-size", val, 512)) { int v = PtVal(val); if (v > 0) h->size = v; }
            if (StyleVal(style, "font-style", val, 512))
            {
                if (wcsstr(val, L"italic") || wcsstr(val, L"oblique")) h->italic = 1;
            }
            if (StyleVal(style, "vertical-align", val, 512))
            {
                if (wcsstr(val, L"super")) h->vert = 1;
                else if (wcsstr(val, L"sub")) h->vert = -1;
            }
            if (StyleVal(style, "color", val, 512))
            {
                /* #RRGGBB；命名色只认 white/black/red/blue/green/gray */
                if (val[0] == L'#')
                {
                    wchar_t hx[8]; int k = 0;
                    for (int i = 1; i <= 6 && val[i]; i++) hx[k++] = val[i];
                    hx[k] = 0;
                    h->color = (unsigned int)wcstoul(hx, NULL, 16) & 0xFFFFFFu;
                }
                else if (!EqIW(val, L"black")) h->color = 0;
                else if (!EqIW(val, L"red")) h->color = 0xC00000;
                else if (!EqIW(val, L"blue")) h->color = 0x0000C0;
                else if (!EqIW(val, L"green")) h->color = 0x008000;
                else if (!EqIW(val, L"gray") || !EqIW(val, L"grey")) h->color = 0x808080;
            }
            if (StyleVal(style, "font-family", val, 512))
            {
                h->face = QDocFaceFromName(val);
            }
            if (StyleVal(style, "font-weight", val, 512))
            {
                if (HasI(val, "bold") || PtVal(val) >= 600) h->bold = 1;
            }
            if (StyleVal(style, "text-decoration", val, 512))
            {
                if (wcsstr(val, L"underline")) h->under = 1;
            }
        }
        return;
    }
    if (EqI(name, nn, "img"))
    {
        if (Attr(t, tn, "src", style, 4096)) DoImg(h, style);
        return;
    }
}

int HtmlLoad(QDoc *d, const wchar_t *path)
{
    int n = 0;
    wchar_t *s = ReadAllW(path, &n);
    if (!s)
    {
        /* 0 字节 .html：给一份空白文档，别报不支持 */
        FILE *f0 = NULL;
#ifdef _WIN32
        f0 = _wfopen(path, L"rb");
#else
        f0 = fopen((const char *)path, "rb");
#endif
        if (!f0) return 0;
        fseek(f0, 0, SEEK_END);
        long sz0 = ftell(f0);
        fclose(f0);
        if (sz0 != 0) return 0;
        QDocClear(d);
        return 1;
    }
    if (n <= 0) { free(s); QDocClear(d); return 1; }   /* 空 .html 给一份空白文档 */

    static HCtx h;
    memset(&h, 0, sizeof(h));
    h.d = d;
    h.par = -1;
    h.size = 12;

    wcsncpy(h.tdir, path, 1000);
    h.tdir[1000] = 0;
    for (int i = (int)wcslen(h.tdir) - 1; i >= 0; i--)
        if (h.tdir[i] == L'/' || h.tdir[i] == L'\\') { h.tdir[i] = 0; break; }

    QDocClear(d);

    wchar_t buf[4096];
    int i = 0;

    while (i < n)
    {
        if (s[i] == L'<')
        {
            if (i + 3 < n && s[i + 1] == L'!' && s[i + 2] == L'-' && s[i + 3] == L'-')
            {
                int j = i + 4;
                while (j + 2 < n && !(s[j] == L'-' && s[j + 1] == L'-' && s[j + 2] == L'>')) j++;
                i = (j + 2 < n) ? j + 3 : n;
                continue;
            }
            if (i + 1 < n && (s[i + 1] == L'!' || s[i + 1] == L'?'))
            {
                int j = i + 1;
                while (j < n && s[j] != L'>') j++;
                i = j + 1;
                continue;
            }

            int j = i + 1;
            int closing = 0;
            if (j < n && s[j] == L'/') { closing = 1; j++; }
            int tstart = j;
            wchar_t quote = 0;
            while (j < n)
            {
                wchar_t c = s[j];
                if (quote) { if (c == quote) quote = 0; }
                else if (c == L'"' || c == L'\'') quote = c;
                else if (c == L'>') break;
                j++;
            }
            int tend = j;
            int selfclose = 0;
            if (tend > tstart && s[tend - 1] == L'/') { selfclose = 1; tend--; }

            HandleTag(&h, s + tstart, tend - tstart, closing, selfclose);
            i = (j < n) ? j + 1 : n;
            continue;
        }

        int j = i;
        while (j < n && s[j] != L'<') j++;

        if (h.skip) { i = j; continue; }

        int allspace = 1;
        for (int k = i; k < j; k++) if (!Isw(s[k])) { allspace = 0; break; }
        if (allspace && !h.pre)
        {
            if (h.inTbl && h.tb.bl > 0 && h.tb.buf[h.tb.bl - 1] != L' ' && h.tb.bl < 8000)
                h.tb.buf[h.tb.bl++] = L' ';
            i = j;
            continue;
        }

        int bl = 0;
        for (int k = i; k < j; k++)
        {
            wchar_t c = s[k];
            if (c == L'&') { Entity(buf, &bl, 4000, s, j, &k); k--; continue; }
            if (c == L'\n' || c == L'\r' || c == L'\t')
            {
                c = L' ';
                while (k + 1 < j && (s[k + 1] == L'\n' || s[k + 1] == L'\r' || s[k + 1] == L'\t')) k++;
            }
            if (bl < 4000) buf[bl++] = c;
        }
        Emit(&h, buf, bl);
        i = j;
    }

    ClosePara(&h);
    if (h.inTbl) TblBuild(&h);
    TblFree(&h.tb);
    free(s);

    if (d->npar == 0) return 0;
    d->pos = d->anchor = 0;
    return 1;
}
