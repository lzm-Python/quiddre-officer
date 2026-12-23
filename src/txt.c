/*
 * txt.c - 纯文本读写（Quiddre Officer 0.9.9）
 */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "qdoc.h"
#include "txt.h"

typedef struct { unsigned char *p; int n, cap; } TB;

static void TBInit(TB *b) { b->p = NULL; b->n = b->cap = 0; }
static void TBFree(TB *b) { free(b->p); b->p = NULL; b->n = b->cap = 0; }

static void TBNeed(TB *b, int extra)
{
    if (b->p && b->n + extra <= b->cap) return;
    int nc = b->cap ? b->cap : 8192;
    while (nc < b->n + extra) nc *= 2;
    unsigned char *np = (unsigned char *)realloc(b->p, (size_t)nc);
    if (!np) return;
    b->p = np;
    b->cap = nc;
}

static void TBBytes(TB *b, const void *p, int n)
{
    if (n <= 0) return;
    TBNeed(b, n);
    if (!b->p) return;
    memcpy(b->p + b->n, p, (size_t)n);
    b->n += n;
}

/* 一段文字按目标编码追加 */
static void TBText(TB *b, const wchar_t *s, int n, int enc)
{
    if (n <= 0) return;
    if (enc == TXT_UTF16LE || enc == TXT_UTF16BE)
    {
        TBNeed(b, n * 2);
        if (!b->p) return;
        for (int i = 0; i < n; i++)
        {
            unsigned v = (unsigned)s[i];
            if (enc == TXT_UTF16LE) { b->p[b->n++] = (unsigned char)(v & 0xFF); b->p[b->n++] = (unsigned char)((v >> 8) & 0xFF); }
            else { b->p[b->n++] = (unsigned char)((v >> 8) & 0xFF); b->p[b->n++] = (unsigned char)(v & 0xFF); }
        }
        return;
    }

    unsigned cp = (enc == TXT_GBK) ? 936u : 65001u;
    int len = WideCharToMultiByte(cp, 0, s, n, NULL, 0, NULL, NULL);
    if (len <= 0) return;
    TBNeed(b, len);
    if (!b->p) return;
    WideCharToMultiByte(cp, 0, s, n, (char *)b->p + b->n, len, NULL, NULL);
    b->n += len;
}

int TxtSaveEnc(const QDoc *d, const wchar_t *path, int enc)
{
    TB b;
    TBInit(&b);

    if (enc == TXT_UTF8_BOM) { unsigned char bom[3] = { 0xEF, 0xBB, 0xBF }; TBBytes(&b, bom, 3); }
    else if (enc == TXT_UTF16LE) { unsigned char bom[2] = { 0xFF, 0xFE }; TBBytes(&b, bom, 2); }
    else if (enc == TXT_UTF16BE) { unsigned char bom[2] = { 0xFE, 0xFF }; TBBytes(&b, bom, 2); }

    wchar_t nl[2];
    for (int i = 0; i < d->npar; i++)
    {
        const QPara *p = &d->paras[i];
        for (int j = 0; j < p->nrun; j++)
        {
            const QRun *r = &p->runs[j];
            if (r->kind != 0 || r->len <= 0) continue;

            wchar_t *tmp = (wchar_t *)malloc(((size_t)r->len + 1) * sizeof(wchar_t));
            if (!tmp) continue;
            for (int k = 0; k < r->len; k++)
            {
                wchar_t c = r->text[k];
                if (c == QCELL_CH) c = L'\t';
                else if (c == QIMG_CH) c = L' ';
                tmp[k] = c;
            }
            TBText(&b, tmp, r->len, enc);
            free(tmp);
        }
        nl[0] = L'\r';
        nl[1] = L'\n';
        TBText(&b, nl, 2, enc);
    }

    HANDLE h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) { TBFree(&b); return 0; }
    DWORD w = 0;
    BOOL ok = (b.n > 0) ? WriteFile(h, b.p, (DWORD)b.n, &w, NULL) : TRUE;
    CloseHandle(h);
    int good = ok && (int)w == b.n;
    TBFree(&b);
    return good;
}

static int TUtf8Strict(const unsigned char *b, int n)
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

int TxtLoad(QDoc *d, const wchar_t *path)
{
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    DWORD sz = GetFileSize(h, NULL);
    if (sz > 128u * 1024u * 1024u) { CloseHandle(h); return 0; }
    if (sz == 0) { CloseHandle(h); QDocClear(d); return 1; }   /* 空 .txt 给一份空白文档 */

    unsigned char *b = (unsigned char *)malloc(sz);
    if (!b) { CloseHandle(h); return 0; }
    DWORD got = 0;
    if (!ReadFile(h, b, sz, &got, NULL) || got != sz) { CloseHandle(h); free(b); return 0; }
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
        const unsigned char *p = b + off;
        int pn = (int)got - off;
        unsigned cp = TUtf8Strict(p, pn) ? 65001u : 936u;
        int len = MultiByteToWideChar(cp, 0, (const char *)p, pn, NULL, 0);
        if (len > 0)
        {
            w = (wchar_t *)malloc(((size_t)len + 1) * sizeof(wchar_t));
            if (w) MultiByteToWideChar(cp, 0, (const char *)p, pn, w, len);
            n = len;
        }
    }

    free(b);
    if (!w) return 0;
    if (n < 0) n = 0;
    w[n] = 0;

    QDocClear(d);

    int st = 0;
    int first = 1;
    for (int i = 0; i <= n; i++)
    {
        int eol = (i == n) || w[i] == L'\r' || w[i] == L'\n';
        if (!eol) continue;

        if (!first)
        {
            d->pos = d->anchor = QDocTotal(d);
            QDocSplitPara(d);
        }
        first = 0;

        int len = i - st;
        if (len > 0)
        {
            int par = d->npar - 1;
            d->pos = d->anchor = QDocOffset(d, par, d->paras[par].len);
            QDocInsert(d, w + st, len, 12, 0, 0);
        }

        if (i < n && w[i] == L'\r' && i + 1 < n && w[i + 1] == L'\n') i++;
        st = i + 1;
    }

    free(w);
    d->pos = d->anchor = 0;
    return 1;
}
