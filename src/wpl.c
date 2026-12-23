/*
 * wpl.c - Windows Media 播放列表读写（1.0）
 *
 *   读：扫 <media src="..."/> 与 <media src='...'>，按出现顺序变成一行一条。
 *   写：每段一行路径 -> 一条 <media src="..."/>，XML 特殊字符转义。
 *   编码：读认 UTF-8 / UTF-8 BOM / UTF-16LE / UTF-16BE / GBK，写一律 UTF-8。
 */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "qdoc.h"
#include "wpl.h"

typedef struct { unsigned char *p; int n, cap; } WB;

static void WBAdd(WB *b, const void *p, int n)
{
    if (n <= 0) return;
    if (b->n + n > b->cap)
    {
        int nc = b->cap ? b->cap : 8192;
        while (nc < b->n + n) nc *= 2;
        unsigned char *np = (unsigned char *)realloc(b->p, (size_t)nc);
        if (!np) return;
        b->p = np;
        b->cap = nc;
    }
    memcpy(b->p + b->n, p, (size_t)n);
    b->n += n;
}

static void WBStr(WB *b, const char *s) { if (s) WBAdd(b, s, (int)strlen(s)); }

/* 把宽字符按 UTF-8 追加 */
static void WBUtf8(WB *b, const wchar_t *s, int n)
{
    if (!s || n <= 0) return;
    int len = WideCharToMultiByte(65001, 0, s, n, NULL, 0, NULL, NULL);
    if (len <= 0) return;
    int old = b->n;
    WBAdd(b, "", len);                 /* 借 WBAdd 扩容 */
    if (b->n != old + len) return;
    WideCharToMultiByte(65001, 0, s, n, (char *)b->p + old, len, NULL, NULL);
}

static wchar_t *WReadAllW(const wchar_t *path, int *outn)
{
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    DWORD sz = GetFileSize(h, NULL);
    if (sz == 0 || sz > 32u * 1024u * 1024u) { CloseHandle(h); return NULL; }

    unsigned char *b = (unsigned char *)malloc(sz);
    if (!b) { CloseHandle(h); return NULL; }
    DWORD got = 0;
    if (!ReadFile(h, b, sz, &got, NULL)) { CloseHandle(h); free(b); return NULL; }
    CloseHandle(h);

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
        int len = MultiByteToWideChar(65001, 0, (const char *)b + off, (int)got - off, NULL, 0);
        if (len > 0)
        {
            w = (wchar_t *)malloc(((size_t)len + 1) * sizeof(wchar_t));
            if (w) MultiByteToWideChar(65001, 0, (const char *)b + off, (int)got - off, w, len);
            n = len;
        }
    }

    free(b);
    if (!w) return NULL;
    if (n < 0) n = 0;
    w[n] = 0;
    *outn = n;
    return w;
}

/* 找 src= 之后引号里的内容，返回写入 dst 的长度 */
static int GrabSrc(const wchar_t *w, int *pos, int n, wchar_t *dst, int cap)
{
    int i = *pos;
    while (i < n && w[i] != L'"' && w[i] != L'\'') i++;
    if (i >= n) { *pos = n; return 0; }
    wchar_t q = w[i++];
    int k = 0;
    while (i < n && w[i] != q)
    {
        if (k < cap - 1) dst[k++] = w[i];
        i++;
    }
    if (i < n) i++;      /* 跳过右引号 */
    dst[k] = 0;
    *pos = i;
    return k;
}

/* XML 实体还原：&amp; &lt; &gt; &quot; &apos; 就地替换，返回新长度 */
static int XmlUnesc(wchar_t *s, int n)
{
    int r = 0, w = 0;
    while (r < n)
    {
        if (s[r] == L'&')
        {
            if (r + 4 < n && !wcsncmp(s + r, L"&amp;", 5)) { s[w++] = L'&'; r += 5; continue; }
            if (r + 3 < n && !wcsncmp(s + r, L"&lt;", 4)) { s[w++] = L'<'; r += 4; continue; }
            if (r + 3 < n && !wcsncmp(s + r, L"&gt;", 4)) { s[w++] = L'>'; r += 4; continue; }
            if (r + 5 < n && !wcsncmp(s + r, L"&quot;", 6)) { s[w++] = L'"'; r += 6; continue; }
            if (r + 5 < n && !wcsncmp(s + r, L"&apos;", 6)) { s[w++] = L'\''; r += 6; continue; }
        }
        s[w++] = s[r++];
    }
    return w;
}

