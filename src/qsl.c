/*
 * qsl.c - QRSL 幻灯片模型与 .qrsl 读写
 * 纯标准 C，内存里 wchar_t，落盘 UTF-8 文本。Windows 用 _wfopen，Linux 用 fopen。
 */
#include "qsl.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------- 小工具 ---------- */

static wchar_t *WcsDup(const wchar_t *s, int n)
{
    wchar_t *p = (wchar_t *)malloc(((size_t)n + 1) * sizeof(wchar_t));
    if (!p) return NULL;
    if (n > 0 && s) memcpy(p, s, (size_t)n * sizeof(wchar_t));
    p[n] = 0;
    return p;
}

static int BoxReserve(QSlBox *b, int need)
{
    if (b->cap >= need + 1) return 1;
    int cap = b->cap ? b->cap : 64;
    while (cap < need + 1) cap *= 2;
    wchar_t *p = (wchar_t *)realloc(b->t, (size_t)cap * sizeof(wchar_t));
    if (!p) return 0;
    b->t = p;
    b->cap = cap;
    return 1;
}

/* UTF-8 → 宽字符（不依赖 locale） */
static int Utf8ToW(const char *s, int n, wchar_t *out, int cap)
{
    int o = 0;
    int i = 0;
    while (i < n && o < cap - 1)
    {
        unsigned char c = (unsigned char)s[i];
        unsigned int cp = 0;
        int k = 0;
        if (c < 0x80) { cp = c; k = 0; }
        else if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; k = 1; }
        else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; k = 2; }
        else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; k = 3; }
        else { i++; continue; }
        if (i + k >= n) break;
        for (int j = 1; j <= k; j++)
            cp = (cp << 6) | ((unsigned char)s[i + j] & 0x3F);
        i += k + 1;
#ifdef _WIN32
        if (cp >= 0x10000)
        {
            cp -= 0x10000;
            if (o < cap - 2)
            {
                out[o++] = (wchar_t)(0xD800 + (cp >> 10));
                out[o++] = (wchar_t)(0xDC00 + (cp & 0x3FF));
            }
        }
        else out[o++] = (wchar_t)cp;
#else
        out[o++] = (wchar_t)cp;
#endif
    }
    out[o] = 0;
    return o;
}