int WplLoad(QDoc *d, const wchar_t *path)
{
    int n = 0;
    wchar_t *w = WReadAllW(path, &n);
    if (!w)
    {
        /* 0 字节 .wpl：当空白文档 */
#ifdef _WIN32
        FILE *f0 = _wfopen(path, L"rb");
#else
        FILE *f0 = fopen(path, "rb");
#endif
        if (!f0) return 0;
        fseek(f0, 0, SEEK_END);
        long sz0 = ftell(f0);
        fclose(f0);
        if (sz0 != 0) return 0;
        QDocClear(d);
        return 1;
    }

    QDocClear(d);

    const wchar_t *tag = L"<media";
    int tlen = 6;
    int first = 1;
    for (int i = 0; i + tlen < n; i++)
    {
        if (wcsncmp(w + i, tag, (size_t)tlen) != 0) continue;

        /* 定位这一行的 src= */
        int j = i + tlen;
        int srcAt = -1;
        while (j < n && w[j] != L'>')
        {
            if (w[j] == L's' && w[j + 1] == L'r' && w[j + 2] == L'c' && w[j + 3] == L'=')
            {
                srcAt = j + 4;
                break;
            }
            j++;
        }
        if (srcAt < 0) { i = j; continue; }

        wchar_t buf[1024];
        int p = srcAt;
        int len = GrabSrc(w, &p, n, buf, 1024);
        len = XmlUnesc(buf, len);
        i = p;

        if (!first)
        {
            d->pos = d->anchor = QDocTotal(d);
            QDocSplitPara(d);
        }
        first = 0;
        if (len > 0)
        {
            int par = d->npar - 1;
            d->pos = d->anchor = QDocOffset(d, par, d->paras[par].len);
            QDocInsert(d, buf, len, 12, 0, 0);
        }
    }

    free(w);
    d->pos = d->anchor = 0;
    return 1;
}

static void XmlEsc(WB *b, const wchar_t *s, int n)
{
    int st = 0;
    for (int i = 0; i < n; i++)
    {
        const char *rep = NULL;
        if (s[i] == L'&') rep = "&amp;";
        else if (s[i] == L'<') rep = "&lt;";
        else if (s[i] == L'>') rep = "&gt;";
        else if (s[i] == L'"') rep = "&quot;";
        if (!rep) continue;
        if (i > st) WBUtf8(b, s + st, i - st);
        WBStr(b, rep);
        st = i + 1;
    }
    if (n > st) WBUtf8(b, s + st, n - st);
}

int WplSave(const QDoc *d, const wchar_t *path)
{
    WB b; b.p = NULL; b.n = b.cap = 0;

    int items = 0;
    for (int i = 0; i < d->npar; i++)
        if (d->paras[i].len > 0) items++;

    WBStr(&b, "<?wpl version=\"1.0\"?>\r\n<smil>\r\n  <head>\r\n");
    WBStr(&b, "    <meta name=\"Generator\" content=\"Quiddre Officer\"/>\r\n");
    char meta[96];
    snprintf(meta, sizeof(meta), "    <meta name=\"ItemCount\" content=\"%d\"/>\r\n", items);
    WBStr(&b, meta);
    WBStr(&b, "    <title>playlist</title>\r\n  </head>\r\n  <body>\r\n    <seq>\r\n");

    for (int i = 0; i < d->npar; i++)
    {
        const QPara *p = &d->paras[i];
        if (p->len <= 0) continue;

        WBStr(&b, "      <media src=\"");
        for (int j = 0; j < p->nrun; j++)
        {
            const QRun *r = &p->runs[j];
            if (r->kind != 0 || r->len <= 0) continue;
            XmlEsc(&b, r->text, r->len);
        }
        WBStr(&b, "\"/>\r\n");
    }

    WBStr(&b, "    </seq>\r\n  </body>\r\n</smil>\r\n");

    HANDLE h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) { free(b.p); return 0; }
    DWORD w = 0;
    BOOL ok = (b.n > 0) ? WriteFile(h, b.p, (DWORD)b.n, &w, NULL) : TRUE;
    CloseHandle(h);
    int good = ok && (int)w == b.n;
    free(b.p);
    return good;
}