/* 宽字符 → UTF-8 */
static int WToUtf8(const wchar_t *s, int n, char *out, int cap)
{
    int o = 0;
    for (int i = 0; i < n && o < cap - 6; i++)
    {
        unsigned int cp = (unsigned int)s[i];
#ifdef _WIN32
        if (cp >= 0xD800 && cp <= 0xDBFF && i + 1 < n)
        {
            unsigned int lo = (unsigned int)s[i + 1];
            if (lo >= 0xDC00 && lo <= 0xDFFF)
            {
                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                i++;
            }
        }
#endif
        if (cp < 0x80) out[o++] = (char)cp;
        else if (cp < 0x800)
        {
            out[o++] = (char)(0xC0 | (cp >> 6));
            out[o++] = (char)(0x80 | (cp & 0x3F));
        }
        else if (cp < 0x10000)
        {
            out[o++] = (char)(0xE0 | (cp >> 12));
            out[o++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            out[o++] = (char)(0x80 | (cp & 0x3F));
        }
        else
        {
            out[o++] = (char)(0xF0 | (cp >> 18));
            out[o++] = (char)(0x80 | ((cp >> 12) & 0x3F));
            out[o++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            out[o++] = (char)(0x80 | (cp & 0x3F));
        }
    }
    out[o] = 0;
    return o;
}

/* ---------- 生命周期 ---------- */

static void BoxInit(QSlBox *b, int x, int y, int w, int h, int pt, int bold, int align)
{
    b->x = x; b->y = y; b->w = w; b->h = h;
    b->pt = pt; b->bold = bold; b->align = align;
    b->t = NULL; b->len = 0; b->cap = 0;
    b->t = WcsDup(L"", 0);
}

static void BoxFree(QSlBox *b)
{
    free(b->t);
    b->t = NULL;
    b->len = b->cap = 0;
}

void QSlInit(QSl *d)
{
    memset(d, 0, sizeof(*d));
    d->w = 960;
    d->h = 540;
    d->cap = 8;
    d->p = (QSlPage *)calloc((size_t)d->cap, sizeof(QSlPage));
    d->np = 1;
    d->cur = 0;
    d->cb = 0;
    d->care = 0;
    /* 第一页：标题框 + 正文框 */
    QSlPage *pg = &d->p[0];
    pg->nb = 2;
    BoxInit(&pg->b[0], 60, 40, 840, 100, 36, 1, 0);
    BoxInit(&pg->b[1], 60, 170, 840, 300, 18, 0, 0);
    QSlSetText(d, 0, 0, L"幻灯片标题");
    QSlSetText(d, 0, 1, L"");
    d->dirty = 0;
}

void QSlFree(QSl *d)
{
    if (!d->p) return;
    for (int i = 0; i < d->np; i++)
        for (int j = 0; j < d->p[i].nb; j++)
            BoxFree(&d->p[i].b[j]);
    free(d->p);
    d->p = NULL;
    d->np = d->cap = 0;
}

/* ---------- 页 ---------- */

static int PageReserve(QSl *d, int need)
{
    if (d->cap >= need) return 1;
    int cap = d->cap ? d->cap : 8;
    while (cap < need) cap *= 2;
    QSlPage *p = (QSlPage *)realloc(d->p, (size_t)cap * sizeof(QSlPage));
    if (!p) return 0;
    d->p = p;
    d->cap = cap;
    return 1;
}

int QSlAddPage(QSl *d, int at)
{
    if (d->np >= QSL_MAXPAGE) return -1;
    if (!PageReserve(d, d->np + 1)) return -1;
    if (at < 0) at = 0;
    if (at > d->np - 1) at = d->np - 1;
    memmove(&d->p[at + 2], &d->p[at + 1], (size_t)(d->np - at - 1) * sizeof(QSlPage));
    memset(&d->p[at + 1], 0, sizeof(QSlPage));
    d->np++;
    QSlPage *pg = &d->p[at + 1];
    pg->nb = 2;
    BoxInit(&pg->b[0], 60, 40, 840, 100, 36, 1, 0);
    BoxInit(&pg->b[1], 60, 170, 840, 300, 18, 0, 0);
    d->dirty = 1;
    return at + 1;
}

int QSlDelPage(QSl *d, int at)
{
    if (d->np <= 1 || at < 0 || at >= d->np) return -1;
    for (int j = 0; j < d->p[at].nb; j++) BoxFree(&d->p[at].b[j]);
    memmove(&d->p[at], &d->p[at + 1], (size_t)(d->np - at - 1) * sizeof(QSlPage));
    d->np--;
    if (d->cur >= d->np) d->cur = d->np - 1;
    d->cb = 0;
    d->care = 0;
    d->dirty = 1;
    return 1;
}

int QSlMovePage(QSl *d, int at, int dir)
{
    int to = at + dir;
    if (at < 0 || at >= d->np || to < 0 || to >= d->np) return -1;
    QSlPage tmp = d->p[at];
    d->p[at] = d->p[to];
    d->p[to] = tmp;
    d->cur = to;
    d->dirty = 1;
    return to;
}

/* ---------- 框 ---------- */

int QSlAddBox(QSl *d, int page)
{
    if (page < 0 || page >= d->np) return -1;
    QSlPage *pg = &d->p[page];
    if (pg->nb >= QSL_MAXBOX) return -1;
    int n = pg->nb;
    int y = 60 + (n % 8) * 56;
    BoxInit(&pg->b[n], 80, y, 800, 60, 20, 0, 0);
    pg->nb++;
    d->dirty = 1;
    return n;
}

int QSlDelBox(QSl *d, int page, int box)
{
    if (page < 0 || page >= d->np) return -1;
    QSlPage *pg = &d->p[page];
    if (box < 0 || box >= pg->nb || pg->nb <= 1) return -1;
    BoxFree(&pg->b[box]);
    memmove(&pg->b[box], &pg->b[box + 1], (size_t)(pg->nb - box - 1) * sizeof(QSlBox));
    pg->nb--;
    if (d->cb >= pg->nb) d->cb = pg->nb - 1;
    d->care = 0;
    d->dirty = 1;
    return 1;
}

void QSlSetText(QSl *d, int page, int box, const wchar_t *t)
{
    if (page < 0 || page >= d->np) return;
    QSlPage *pg = &d->p[page];
    if (box < 0 || box >= pg->nb) return;
    QSlBox *b = &pg->b[box];
    int n = t ? (int)wcslen(t) : 0;
    if (!BoxReserve(b, n)) return;
    if (n) memcpy(b->t, t, (size_t)n * sizeof(wchar_t));
    b->t[n] = 0;
    b->len = n;
}

const wchar_t *QSlBoxText(const QSl *d, int page, int box)
{
    static const wchar_t empty[] = L"";
    if (page < 0 || page >= d->np) return empty;
    const QSlPage *pg = &d->p[page];
    if (box < 0 || box >= pg->nb) return empty;
    return pg->b[box].t ? pg->b[box].t : empty;
}

int QSlBoxLen(const QSl *d, int page, int box)
{
    return (int)wcslen(QSlBoxText(d, page, box));
}

void QSlInsert(QSl *d, int page, int box, int at, const wchar_t *t, int n)
{
    if (page < 0 || page >= d->np || !t || n <= 0) return;
    QSlPage *pg = &d->p[page];
    if (box < 0 || box >= pg->nb) return;
    QSlBox *b = &pg->b[box];
    if (at < 0) at = 0;
    if (at > b->len) at = b->len;
    if (!BoxReserve(b, b->len + n)) return;
    memmove(b->t + at + n, b->t + at, (size_t)(b->len - at) * sizeof(wchar_t));
    memcpy(b->t + at, t, (size_t)n * sizeof(wchar_t));
    b->len += n;
    b->t[b->len] = 0;
    d->dirty = 1;
}

void QSlErase(QSl *d, int page, int box, int at, int n)
{
    if (page < 0 || page >= d->np) return;
    QSlPage *pg = &d->p[page];
    if (box < 0 || box >= pg->nb) return;
    QSlBox *b = &pg->b[box];
    if (at < 0 || at >= b->len || n <= 0) return;
    if (at + n > b->len) n = b->len - at;
    memmove(b->t + at, b->t + at + n, (size_t)(b->len - at - n) * sizeof(wchar_t));
    b->len -= n;
    b->t[b->len] = 0;
    d->dirty = 1;
}

int QSlLineCount(const wchar_t *t, int n)
{
    int c = 1;
    for (int i = 0; i < n; i++)
        if (t[i] == L'\n') c++;
    return c;
}

void QSlLineRange(const wchar_t *t, int n, int line, int *s, int *e)
{
    int c = 0, i = 0;
    while (i < n && c < line)
    {
        if (t[i] == L'\n') c++;
        i++;
    }
    int st = i;
    while (i < n && t[i] != L'\n') i++;
    *s = st;
    *e = i;
}

/* ---------- 存储 ---------- */

static void PutEsc(FILE *f, const wchar_t *t, int n)
{
    char buf[8];
    for (int i = 0; i < n; i++)
    {
        wchar_t c = t[i];
        if (c == L'\\') fputs("\\\\", f);
        else if (c == L'\n') fputs("\\n", f);
        else if (c == L'\r') fputs("\\r", f);
        else if (c == L'\t') fputs("\\t", f);
        else
        {
            int m = WToUtf8(&c, 1, buf, sizeof(buf));
            fwrite(buf, 1, (size_t)m, f);
        }
    }
}

static int ReadEsc(const char *s, int n, wchar_t *out, int cap)
{
    int o = 0, i = 0;
    while (i < n && o < cap - 1)
    {
        if (s[i] == '\\' && i + 1 < n)
        {
            char c = s[i + 1];
            if (c == 'n') { out[o++] = L'\n'; i += 2; continue; }
            if (c == 'r') { out[o++] = L'\r'; i += 2; continue; }
            if (c == 't') { out[o++] = L'\t'; i += 2; continue; }
            if (c == '\\') { out[o++] = L'\\'; i += 2; continue; }
        }
        unsigned char ch = (unsigned char)s[i];
        int k = (ch < 0x80) ? 0 : ((ch & 0xE0) == 0xC0) ? 1 : ((ch & 0xF0) == 0xE0) ? 2
              : ((ch & 0xF8) == 0xF0) ? 3 : 0;
        if (i + k >= n) break;
        o += Utf8ToW(s + i, k + 1, out + o, cap - o);
        i += k + 1;
    }
    out[o] = 0;
    return o;
}

int QSlSave(const QSl *d, const QSL_PATH *path)
{
#ifdef _WIN32
    FILE *f = _wfopen(path, L"wb");
#else
    FILE *f = fopen(path, "wb");
#endif
    if (!f) return 0;

    fputs("QRSL 1\r\n", f);
    fprintf(f, "size=%d,%d\r\n", d->w, d->h);
    fprintf(f, "pages=%d\r\n", d->np);

    for (int i = 0; i < d->np; i++)
    {
        const QSlPage *pg = &d->p[i];
        fputs("slide\r\n", f);
        for (int j = 0; j < pg->nb; j++)
        {
            const QSlBox *b = &pg->b[j];
            fprintf(f, "box=%d,%d,%d,%d,%d,%d,%d\r\n",
                    b->x, b->y, b->w, b->h, b->pt, b->bold, b->align);
            fputs("T=", f);
            PutEsc(f, b->t, b->len);
            fputs("\r\n", f);
        }
    }
    fclose(f);
    return 1;
}

int QSlLoad(QSl *d, const QSL_PATH *path)
{
#ifdef _WIN32
    FILE *f = _wfopen(path, L"rb");
#else
    FILE *f = fopen(path, "rb");
#endif
    if (!f) return 0;

    QSl nd;
    memset(&nd, 0, sizeof(nd));
    nd.w = 960;
    nd.h = 540;
    nd.cap = 8;
    nd.p = (QSlPage *)calloc((size_t)nd.cap, sizeof(QSlPage));
    if (!nd.p) { fclose(f); return 0; }
    nd.np = 0;

    char line[65536];
    int first = 1;
    int ok = 0;
    QSlPage *pg = NULL;

    while (fgets(line, sizeof(line), f))
    {
        int n = (int)strlen(line);
        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;
        if (n >= 3 && (unsigned char)line[0] == 0xEF && (unsigned char)line[1] == 0xBB &&
            (unsigned char)line[2] == 0xBF)
        {
            memmove(line, line + 3, (size_t)(n - 2));
            n -= 3;
        }
        if (first)
        {
            first = 0;
            if (strncmp(line, "QRSL 1", 6) != 0) { ok = 0; break; }
            ok = 1;
            continue;
        }
        if (!ok) break;

        if (strncmp(line, "size=", 5) == 0)
        {
            int w = 0, h = 0;
            if (sscanf(line + 5, "%d,%d", &w, &h) == 2 && w >= 320 && h >= 200)
            {
                nd.w = w;
                nd.h = h;
            }
        }
        else if (strncmp(line, "slide", 5) == 0)
        {
            if (nd.np >= QSL_MAXPAGE) break;
            if (nd.np >= nd.cap)
            {
                int cap = nd.cap * 2;
                QSlPage *p2 = (QSlPage *)realloc(nd.p, (size_t)cap * sizeof(QSlPage));
                if (!p2) break;
                memset(p2 + nd.cap, 0, (size_t)(cap - nd.cap) * sizeof(QSlPage));
                nd.p = p2;
                nd.cap = cap;
            }
            pg = &nd.p[nd.np];
            memset(pg, 0, sizeof(QSlPage));
            nd.np++;
        }
        else if (strncmp(line, "box=", 4) == 0 && pg && pg->nb < QSL_MAXBOX)
        {
            int x, y, w, h, pt, bold, al;
            if (sscanf(line + 4, "%d,%d,%d,%d,%d,%d,%d", &x, &y, &w, &h, &pt, &bold, &al) == 7)
            {
                if (w < 8) w = 8;
                if (h < 8) h = 8;
                if (pt < 6) pt = 6;
                if (pt > 200) pt = 200;
                if (al < 0 || al > 2) al = 0;
                BoxInit(&pg->b[pg->nb], x, y, w, h, pt, bold ? 1 : 0, al);
                pg->nb++;
            }
        }
        else if (strncmp(line, "T=", 2) == 0 && pg && pg->nb > 0)
        {
            QSlBox *b = &pg->b[pg->nb - 1];
            int cap = n - 2 + 8;
            wchar_t *tmp = (wchar_t *)malloc((size_t)cap * sizeof(wchar_t));
            if (tmp)
            {
                int m = ReadEsc(line + 2, n - 2, tmp, cap);
                if (!BoxReserve(b, m)) m = 0;
                if (m) memcpy(b->t, tmp, (size_t)m * sizeof(wchar_t));
                b->t[m] = 0;
                b->len = m;
                free(tmp);
            }
        }
    }
    fclose(f);

    if (!ok || nd.np <= 0)
    {
        for (int i = 0; i < nd.np; i++)
            for (int j = 0; j < nd.p[i].nb; j++) BoxFree(&nd.p[i].b[j]);
        free(nd.p);
        return 0;
    }
    /* 有一页但一个框都没有：补个空正文框，免得进去没法打字 */
    for (int i = 0; i < nd.np; i++)
        if (nd.p[i].nb == 0)
        {
            nd.p[i].nb = 1;
            BoxInit(&nd.p[i].b[0], 60, 60, 840, 420, 20, 0, 0);
        }
    nd.cur = 0;
    nd.cb = 0;
    nd.care = 0;
    nd.dirty = 0;

    QSlFree(d);
    *d = nd;
    return 1;
}
