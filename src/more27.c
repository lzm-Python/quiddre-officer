/*
 * more27.c - Quiddre Officer 2.7 冷门格式
 *   Outlook .msg（只读） / 日历 .ics（读写） / 名片 .vcf（读写）
 *   固定页 .xps / .oxps（只读） / .eml 完善版（MIME 递归 + 附件清单）
 * 只用模型层 + 已有 cfb / oozip 容器，不引第三方库。
 */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <time.h>

#include "qdoc.h"
#include "more27.h"
#include "cfb.h"
#include "oozip.h"

/* ---------------- 基础小工具 ---------------- */

static int CiEq(const char *a, const char *b)
{
    while (*a && *b)
    {
        char x = (*a >= 'A' && *a <= 'Z') ? (char)(*a + 32) : *a;
        char y = (*b >= 'A' && *b <= 'Z') ? (char)(*b + 32) : *b;
        if (x != y) return 0;
        a++; b++;
    }
    return *a == 0 && *b == 0;
}

static int CiStarts(const char *a, const char *pre)
{
    while (*pre)
    {
        char x = (*a >= 'A' && *a <= 'Z') ? (char)(*a + 32) : *a;
        char y = (*pre >= 'A' && *pre <= 'Z') ? (char)(*pre + 32) : *pre;
        if (x != y) return 0;
        a++; pre++;
    }
    return 1;
}

static int U8Len(const char *s) { return s ? (int)strlen(s) : 0; }

static int M27Path(const wchar_t *w, char *out, int cap)
{
    if (!w || !out || cap < 2) return 0;
    return WideCharToMultiByte(CP_UTF8, 0, w, -1, out, cap, NULL, NULL) > 0;
}

static unsigned char *M27Read(const wchar_t *path, int *len)
{
    char u8[1200];
    if (!M27Path(path, u8, (int)sizeof(u8))) return NULL;
    FILE *f = fopen(u8, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    if (sz < 0) { fclose(f); return NULL; }
    fseek(f, 0, SEEK_SET);
    unsigned char *b = (unsigned char *)malloc((size_t)sz + 1);
    if (!b) { fclose(f); return NULL; }
    size_t got = sz > 0 ? fread(b, 1, (size_t)sz, f) : 0;
    fclose(f);
    b[got] = 0;
    *len = (int)got;
    return b;
}

static int M27Write(const wchar_t *path, const void *data, int len)
{
    char u8[1200];
    if (!M27Path(path, u8, (int)sizeof(u8))) return 0;
    FILE *f = fopen(u8, "wb");
    if (!f) return 0;
    size_t w = len > 0 ? fwrite(data, 1, (size_t)len, f) : 0;
    fclose(f);
    return (int)w == len;
}

/* 宽字缓冲 */
typedef struct { wchar_t *p; int n, cap; } WB;

static void WbInit(WB *b) { b->p = NULL; b->n = b->cap = 0; }
static void WbFree(WB *b) { free(b->p); b->p = NULL; b->n = b->cap = 0; }

static void WbPut(WB *b, const wchar_t *s, int n)
{
    if (!s || n <= 0) return;
    if (b->n + n + 1 > b->cap)
    {
        int nc = b->cap ? b->cap : 256;
        while (nc < b->n + n + 1) nc *= 2;
        wchar_t *np = (wchar_t *)realloc(b->p, (size_t)nc * sizeof(wchar_t));
        if (!np) return;
        b->p = np; b->cap = nc;
    }
    memcpy(b->p + b->n, s, (size_t)n * sizeof(wchar_t));
    b->n += n;
    b->p[b->n] = 0;
}

static void WbStr(WB *b, const wchar_t *s) { if (s) WbPut(b, s, (int)wcslen(s)); }

static void WbU8n(WB *b, const char *s, int n)
{
    if (!s || n <= 0) return;
    int need = MultiByteToWideChar(CP_UTF8, 0, s, n, NULL, 0);
    if (need <= 0) return;
    wchar_t *t = (wchar_t *)malloc((size_t)need * sizeof(wchar_t));
    if (!t) return;
    MultiByteToWideChar(CP_UTF8, 0, s, n, t, need);
    WbPut(b, t, need);
    free(t);
}

static void WbU8(WB *b, const char *s) { if (s) WbU8n(b, s, U8Len(s)); }

static void WbBytes(WB *b, const unsigned char *p, int n)   /* 原始字节按 UTF-8 解 */
{
    WbU8n(b, (const char *)p, n);
}

static int WbToU8(const WB *b, char *out, int cap)
{
    out[0] = 0;
    if (!b->p || b->n <= 0 || cap < 2) return 0;
    int need = WideCharToMultiByte(CP_UTF8, 0, b->p, b->n, NULL, 0, NULL, NULL);
    if (need <= 0 || need >= cap) return 0;
    WideCharToMultiByte(CP_UTF8, 0, b->p, b->n, out, cap, NULL, NULL);
    out[need] = 0;
    return need;
}

static int WbSave(const WB *b, const wchar_t *path)
{
    if (!b->p || b->n <= 0) return 0;
    int need = WideCharToMultiByte(CP_UTF8, 0, b->p, b->n, NULL, 0, NULL, NULL);
    if (need <= 0) return 0;
    char *u8 = (char *)malloc((size_t)need + 1);
    if (!u8) return 0;
    WideCharToMultiByte(CP_UTF8, 0, b->p, b->n, u8, need, NULL, NULL);
    int ok = M27Write(path, u8, need);
    free(u8);
    return ok;
}

/* 一段宽字按行灌进文档：第一行 14 号加粗当标题，其余 12 号 */
static void WbToDoc(QDoc *d, WB *b)
{
    QDocClear(d);
    if (!b->p || b->n <= 0) return;
    int st = 0, first = 1;
    for (int i = 0; i <= b->n; i++)
    {
        if (i < b->n && b->p[i] != L'\n') continue;
        int len = i - st;
        d->pos = d->anchor = QDocTotal(d);
        if (len > 0) QDocInsert(d, b->p + st, len, first ? 14 : 12, first ? 1 : 0, 0);
        if (i < b->n) QDocSplitPara(d);
        first = 0;
        st = i + 1;
    }
    d->pos = d->anchor = QDocTotal(d);
}

/* 取段落纯文字（跳过图片占位与表格分隔符） */
static void ParaText(const QDoc *d, int i, WB *out)
{
    if (i < 0 || i >= d->npar) return;
    const QPara *p = &d->paras[i];
    for (int j = 0; j < p->nrun; j++)
    {
        const QRun *r = &p->runs[j];
        if (r->kind != 0 || r->len <= 0) continue;
        for (int k = 0; k < r->len; k++)
        {
            wchar_t c = r->text[k];
            if (c == QIMG_CH || c == QCELL_CH) continue;
            WbPut(out, &c, 1);
        }
    }
}

static void WbTrimTail(WB *b)
{
    while (b->n > 0 && (b->p[b->n - 1] == L'\n' || b->p[b->n - 1] == L'\r' || b->p[b->n - 1] == L' '))
        b->p[--b->n] = 0;
}

static void HumanSize(long n, wchar_t *out, int cap)
{
    if (n < 1024) swprintf(out, (size_t)cap, L"%ld B", n);
    else if (n < 1024 * 1024) swprintf(out, (size_t)cap, L"%.1f KB", (double)n / 1024.0);
    else swprintf(out, (size_t)cap, L"%.1f MB", (double)n / 1048576.0);
}

/* ---------------- MIME / 传输编码 ---------------- */

static int MemFind(const unsigned char *b, int n, int from, const char *pat, int pl)
{
    if (pl <= 0) return -1;
    for (int i = from; i + pl <= n; i++)
        if (memcmp(b + i, pat, (size_t)pl) == 0) return i;
    return -1;
}

static int B64v(int c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

static void B64Body(const unsigned char *b, int n, WB *out)
{
    int v = 0, bits = 0, cnt = 0;
    unsigned char *buf = (unsigned char *)malloc((size_t)(n / 4 + 8) * 3 + 8);
    if (!buf) return;
    for (int i = 0; i < n; i++)
    {
        int dd = B64v(b[i]);
        if (dd < 0) { if (b[i] == '=') break; continue; }
        v = (v << 6) | dd;
        bits += 6;
        if (bits >= 8)
        {
            bits -= 8;
            buf[cnt++] = (unsigned char)((v >> bits) & 0xFF);
        }
    }
    WbBytes(out, buf, cnt);
    free(buf);
}

static void QpBody(const unsigned char *b, int n, WB *out)
{
    unsigned char *buf = (unsigned char *)malloc((size_t)n + 8);
    if (!buf) return;
    int cnt = 0;
    for (int i = 0; i < n; i++)
    {
        unsigned c = b[i];
        if (c == '=' && i + 2 < n)
        {
            int h1 = b[i + 1], h2 = b[i + 2];
            int d1 = (h1 >= '0' && h1 <= '9') ? h1 - '0' : (h1 >= 'A' && h1 <= 'F') ? h1 - 'A' + 10 : (h1 >= 'a' && h1 <= 'f') ? h1 - 'a' + 10 : -1;
            int d2 = (h2 >= '0' && h2 <= '9') ? h2 - '0' : (h2 >= 'A' && h2 <= 'F') ? h2 - 'A' + 10 : (h2 >= 'a' && h2 <= 'f') ? h2 - 'a' + 10 : -1;
            if (d1 >= 0 && d2 >= 0) { buf[cnt++] = (unsigned char)(d1 * 16 + d2); i += 2; continue; }
            if (b[i + 1] == '\r' || b[i + 1] == '\n') continue;   /* 软换行 */
        }
        buf[cnt++] = (unsigned char)c;
    }
    WbBytes(out, buf, cnt);
    free(buf);
}

/* RFC2047：=?UTF-8?B?...?= / ?Q?...?= */
static void Rfc2047(const char *s, int n, WB *out)
{
    int i = 0;
    while (i < n)
    {
        if (s[i] == '=' && i + 2 < n && s[i + 1] == '?')
        {
            int c1 = i + 2, c2 = -1;
            for (int j = c1; j < n && j < c1 + 24; j++) if (s[j] == '?') { c2 = j; break; }
            if (c2 > c1 && c2 + 2 < n)
            {
                char enc = s[c2 + 1];
                int p = c2 + 2;
                if (s[p] == '?')
                {
                    int q = p + 1, e2 = -1;
                    for (int j = q; j < n; j++) if (s[j] == '?' && j + 1 < n && s[j + 1] == '=') { e2 = j; break; }
                    if (e2 > q)
                    {
                        if (enc == 'B' || enc == 'b') B64Body((const unsigned char *)s + q, e2 - q, out);
                        else QpBody((const unsigned char *)s + q, e2 - q, out);
                        i = e2 + 2;
                        continue;
                    }
                }
            }
        }
        int kk = 1;
        unsigned char uu = (unsigned char)s[i];
        if ((uu & 0xE0) == 0xC0) kk = 2;
        else if ((uu & 0xF0) == 0xE0) kk = 3;
        else if ((uu & 0xF8) == 0xF0) kk = 4;
        if (i + kk > n) kk = 1;
        WbU8n(out, s + i, kk);        /* 裸 UTF-8 按整字解码，别一字节一字节切 */
        i += kk;
    }
}

/* 头部拆解（含续行折叠还原） */
typedef struct { char name[64]; char *val; } MH;

static int MimeHeaders(const unsigned char *b, int n, MH *h, int max, int *bodyStart)
{
    int i = 0, nh = 0;
    while (i < n)
    {
        int ls = i;
        while (i < n && b[i] != '\r' && b[i] != '\n') i++;
        int le = i;
        /* 只吃掉本行结尾的一个 CRLF，别把紧跟的空行一起吞掉（否则空行判不出头部结束） */
        if (i < n && b[i] == '\r') i++;
        if (i < n && b[i] == '\n') i++;
        if (le == ls) { *bodyStart = i; return nh; }
        int colon = -1;
        for (int j = ls; j < le; j++) if (b[j] == ':') { colon = j; break; }
        if (colon < 0)
        {
            if (nh > 0)
            {
                int pl = U8Len(h[nh - 1].val);
                char *nv = (char *)realloc(h[nh - 1].val, (size_t)pl + (size_t)(le - ls) + 2);
                if (nv)
                {
                    h[nh - 1].val = nv;
                    memcpy(nv + pl, b + ls, (size_t)(le - ls));
                    nv[pl + (le - ls)] = 0;
                }
            }
            continue;
        }
        if (nh >= max) continue;
        int k = 0;
        for (int j = ls; j < colon && k < 63; j++)
            if (b[j] != ' ' && b[j] != '\t') h[nh].name[k++] = (char)b[j];
        h[nh].name[k] = 0;
        int vs = colon + 1;
        while (vs < le && (b[vs] == ' ' || b[vs] == '\t')) vs++;
        h[nh].val = (char *)malloc((size_t)(le - vs) + 1);
        if (!h[nh].val) continue;
        memcpy(h[nh].val, b + vs, (size_t)(le - vs));
        h[nh].val[le - vs] = 0;
        nh++;
    }
    *bodyStart = n;
    return nh;
}

static void MHFre(MH *h, int nh) { for (int i = 0; i < nh; i++) free(h[i].val); }

static char *MHGet(MH *h, int nh, const char *name)
{
    for (int i = 0; i < nh; i++) if (CiEq(h[i].name, name)) return h[i].val;
    return NULL;
}

static void MhParam(const char *v, const char *key, char *out, int cap)
{
    out[0] = 0;
    if (!v) return;
    int kl = U8Len(key);
    for (const char *p = v; *p; p++)
    {
        if (!CiStarts(p, key)) continue;
        const char *q = p + kl;
        while (*q == ' ' || *q == '\t') q++;
        if (*q != '=') continue;
        q++;
        while (*q == ' ' || *q == '\t' || *q == '"') q++;
        int k = 0;
        while (*q && *q != ';' && *q != '"' && *q != '\r' && *q != '\n' && k < cap - 1) out[k++] = *q++;
        out[k] = 0;
        return;
    }
}

/* HTML → 纯文字（没有 text/plain 段时的兜底） */
static void HtmlToText(WB *in, WB *out)
{
    int skip = 0;
    for (int i = 0; i < in->n; i++)
    {
        wchar_t c = in->p[i];
        if (c == L'<')
        {
            int e = -1;
            for (int j = i; j < in->n && j < i + 400; j++) if (in->p[j] == L'>') { e = j; break; }
            if (e < 0) { WbPut(out, &c, 1); continue; }
            wchar_t tag[16];
            int k = 0;
            for (int q = i + 1; q < e && k < 15; q++)
            {
                wchar_t t = in->p[q];
                if (t == L'/' || t == L'!' || t == L'?' || t == L' ') break;
                if (t >= L'A' && t <= L'Z') t = (wchar_t)(t - L'A' + L'a');
                tag[k++] = t;
            }
            tag[k] = 0;
            if (!wcscmp(tag, L"br") || !wcscmp(tag, L"p") || !wcscmp(tag, L"div") ||
                !wcscmp(tag, L"tr") || !wcscmp(tag, L"li") || !wcscmp(tag, L"table") ||
                !wcscmp(tag, L"h1") || !wcscmp(tag, L"h2") || !wcscmp(tag, L"h3"))
                WbPut(out, L"\n", 1);
            if (!wcscmp(tag, L"script") || !wcscmp(tag, L"style")) skip = 1;
            if (!wcscmp(tag, L"/script") || !wcscmp(tag, L"/style")) skip = 0;
            i = e;
            continue;
        }
        if (c == L'&')
        {
            if (i + 4 < in->n && !wcsncmp(in->p + i, L"&amp;", 5)) { WbPut(out, L"&", 1); i += 4; continue; }
            if (i + 3 < in->n && !wcsncmp(in->p + i, L"&lt;", 4)) { WbPut(out, L"<", 1); i += 3; continue; }
            if (i + 3 < in->n && !wcsncmp(in->p + i, L"&gt;", 4)) { WbPut(out, L">", 1); i += 3; continue; }
            if (i + 4 < in->n && !wcsncmp(in->p + i, L"&quot;", 6)) { WbPut(out, L"\"", 1); i += 5; continue; }
            if (i + 5 < in->n && !wcsncmp(in->p + i, L"&nbsp;", 6)) { WbPut(out, L" ", 1); i += 5; continue; }
        }
        if (!skip)
        {
            if (c == L'\r') continue;
            if (c == L'\t') c = L' ';
            WbPut(out, &c, 1);
        }
    }
}

/* ---------------- .eml（2.7 版） ---------------- */

typedef struct {
    WB text;      int haveText;
    WB html;      int haveHtml;
    WB attach;    int attachN;
} EmlAcc;

static void EmlPart(const unsigned char *b, int n, EmlAcc *acc, int depth);

static void EmlBody(const unsigned char *b, int bs, int bn, MH *h, int nh, EmlAcc *acc, int depth)
{
    const char *ctype = MHGet(h, nh, "Content-Type");
    const char *cte = MHGet(h, nh, "Content-Transfer-Encoding");
    const char *disp = MHGet(h, nh, "Content-Disposition");

    char bnd[160];
    MhParam(ctype, "boundary", bnd, (int)sizeof(bnd));
    if (ctype && CiStarts(ctype, "multipart/") && bnd[0] && depth < 8)
    {
        char sep[200];
        snprintf(sep, sizeof(sep), "--%s", bnd);
        int sl = U8Len(sep);
        int i = MemFind(b, bn, bs, sep, sl);
        while (i >= 0)
        {
            int ps = i + sl;
            while (ps < bn && (b[ps] == '\r' || b[ps] == '\n')) ps++;
            int next = MemFind(b, bn, ps, sep, sl);
            int pe = next >= 0 ? next : bn;
            int k = pe;
            while (k > ps && (b[k - 1] == '\r' || b[k - 1] == '\n')) k--;
            if (k > ps) EmlPart(b + ps, k - ps, acc, depth + 1);
            i = next;
        }
        return;
    }

    char fn[256];
    MhParam(disp, "filename", fn, (int)sizeof(fn));
    if (!fn[0]) MhParam(ctype, "name", fn, (int)sizeof(fn));
    int isText = ctype && CiStarts(ctype, "text/") && !CiStarts(ctype, "text/html");
    if (fn[0] || (ctype && !isText && !CiStarts(ctype, "text/html")))
    {
        /* 附件：只登记名字与体积 */
        wchar_t hs[48];
        HumanSize(bn - bs, hs, 48);
        WbStr(&acc->attach, L"附件：");
        if (fn[0]) WbU8(&acc->attach, fn);
        else WbStr(&acc->attach, L"未命名附件");
        WbStr(&acc->attach, L"  ");
        WbPut(&acc->attach, hs, (int)wcslen(hs));
        WbStr(&acc->attach, L"\n");
        acc->attachN++;
        return;
    }

    WB raw;
    WbInit(&raw);
    if (cte && CiStarts(cte, "base64")) B64Body(b + bs, bn - bs, &raw);
    else if (cte && CiStarts(cte, "quoted-printable")) QpBody(b + bs, bn - bs, &raw);
    else WbBytes(&raw, b + bs, bn - bs);

    int isHtml = ctype && CiStarts(ctype, "text/html");
    if (isHtml)
    {
        if (!acc->haveHtml) { acc->html = raw; acc->haveHtml = 1; }
        else WbFree(&raw);
    }
    else
    {
        if (!acc->haveText) { acc->text = raw; acc->haveText = 1; }
        else
        {
            WbStr(&acc->text, L"\n");
            WbPut(&acc->text, raw.p, raw.n);
            WbFree(&raw);
        }
    }
}

static void EmlPart(const unsigned char *b, int n, EmlAcc *acc, int depth)
{
    MH h[64];
    int bs = n;
    int nh = MimeHeaders(b, n, h, 64, &bs);
    EmlBody(b, bs, n, h, nh, acc, depth);
    MHFre(h, nh);
}

int EmlLoad2(QDoc *d, const wchar_t *path)
{
    int n = 0;
    unsigned char *b = M27Read(path, &n);
    if (!b) return 0;
    if (n == 0) { free(b); QDocClear(d); return 1; }

    MH h[64];
    int bs = n;
    int nh = MimeHeaders(b, n, h, 64, &bs);

    EmlAcc acc;
    memset(&acc, 0, sizeof(acc));
    WbInit(&acc.text); WbInit(&acc.html); WbInit(&acc.attach);

    EmlBody(b, bs, n, h, nh, &acc, 0);
    if (!acc.haveText && acc.haveHtml)
    {
        WB t;
        WbInit(&t);
        HtmlToText(&acc.html, &t);
        acc.text = t;
        acc.haveText = 1;
    }

    WB o;
    WbInit(&o);
    const char *subject = MHGet(h, nh, "Subject");
    const char *from = MHGet(h, nh, "From");
    const char *to = MHGet(h, nh, "To");
    const char *cc = MHGet(h, nh, "Cc");
    const char *date = MHGet(h, nh, "Date");

    WbStr(&o, L"主题：");
    if (subject) Rfc2047(subject, U8Len(subject), &o);
    WbStr(&o, L"\n发件人：");
    if (from) Rfc2047(from, U8Len(from), &o);
    if (to && to[0]) { WbStr(&o, L"\n收件人："); Rfc2047(to, U8Len(to), &o); }
    if (cc && cc[0]) { WbStr(&o, L"\n抄送："); Rfc2047(cc, U8Len(cc), &o); }
    if (date && date[0]) { WbStr(&o, L"\n日期："); WbU8(&o, date); }
    WbTrimTail(&o);
    if (acc.haveText && acc.text.n > 0)
    {
        WbTrimTail(&acc.text);
        WbStr(&o, L"\n\n");
        WbPut(&o, acc.text.p, acc.text.n);
    }
    if (acc.attachN > 0)
    {
        wchar_t num[24];
        swprintf(num, 24, L"%d", acc.attachN);
        WbStr(&o, L"\n\n附件（");
        WbPut(&o, num, (int)wcslen(num));
        WbStr(&o, L" 个）\n");
        WbPut(&o, acc.attach.p, acc.attach.n);
    }

    WbToDoc(d, &o);

    WbFree(&o);
    WbFree(&acc.text);
    if (acc.haveHtml) WbFree(&acc.html);
    WbFree(&acc.attach);
    MHFre(h, nh);
    free(b);
    return 1;
}

/* 存：开头几段「主题 / 发件人 / 收件人 / 抄送 / 日期」还原成头，其余当正文 */
int EmlSave2(const QDoc *d, const wchar_t *path)
{
    WB subject, from, to, cc, date, body, line;
    WbInit(&subject); WbInit(&from); WbInit(&to); WbInit(&cc); WbInit(&date);
    WbInit(&body); WbInit(&line);

    int head = 1;
    for (int i = 0; i < d->npar; i++)
    {
        line.n = 0;
        ParaText(d, i, &line);
        if (head)
        {
            const wchar_t *tags[5] = { L"主题：", L"发件人：", L"收件人：", L"抄送：", L"日期：" };
            WB *dsts[5] = { &subject, &from, &to, &cc, &date };
            int hit = 0;
            for (int k = 0; k < 5; k++)
            {
                int tl = (int)wcslen(tags[k]);
                if (line.n >= tl && !wcsncmp(line.p, tags[k], (size_t)tl))
                {
                    dsts[k]->n = 0;
                    WbPut(dsts[k], line.p + tl, line.n - tl);
                    hit = 1;
                    break;
                }
            }
            if (hit) continue;
            if (line.n == 0) continue;
            head = 0;
        }
        /* 附件清单段不写回（附件本体已丢，写回去反而假） */
        if (line.n >= 2 && (!wcsncmp(line.p, L"附件", 2))) continue;
        WbPut(&body, line.p, line.n);
        if (i + 1 < d->npar) WbStr(&body, L"\r\n");
    }

    WB o;
    WbInit(&o);
    WbStr(&o, L"MIME-Version: 1.0\r\n");
    WbStr(&o, L"Content-Type: text/plain; charset=UTF-8\r\n");
    WbStr(&o, L"Content-Transfer-Encoding: 8bit\r\n");
    WbStr(&o, L"Subject: "); WbPut(&o, subject.p, subject.n); WbStr(&o, L"\r\n");
    if (from.n) { WbStr(&o, L"From: "); WbPut(&o, from.p, from.n); WbStr(&o, L"\r\n"); }
    if (to.n) { WbStr(&o, L"To: "); WbPut(&o, to.p, to.n); WbStr(&o, L"\r\n"); }
    if (cc.n) { WbStr(&o, L"Cc: "); WbPut(&o, cc.p, cc.n); WbStr(&o, L"\r\n"); }
    if (date.n) { WbStr(&o, L"Date: "); WbPut(&o, date.p, date.n); WbStr(&o, L"\r\n"); }
    WbStr(&o, L"\r\n");
    if (body.n) WbPut(&o, body.p, body.n);
    WbStr(&o, L"\r\n");

    int ok = WbSave(&o, path);
    WbFree(&o);
    WbFree(&subject); WbFree(&from); WbFree(&to); WbFree(&cc); WbFree(&date);
    WbFree(&body); WbFree(&line);
    return ok;
}

/* ---------------- Outlook .msg（只读） ---------------- */

static int MsgStream(Cfb *c, const wchar_t *name, char **out)
{
    int n = 0;
    unsigned char *b = CfbStreamByName(c, name, &n);
    if (!b || n <= 0) { free(b); return 0; }
    char *s = (char *)malloc((size_t)n + 1);
    if (!s) { free(b); return 0; }
    memcpy(s, b, (size_t)n);
    s[n] = 0;
    free(b);
    *out = s;
    return 1;
}

int MsgLoad(QDoc *d, const wchar_t *path)
{
#ifdef _WIN32
    Cfb *c = CfbOpen(path);
#else
    char u8p[1200];
    if (!M27Path(path, u8p, (int)sizeof(u8p))) return 0;
    Cfb *c = CfbOpen(u8p);
#endif
    if (!c) return 0;

    char *subject = NULL, *body = NULL, *html = NULL, *from = NULL, *fromMail = NULL;
    char *to = NULL, *cc = NULL;
    MsgStream(c, L"__substg1.0_0037", &subject);
    MsgStream(c, L"__substg1.0_1000", &body);
    MsgStream(c, L"__substg1.0_1013", &html);
    MsgStream(c, L"__substg1.0_0C1A", &from);
    MsgStream(c, L"__substg1.0_0C1F", &fromMail);
    MsgStream(c, L"__substg1.0_0E04", &to);
    MsgStream(c, L"__substg1.0_0E03", &cc);

    WB o, bt, hb, at;
    WbInit(&o); WbInit(&bt); WbInit(&hb); WbInit(&at);

    WbStr(&o, L"主题："); if (subject) WbU8(&o, subject);
    WbStr(&o, L"\n发件人："); if (from) WbU8(&o, from);
    if (fromMail && fromMail[0]) { WbStr(&o, L" <"); WbU8(&o, fromMail); WbStr(&o, L">"); }
    if (to && to[0]) { WbStr(&o, L"\n收件人："); WbU8(&o, to); }
    if (cc && cc[0]) { WbStr(&o, L"\n抄送："); WbU8(&o, cc); }

    if (body && body[0]) WbU8(&bt, body);
    else if (html && html[0]) { WbU8(&hb, html); HtmlToText(&hb, &bt); }
    if (bt.n) { WbStr(&o, L"\n\n"); WbPut(&o, bt.p, bt.n); }

    /* 附件：按流名 3707（文件名）登记，3704（数据）报体积 */
    int na = 0, cn = CfbCount(c);
    for (int i = 0; i < cn; i++)
    {
        const wchar_t *nm = CfbName(c, i);
        if (!nm || !wcsstr(nm, L"_3707")) continue;
        int n2 = 0;
        unsigned char *b2 = CfbStream(c, i, &n2);
        if (!b2 || n2 <= 0) { free(b2); continue; }
        WbStr(&at, L"附件：");
        WbU8n(&at, (const char *)b2, n2);
        WbStr(&at, L"\n");
        free(b2);
        na++;
    }
    /* 体积按流顺序和上面的名字配对，拼成「附件：名字  体积」一行 */
    {
        long szs[64]; int ns = 0;
        for (int i = 0; i < cn && ns < 64; i++)
        {
            const wchar_t *nm = CfbName(c, i);
            if (!nm || !wcsstr(nm, L"_3704")) continue;
            szs[ns++] = (long)CfbSize(c, i);
        }
        if (ns > 0)
        {
            /* at 里是若干「附件：名字\n」，把体积补到对应行尾 */
            WB fixed; WbInit(&fixed);
            int li = 0, k = 0;
            for (int i = 0; i <= at.n; i++)
            {
                if (i < at.n && at.p[i] != L'\n') continue;
                WbPut(&fixed, at.p + li, i - li);
                if (k < ns)
                {
                    wchar_t hs[48]; HumanSize(szs[k++], hs, 48);
                    WbStr(&fixed, L"  "); WbPut(&fixed, hs, (int)wcslen(hs));
                }
                if (i < at.n) WbStr(&fixed, L"\n");
                li = i + 1;
            }
            WbFree(&at); at = fixed;
        }
    }
    if (na > 0)
    {
        wchar_t num[24];
        swprintf(num, 24, L"%d", na);
        WbStr(&o, L"\n\n附件（"); WbPut(&o, num, (int)wcslen(num)); WbStr(&o, L" 个）\n");
        WbPut(&o, at.p, at.n);
    }

    WbToDoc(d, &o);

    WbFree(&o); WbFree(&bt); WbFree(&hb); WbFree(&at);
    free(subject); free(body); free(html); free(from); free(fromMail); free(to); free(cc);
    CfbClose(c);
    return 1;
}

/* ---------------- 日历 .ics ---------------- */

static void IcsStamp(const char *v, WB *out)
{
    if (!v || U8Len(v) < 8) { if (v) WbU8(out, v); return; }
    WbU8(out, (char[]){ v[0], v[1], v[2], v[3], 0 });
    WbStr(out, L"-");
    WbU8(out, (char[]){ v[4], v[5], 0 });
    WbStr(out, L"-");
    WbU8(out, (char[]){ v[6], v[7], 0 });
    if (U8Len(v) >= 15 && (v[8] == 'T' || v[8] == 't'))
    {
        WbStr(out, L" ");
        WbU8(out, (char[]){ v[9], v[10], 0 });
        WbStr(out, L":");
        WbU8(out, (char[]){ v[11], v[12], 0 });
    }
}

/* ICS 转义还原：\n \; \, \\ */
static void IcsUnescape(const char *s, int n, WB *out)
{
    for (int i = 0; i < n; i++)
    {
        if (s[i] == '\\' && i + 1 < n)
        {
            char c = s[i + 1];
            if (c == 'n' || c == 'N') { WbPut(out, L"\n", 1); i++; continue; }
            if (c == ',' ) { WbPut(out, L",", 1); i++; continue; }
            if (c == ';' ) { WbPut(out, L";", 1); i++; continue; }
            if (c == '\\') { WbPut(out, L"\\", 1); i++; continue; }
        }
        int k = 1;
        unsigned char u = (unsigned char)s[i];
        if ((u & 0xE0) == 0xC0) k = 2;
        else if ((u & 0xF0) == 0xE0) k = 3;
        else if ((u & 0xF8) == 0xF0) k = 4;
        if (i + k > n) k = 1;
        WbU8n(out, s + i, k);
        i += k - 1;
    }
}

/* 取一行里的键名 + 值的字节 */
static int LineSplit(const WB *line, char *key, int kc, char *val, int vc)
{
    int ke = line->n, fidx = -1;
    for (int j = 0; j < line->n; j++)
    {
        if (line->p[j] == L';' && ke == line->n) ke = j;
        if (line->p[j] == L':' && fidx < 0) { fidx = j; if (ke == line->n) ke = j; break; }
    }
    if (fidx < 0) return 0;
    int kk = 0;
    for (int j = 0; j < ke && kk < kc - 1; j++)
    {
        wchar_t c = line->p[j];
        if (c >= L'a' && c <= L'z') c = (wchar_t)(c - L'a' + L'A');   /* 转大写 */
        key[kk++] = (char)((c < 128) ? c : '?');
    }
    key[kk] = 0;
    val[0] = 0;
    if (fidx + 1 < line->n)
    {
        WB t;
        WbInit(&t);
        WbPut(&t, line->p + fidx + 1, line->n - fidx - 1);
        WbToU8(&t, val, vc);
        WbFree(&t);
    }
    return 1;
}

static void VcUnescape(const char *s, int n, WB *out)
{
    for (int i = 0; i < n; i++)
    {
        if (s[i] == '\\' && i + 1 < n)
        {
            char c = s[i + 1];
            if (c == 'n' || c == 'N') { WbPut(out, L"\n", 1); i++; continue; }
            if (c == ',' || c == ';') { WbPut(out, L",", 1); i++; continue; }
            if (c == '\\') { WbPut(out, L"\\", 1); i++; continue; }
        }
        int k = 1;
        unsigned char u = (unsigned char)s[i];
        if ((u & 0xE0) == 0xC0) k = 2;
        else if ((u & 0xF0) == 0xE0) k = 3;
        else if ((u & 0xF8) == 0xF0) k = 4;
        if (i + k > n) k = 1;
        WbU8n(out, s + i, k);
        i += k - 1;
    }
}

/* 折行还原（RFC 5545 / vCard 通用） */
static void UnfoldAll(const unsigned char *b, int n, WB *flat)
{
    int i = 0, nl = 0;
    while (i < n)
    {
        int ls = i;
        while (i < n && b[i] != '\r' && b[i] != '\n') i++;
        int le = i;
        while (i < n && (b[i] == '\r' || b[i] == '\n')) i++;
        if (le == ls) continue;
        if ((b[ls] == ' ' || b[ls] == '\t') && nl > 0)
        {
            flat->n--;
            WbU8n(flat, (const char *)b + ls + 1, le - ls - 1);
        }
        else
        {
            if (nl > 0) WbStr(flat, L"\n");
            WbU8n(flat, (const char *)b + ls, le - ls);
        }
        nl++;
    }
}

typedef struct {
    WB summary, start, end, loc, org, att, rrule, status, desc, uid, cats;
    int todo, any;
} Ev;

static void EvInit(Ev *e)
{
    WbInit(&e->summary); WbInit(&e->start); WbInit(&e->end); WbInit(&e->loc);
    WbInit(&e->org); WbInit(&e->att); WbInit(&e->rrule); WbInit(&e->status);
    WbInit(&e->desc); WbInit(&e->uid); WbInit(&e->cats);
    e->todo = 0; e->any = 0;
}

static void EvFree(Ev *e)
{
    WbFree(&e->summary); WbFree(&e->start); WbFree(&e->end); WbFree(&e->loc);
    WbFree(&e->org); WbFree(&e->att); WbFree(&e->rrule); WbFree(&e->status);
    WbFree(&e->desc); WbFree(&e->uid); WbFree(&e->cats);
}

static void EvFlush(Ev *e, WB *out, int *n)
{
    if (!e->any) return;
    if (*n > 0) WbStr(out, L"\n");
    (*n)++;
    WbStr(out, e->todo ? L"待办：" : L"日程：");
    WbPut(out, e->summary.p, e->summary.n);
    if (e->start.n) { WbStr(out, e->todo ? L"\n到期：" : L"\n开始："); WbPut(out, e->start.p, e->start.n); }
    else if (e->todo && e->end.n) { WbStr(out, L"\n到期："); WbPut(out, e->end.p, e->end.n); }
    if (e->end.n && !(e->todo && !e->start.n)) { WbStr(out, L"\n结束："); WbPut(out, e->end.p, e->end.n); }
    if (e->loc.n) { WbStr(out, L"\n地点："); WbPut(out, e->loc.p, e->loc.n); }
    if (e->org.n) { WbStr(out, L"\n组织："); WbPut(out, e->org.p, e->org.n); }
    if (e->att.n) { WbStr(out, L"\n参与人："); WbPut(out, e->att.p, e->att.n); }
    if (e->rrule.n) { WbStr(out, L"\n重复："); WbPut(out, e->rrule.p, e->rrule.n); }
    if (e->status.n) { WbStr(out, L"\n状态："); WbPut(out, e->status.p, e->status.n); }
    if (e->cats.n) { WbStr(out, L"\n类别："); WbPut(out, e->cats.p, e->cats.n); }
    if (e->uid.n) { WbStr(out, L"\n编号："); WbPut(out, e->uid.p, e->uid.n); }
    if (e->desc.n)
    {
        WbStr(out, L"\n说明：");
        int st = 0;
        for (int i = 0; i <= e->desc.n; i++)
        {
            if (i < e->desc.n && e->desc.p[i] != L'\n') continue;
            if (i > st) WbPut(out, e->desc.p + st, i - st);
            if (i < e->desc.n) WbStr(out, L"\n  ");
            st = i + 1;
        }
    }
    WbStr(out, L"\n");
}

int IcsLoad(QDoc *d, const wchar_t *path)
{
    int n = 0;
    unsigned char *b = M27Read(path, &n);
    if (!b) return 0;

    WB flat, out, line, u;
    WbInit(&flat); WbInit(&out); WbInit(&line); WbInit(&u);
    UnfoldAll(b, n, &flat);
    free(b);

    Ev e;
    EvInit(&e);
    int inEv = 0, cnt = 0;
    char key[64], val[1024];

    int st = 0;
    for (int i = 0; i <= flat.n; i++)
    {
        if (i < flat.n && flat.p[i] != L'\n') continue;
        line.n = 0;
        if (i > st) WbPut(&line, flat.p + st, i - st);
        st = i + 1;
        if (line.n == 0) continue;
        if (!LineSplit(&line, key, 64, val, (int)sizeof(val))) continue;
        int vl = U8Len(val);

        if (!strcmp(key, "BEGIN"))
        {
            if (!strncmp(val, "VEVENT", 6) || !strncmp(val, "VTODO", 5))
            {
                EvFree(&e); EvInit(&e);
                e.todo = (val[1] == 'T' && val[2] == 'O' && val[3] == 'D');   /* V T O D O */   /* VTODO：V T O D O */
                inEv = 1;
            }
            continue;
        }
        if (!strcmp(key, "END"))
        {
            if (inEv && (!strncmp(val, "VEVENT", 6) || !strncmp(val, "VTODO", 5)))
            {
                EvFlush(&e, &out, &cnt);
                EvFree(&e); EvInit(&e);
                inEv = 0;
            }
            continue;
        }
        if (!inEv) continue;

        if (!strcmp(key, "SUMMARY") || !strcmp(key, "LOCATION") || !strcmp(key, "DESCRIPTION") ||
            !strcmp(key, "ORGANIZER") || !strcmp(key, "ATTENDEE") || !strcmp(key, "CATEGORIES"))
        {
            u.n = 0;
            IcsUnescape(val, vl, &u);
            WB *dst;
            if (!strcmp(key, "SUMMARY")) dst = &e.summary;
            else if (!strcmp(key, "LOCATION")) dst = &e.loc;
            else if (!strcmp(key, "DESCRIPTION")) dst = &e.desc;
            else if (!strcmp(key, "ORGANIZER")) dst = &e.org;
            else if (!strcmp(key, "ATTENDEE")) dst = &e.att;
            else dst = &e.cats;

            if ((!strcmp(key, "ATTENDEE") || !strcmp(key, "CATEGORIES")) && dst->n) WbStr(dst, L"; ");
            else if (!strcmp(key, "DESCRIPTION") && dst->n) WbStr(dst, L"\n");
            if ((!strcmp(key, "ATTENDEE") || !strcmp(key, "ORGANIZER")) && u.n > 7 && !wcsncmp(u.p, L"mailto:", 7))
                WbPut(dst, u.p + 7, u.n - 7);
            else WbPut(dst, u.p, u.n);
            e.any = 1;
            continue;
        }
        if (!strcmp(key, "DTSTART") || !strcmp(key, "DTEND") || !strcmp(key, "DUE"))
        {
            IcsStamp(val, (!strcmp(key, "DTSTART")) ? &e.start : &e.end);
            e.any = 1;
            continue;
        }
        if (!strcmp(key, "RRULE")) { WbU8(&e.rrule, val); e.any = 1; continue; }
        if (!strcmp(key, "STATUS")) { WbU8(&e.status, val); e.any = 1; continue; }
        if (!strcmp(key, "UID")) { WbU8(&e.uid, val); e.any = 1; continue; }
    }

    if (inEv) { EvFlush(&e, &out, &cnt); EvFree(&e); EvInit(&e); }

    WbToDoc(d, &out);
    WbFree(&flat); WbFree(&out); WbFree(&line); WbFree(&u);
    EvFree(&e);
    return cnt > 0;
}

/* "2026-12-25 10:00" → "20261225T100000" */
static void IcsBack(const wchar_t *s, int n, char *out, int cap)
{
    out[0] = 0;
    char d[40];
    int k = 0;
    for (int i = 0; i < n && k < 39; i++) if (s[i] >= L'0' && s[i] <= L'9') d[k++] = (char)s[i];
    d[k] = 0;
    if (k < 8) return;
    char ymd[9];
    memcpy(ymd, d, 8);
    ymd[8] = 0;
    if (k >= 14) snprintf(out, (size_t)cap, "%sT%.6s", ymd, d + 8);
    else if (k >= 12) snprintf(out, (size_t)cap, "%sT%.4s00", ymd, d + 8);
    else snprintf(out, (size_t)cap, "%s", ymd);
}

/* 取「标签：值」的值，按宽字比较，避开 UTF-8 字节偏移 */
static int TakeW(const WB *t, const wchar_t *tag, WB *val)
{
    int tl = (int)wcslen(tag);
    if (!t->p || t->n < tl) return 0;
    if (wcsncmp(t->p, tag, (size_t)tl) != 0) return 0;
    val->n = 0;
    WbPut(val, t->p + tl, t->n - tl);
    return 1;
}

int IcsSave(const QDoc *d, const wchar_t *path)
{
    WB o, t, v, tmp;
    WbInit(&o); WbInit(&t); WbInit(&v); WbInit(&tmp);
    WbStr(&o, L"BEGIN:VCALENDAR\r\nVERSION:2.0\r\nPRODID:-//Quiddre Officer//QO 2.7//CN\r\nCALSCALE:GREGORIAN\r\n");

    char startv[32] = { 0 }, endv[32] = { 0 }, locv[512] = { 0 }, rrule[256] = { 0 }, statusv[64] = { 0 };
    char uidv[128] = { 0 }, *summary = NULL, *desc = NULL, *attv = NULL;
    int inEv = 0, evN = 0, vtodo = 0;

    for (int i = 0; i <= d->npar; i++)
    {
        t.n = 0;
        if (i < d->npar) ParaText(d, i, &t);
        int newEv = 0;
        if (t.n >= 3 && (!wcsncmp(t.p, L"日程：", 3) || !wcsncmp(t.p, L"待办：", 3))) newEv = 1;

        if ((newEv || i == d->npar) && inEv)
        {
            char now[32];
            time_t tt = time(NULL);
            struct tm tmv;
            memset(&tmv, 0, sizeof(tmv));
#ifdef _WIN32
            localtime_s(&tmv, &tt);
#else
            localtime_r(&tt, &tmv);
#endif
            snprintf(now, sizeof(now), "%04d%02d%02dT%02d%02d%02d",
                     tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday,
                     tmv.tm_hour, tmv.tm_min, tmv.tm_sec);
            evN++;
            char uid[160];
            if (uidv[0]) snprintf(uid, sizeof(uid), "%s", uidv);
            else snprintf(uid, sizeof(uid), "qo-%s-%03d@quiddre", now, evN);

            WbStr(&o, vtodo ? L"BEGIN:VTODO\r\nUID:" : L"BEGIN:VEVENT\r\nUID:"); WbU8(&o, uid);
            WbStr(&o, L"\r\nDTSTAMP:"); WbU8(&o, now);
            if (vtodo)
            {
                /* 待办只写 DUE：，不写 DTSTART/DTEND */
                const char *due = endv[0] ? endv : startv;
                if (due[0]) { WbStr(&o, L"\r\nDUE:"); WbU8(&o, due); }
            }
            else
            {
                if (!startv[0] && endv[0]) { snprintf(startv, sizeof(startv), "%s", endv); endv[0] = 0; }
                WbStr(&o, L"\r\nDTSTART:"); WbU8(&o, startv[0] ? startv : "19700101");
                if (endv[0]) { WbStr(&o, L"\r\nDTEND:"); WbU8(&o, endv); }
            }
            WbStr(&o, L"\r\nSUMMARY:"); if (summary) WbU8(&o, summary);
            if (locv[0]) { WbStr(&o, L"\r\nLOCATION:"); WbU8(&o, locv); }
            if (attv)
            {
                /* 参与人可能是一串「a; b」，逐个拆成 ATTENDEE 行（RFC 5545 一个属性一个人） */
                const char *p0 = attv;
                while (p0 && *p0)
                {
                    const char *semi = strstr(p0, "; ");
                    int ln = semi ? (int)(semi - p0) : (int)strlen(p0);
                    if (ln > 0) { WbStr(&o, L"\r\nATTENDEE:"); WbU8n(&o, p0, ln); }
                    if (!semi) break;
                    p0 = semi + 2;
                }
            }
            if (rrule[0]) { WbStr(&o, L"\r\nRRULE:"); WbU8(&o, rrule); }
            if (statusv[0]) { WbStr(&o, L"\r\nSTATUS:"); WbU8(&o, statusv); }
            if (desc) { WbStr(&o, L"\r\nDESCRIPTION:"); WbU8(&o, desc); }
            WbStr(&o, vtodo ? L"\r\nEND:VTODO\r\n" : L"\r\nEND:VEVENT\r\n");
            inEv = 0;
        }

        if (newEv)
        {
            inEv = 1;
            vtodo = (t.n >= 3 && !wcsncmp(t.p, L"待办：", 3));
            startv[0] = endv[0] = locv[0] = rrule[0] = statusv[0] = uidv[0] = 0;
            free(summary); summary = NULL;
            free(desc); desc = NULL;
            free(attv); attv = NULL;
            WB wv;
            WbInit(&wv);
            WbPut(&wv, t.p + 3, t.n - 3);
            summary = (char *)malloc((size_t)wv.n * 4 + 4);
            if (summary) { summary[0] = 0; WbToU8(&wv, summary, (int)(wv.n * 4 + 4)); }
            WbFree(&wv);
            continue;
        }
        if (!inEv) continue;

        v.n = 0;
        if (TakeW(&t, L"开始：", &v)) IcsBack(v.p, v.n, startv, (int)sizeof(startv));
        else if (TakeW(&t, L"结束：", &v)) IcsBack(v.p, v.n, endv, (int)sizeof(endv));
        else if (TakeW(&t, L"到期：", &v)) IcsBack(v.p, v.n, endv, (int)sizeof(endv));
        else if (TakeW(&t, L"地点：", &v)) { locv[0] = 0; if (v.n) WbToU8(&v, locv, (int)sizeof(locv)); }
        else if (TakeW(&t, L"重复：", &v)) { rrule[0] = 0; if (v.n) WbToU8(&v, rrule, (int)sizeof(rrule)); }
        else if (TakeW(&t, L"状态：", &v)) { statusv[0] = 0; if (v.n) WbToU8(&v, statusv, (int)sizeof(statusv)); }
        else if (TakeW(&t, L"编号：", &v)) { uidv[0] = 0; if (v.n) WbToU8(&v, uidv, (int)sizeof(uidv)); }
        else if (TakeW(&t, L"组织：", &v))
        {
            free(attv); attv = NULL;
            if (v.n) { attv = (char *)malloc((size_t)v.n * 4 + 8); if (attv) { attv[0] = 0; WbToU8(&v, attv, (int)(v.n * 4 + 8)); } }
        }
        else if (TakeW(&t, L"参与人：", &v))
        {
            /* 参与人可能是「a; b」，逐个人拆成多条 ATTENDEE，这里只留第一个，其余的写进说明后 */
            if (v.n) { attv = (char *)realloc(attv, (size_t)v.n * 4 + 8); if (attv) { attv[0] = 0; WbToU8(&v, attv, (int)(v.n * 4 + 8)); } }
        }
        else if (TakeW(&t, L"说明：", &v))
        {
            free(desc);
            desc = (char *)malloc((size_t)v.n * 4 + 8);
            if (desc) { desc[0] = 0; if (v.n) WbToU8(&v, desc, (int)(v.n * 4 + 8)); }
        }
        else if (desc && t.n > 1 && t.p[0] == L' ' && !wcsncmp(t.p, L"  ", 2))   /* 说明续行 */
        {
            WB cont;
            WbInit(&cont);
            WbPut(&cont, t.p + 2, t.n - 2);
            char c8[1024];
            c8[0] = 0;
            WbToU8(&cont, c8, (int)sizeof(c8));
            WbFree(&cont);
            int dl = U8Len(desc), el = U8Len(c8);
            char *nv = (char *)realloc(desc, (size_t)(dl + el + 4));
            if (nv)
            {
                desc = nv;
                desc[dl] = '\\'; desc[dl + 1] = 'n';
                memcpy(desc + dl + 2, c8, (size_t)el);
                desc[dl + el + 2] = 0;
            }
        }
    }
    WbStr(&o, L"END:VCALENDAR\r\n");
    free(summary); free(desc); free(attv);

    int ok = evN > 0 ? WbSave(&o, path) : 0;
    WbFree(&o); WbFree(&t); WbFree(&v); WbFree(&tmp);
    return ok;
}

/* ---------------- 名片 .vcf ---------------- */

typedef struct {
    WB fn, org, title, note, url, tel, email, adr;
    int any;
} Card;

static void CardInit(Card *c)
{
    WbInit(&c->fn); WbInit(&c->org); WbInit(&c->title); WbInit(&c->note);
    WbInit(&c->url); WbInit(&c->tel); WbInit(&c->email); WbInit(&c->adr);
    c->any = 0;
}

static void CardFree(Card *c)
{
    WbFree(&c->fn); WbFree(&c->org); WbFree(&c->title); WbFree(&c->note);
    WbFree(&c->url); WbFree(&c->tel); WbFree(&c->email); WbFree(&c->adr);
}

static void CardFlush(Card *c, WB *out, int *n)
{
    if (!c->any) return;
    if (*n > 0) WbStr(out, L"\n");
    (*n)++;
    WbStr(out, L"姓名："); WbPut(out, c->fn.p, c->fn.n);
    if (c->org.n) { WbStr(out, L"\n单位："); WbPut(out, c->org.p, c->org.n); }
    if (c->title.n) { WbStr(out, L"\n职务："); WbPut(out, c->title.p, c->title.n); }
    if (c->tel.n) { WbStr(out, L"\n电话："); WbPut(out, c->tel.p, c->tel.n); }
    if (c->email.n) { WbStr(out, L"\n邮箱："); WbPut(out, c->email.p, c->email.n); }
    if (c->url.n) { WbStr(out, L"\n网址："); WbPut(out, c->url.p, c->url.n); }
    if (c->adr.n) { WbStr(out, L"\n地址："); WbPut(out, c->adr.p, c->adr.n); }
    if (c->note.n) { WbStr(out, L"\n备注："); WbPut(out, c->note.p, c->note.n); }
    WbStr(out, L"\n");
}

int VcfLoad(QDoc *d, const wchar_t *path)
{
    int n = 0;
    unsigned char *b = M27Read(path, &n);
    if (!b) return 0;

    WB flat, out, line, u;
    WbInit(&flat); WbInit(&out); WbInit(&line); WbInit(&u);
    UnfoldAll(b, n, &flat);
    free(b);

    Card c;
    CardInit(&c);
    int inCard = 0, cnt = 0;
    char key[64], val[1024];

    int st = 0;
    for (int i = 0; i <= flat.n; i++)
    {
        if (i < flat.n && flat.p[i] != L'\n') continue;
        line.n = 0;
        if (i > st) WbPut(&line, flat.p + st, i - st);
        st = i + 1;
        if (line.n == 0) continue;
        if (!LineSplit(&line, key, 64, val, (int)sizeof(val))) continue;
        int vl = U8Len(val);

        if (!strcmp(key, "BEGIN")) { if (!strncmp(val, "VCARD", 5)) { CardFree(&c); CardInit(&c); inCard = 1; } continue; }
        if (!strcmp(key, "END")) { if (inCard && !strncmp(val, "VCARD", 5)) { CardFlush(&c, &out, &cnt); CardFree(&c); CardInit(&c); inCard = 0; } continue; }
        if (!inCard) continue;

        if (!strcmp(key, "FN") || !strcmp(key, "ORG") || !strcmp(key, "TITLE") || !strcmp(key, "NOTE") ||
            !strcmp(key, "URL") || !strcmp(key, "TEL") || !strcmp(key, "EMAIL") || !strcmp(key, "ADR") || !strcmp(key, "N"))
        {
            u.n = 0;
            if (!strcmp(key, "ADR"))
            {
                /* 结构是 邮政地址;扩展;街道;城市;省;邮编;国家，空段直接丢掉，别留 ";;" */
                char ad[1024];
                int kk = 0, pend = 0;
                for (int j = 0; j <= vl && kk < 1020; j++)
                {
                    char ch = (j < vl) ? val[j] : ';';
                    if (ch == ';')
                    {
                        if (j == vl) continue;
                        if (pend) { if (kk < 1020) ad[kk++] = ','; pend = 0; }
                    }
                    else { ad[kk++] = ch; pend = 1; }
                }
                ad[kk] = 0;
                VcUnescape(ad, kk, &u);
            }
            else VcUnescape(val, vl, &u);

            WB *dst;
            if (!strcmp(key, "FN")) dst = &c.fn;
            else if (!strcmp(key, "N")) dst = &c.fn;
            else if (!strcmp(key, "ORG")) dst = &c.org;
            else if (!strcmp(key, "TITLE")) dst = &c.title;
            else if (!strcmp(key, "NOTE")) dst = &c.note;
            else if (!strcmp(key, "URL")) dst = &c.url;
            else if (!strcmp(key, "TEL")) dst = &c.tel;
            else if (!strcmp(key, "EMAIL")) dst = &c.email;
            else dst = &c.adr;

            if (!strcmp(key, "N") && c.fn.n) { c.any = 1; continue; }   /* 已有 FN 就忽略 N */
            if ((!strcmp(key, "TEL") || !strcmp(key, "EMAIL") || !strcmp(key, "ADR")) && dst->n) WbStr(dst, L"；");
            WbPut(dst, u.p, u.n);
            c.any = 1;
            continue;
        }
    }
    if (inCard) { CardFlush(&c, &out, &cnt); }

    WbToDoc(d, &out);
    WbFree(&flat); WbFree(&out); WbFree(&line); WbFree(&u);
    CardFree(&c);
    return cnt > 0;
}

/* 名片里多个电话/邮箱用「；」隔开，写回时一条一行 */
static void WbLines(WB *o, const wchar_t *tag, const char *v)
{
    if (!v || !v[0]) return;
    const char *p0 = v;
    while (p0 && *p0)
    {
        const char *sep = strstr(p0, "；");
        int sepl = 3;
        if (!sep) { sep = strstr(p0, ";"); sepl = 1; }
        int ln = sep ? (int)(sep - p0) : (int)strlen(p0);
        while (ln > 0 && p0[ln - 1] == ' ') ln--;
        if (ln > 0) { WbStr(o, L"\r\n"); WbStr(o, tag); WbU8n(o, p0, ln); }
        if (!sep) break;
        p0 = sep + sepl;
        while (*p0 == ' ') p0++;
    }
}

int VcfSave(const QDoc *d, const wchar_t *path)
{
    WB o, t, v;
    WbInit(&o); WbInit(&t); WbInit(&v);

    char fnv[512] = { 0 }, orgv[512] = { 0 }, ttlv[256] = { 0 }, notev[1024] = { 0 };
    char urlu[512] = { 0 }, adrv[512] = { 0 }, telv[512] = { 0 }, mailv[512] = { 0 };
    int inCard = 0, cards = 0;

    for (int i = 0; i <= d->npar; i++)
    {
        t.n = 0;
        if (i < d->npar) ParaText(d, i, &t);
        int newCard = (t.n >= 3 && !wcsncmp(t.p, L"姓名：", 3));

        if ((newCard || i == d->npar) && inCard)
        {
            cards++;
            WbStr(&o, L"FN:"); WbU8(&o, fnv);
            WbStr(&o, L"\r\nN:"); WbU8(&o, fnv);
            if (orgv[0]) { WbStr(&o, L"\r\nORG:"); WbU8(&o, orgv); }
            if (ttlv[0]) { WbStr(&o, L"\r\nTITLE:"); WbU8(&o, ttlv); }
            WbLines(&o, L"TEL:", telv);
            WbLines(&o, L"EMAIL:", mailv);
            if (adrv[0])
            {
                char ad2[600]; int k2 = 0;
                for (int j = 0; adrv[j] && k2 < 598; j++) ad2[k2++] = (adrv[j] == ',') ? ';' : adrv[j];
                ad2[k2] = 0;
                WbStr(&o, L"\r\nADR:"); WbU8(&o, ad2);
            }
            if (urlu[0]) { WbStr(&o, L"\r\nURL:"); WbU8(&o, urlu); }
            if (notev[0]) { WbStr(&o, L"\r\nNOTE:"); WbU8(&o, notev); }
            WbStr(&o, L"\r\nEND:VCARD\r\n");
            inCard = 0;
            fnv[0] = orgv[0] = ttlv[0] = notev[0] = urlu[0] = adrv[0] = telv[0] = mailv[0] = 0;
        }
        if (newCard)
        {
            WbStr(&o, L"BEGIN:VCARD\r\nVERSION:3.0\r\n");
            inCard = 1;
            v.n = 0;
            WbPut(&v, t.p + 3, t.n - 3);
            fnv[0] = 0;
            if (v.n) WbToU8(&v, fnv, (int)sizeof(fnv));
            continue;
        }
        if (!inCard) continue;

        if (TakeW(&t, L"单位：", &v)) { orgv[0] = 0; if (v.n) WbToU8(&v, orgv, (int)sizeof(orgv)); }
        else if (TakeW(&t, L"职务：", &v)) { ttlv[0] = 0; if (v.n) WbToU8(&v, ttlv, (int)sizeof(ttlv)); }
        else if (TakeW(&t, L"电话：", &v)) { telv[0] = 0; if (v.n) WbToU8(&v, telv, (int)sizeof(telv)); }
        else if (TakeW(&t, L"邮箱：", &v)) { mailv[0] = 0; if (v.n) WbToU8(&v, mailv, (int)sizeof(mailv)); }
        else if (TakeW(&t, L"地址：", &v)) { adrv[0] = 0; if (v.n) WbToU8(&v, adrv, (int)sizeof(adrv)); }
        else if (TakeW(&t, L"网址：", &v)) { urlu[0] = 0; if (v.n) WbToU8(&v, urlu, (int)sizeof(urlu)); }
        else if (TakeW(&t, L"备注：", &v)) { notev[0] = 0; if (v.n) WbToU8(&v, notev, (int)sizeof(notev)); }
    }
    if (!cards) { WbFree(&o); WbFree(&t); WbFree(&v); return 0; }

    int ok = WbSave(&o, path);
    WbFree(&o); WbFree(&t); WbFree(&v);
    return ok;
}

/* ---------------- 固定页 .xps / .oxps（只读） ---------------- */

static int XpsAttr(const char *x, int n, const char *attr, char *out, int cap)
{
    int al = U8Len(attr);
    out[0] = 0;
    for (int i = 0; i + al < n; i++)
    {
        if (!CiStarts(x + i, attr)) continue;
        int j = i + al;
        while (j < n && (x[j] == ' ' || x[j] == '\t')) j++;
        if (j >= n || x[j] != '=') continue;
        j++;
        while (j < n && (x[j] == ' ' || x[j] == '\t')) j++;
        if (j >= n || (x[j] != '"' && x[j] != '\'')) continue;
        char q = x[j++];
        int k = 0;
        while (j < n && x[j] != q && k < cap - 1) out[k++] = x[j++];
        out[k] = 0;
        return 1;
    }
    return 0;
}

static void XmlUnescape(const char *s, int n, WB *out)
{
    for (int i = 0; i < n; i++)
    {
        if (s[i] == '&')
        {
            if (i + 4 < n && !strncmp(s + i, "&amp;", 5)) { WbPut(out, L"&", 1); i += 4; continue; }
            if (i + 3 < n && !strncmp(s + i, "&lt;", 4)) { WbPut(out, L"<", 1); i += 3; continue; }
            if (i + 3 < n && !strncmp(s + i, "&gt;", 4)) { WbPut(out, L">", 1); i += 3; continue; }
            if (i + 5 < n && !strncmp(s + i, "&quot;", 6)) { WbPut(out, L"\"", 1); i += 5; continue; }
            if (i + 5 < n && !strncmp(s + i, "&apos;", 6)) { WbPut(out, L"'", 1); i += 5; continue; }
            if (i + 2 < n && s[i + 1] == '#')
            {
                int j = i + 2, code = 0, hex = 0, s2 = j;
                if (j < n && (s[j] == 'x' || s[j] == 'X')) { hex = 1; j++; }
                s2 = j;
                while (j < n && s[j] != ';' && j < i + 14)
                {
                    int c = (unsigned char)s[j];
                    int dv = (c >= '0' && c <= '9') ? c - '0'
                           : (c >= 'A' && c <= 'F') ? c - 'A' + 10
                           : (c >= 'a' && c <= 'f') ? c - 'a' + 10 : -1;
                    if (dv < 0) { j = -1; break; }
                    code = hex ? code * 16 + dv : code * 10 + dv;
                    j++;
                }
                if (j > s2 && j < n && s[j] == ';')
                {
                    wchar_t wc = (wchar_t)code;
                    WbPut(out, &wc, 1);
                    i = j;
                    continue;
                }
            }
        }
        int k = 1;
        unsigned char u = (unsigned char)s[i];
        if ((u & 0xE0) == 0xC0) k = 2;
        else if ((u & 0xF0) == 0xE0) k = 3;
        else if ((u & 0xF8) == 0xF0) k = 4;
        if (i + k > n) k = 1;
        WbU8n(out, s + i, k);
        i += k - 1;
    }
}

typedef struct { unsigned char *data; int len, w, h; } XImg;

int XpsLoad(QDoc *d, const wchar_t *path)
{
    char u8p[1200];
    if (!M27Path(path, u8p, (int)sizeof(u8p))) return 0;
    OOZip z;
    memset(&z, 0, sizeof(z));
    if (!OOZipRead(&z, u8p)) return 0;

    WB out;
    WbInit(&out);
    XImg *imgs = NULL;
    int nim = 0, capim = 0, pages = 0;

    for (int e = 0; e < z.n; e++)
    {
        const char *nm = z.e[e].name;
        int nl = U8Len(nm);
        if (!nm || nl < 7) continue;
        const char *suf = nm + nl - 6;
        if (!CiEq(suf, ".fpage")) continue;
        const char *x = (const char *)z.e[e].data;
        int n = z.e[e].len;
        if (!x || n <= 4) continue;

        pages++;
        if (pages > 1 && out.n) WbStr(&out, L"\n");
        double lastY = -9999.0;

        int i = 0;
        while (i < n)
        {
            int lt = -1;
            for (int j = i; j < n; j++) if (x[j] == '<') { lt = j; break; }
            if (lt < 0) break;
            int gt = -1;
            for (int j = lt; j < n && j < lt + 6000; j++) if (x[j] == '>') { gt = j; break; }
            if (gt < 0) break;
            if (x[lt + 1] == '/') { i = gt + 1; continue; }

            char tag[40];
            int k = 0;
            for (int j = lt + 1; j < gt && k < 39; j++)
            {
                char c = x[j];
                if (c == ' ' || c == '/' || c == '\t' || c == '\r' || c == '\n') break;
                tag[k++] = c;
            }
            tag[k] = 0;

            if (CiEq(tag, "Glyphs"))
            {
                char uni[4096];
                if (XpsAttr(x + lt, gt - lt, "UnicodeString", uni, (int)sizeof(uni)) && uni[0])
                {
                    /* 按 OriginY 断行：换行的 Glyphs 起新段，同一行的小段补个空格 */
                    char oy[64];
                    double y = -1.0;
                    if (XpsAttr(x + lt, gt - lt, "OriginY", oy, (int)sizeof(oy))) y = atof(oy);
                    if (out.n > 0)
                    {
                        if (y >= 0 && (y - lastY > 2.0 || lastY - y > 2.0)) WbStr(&out, L"\n");
                        else if (out.p[out.n - 1] != L'\n' && out.p[out.n - 1] != L' ') WbStr(&out, L" ");
                    }
                    if (y >= 0) lastY = y;
                    XmlUnescape(uni, U8Len(uni), &out);
                }
            }
            else if (CiEq(tag, "ImageBrush") || CiEq(tag, "ImageSource"))
            {
                char src[512];
                if (XpsAttr(x + lt, gt - lt, "ImageSource", src, (int)sizeof(src)) && src[0])
                {
                    const char *rel = src;
                    while (*rel == '/' || *rel == '\\') rel++;
                    int idx = OOZipFind(&z, rel);
                    if (idx >= 0)
                    {
                        int n2 = 0;
                        unsigned char *ib = OOZipGet(&z, rel, &n2);
                        if (ib && n2 > 0)
                        {
                            if (nim >= capim)
                            {
                                int nc = capim ? capim * 2 : 8;
                                XImg *ni = (XImg *)realloc(imgs, (size_t)nc * sizeof(XImg));
                                if (ni) { imgs = ni; capim = nc; }
                            }
                            if (nim < capim)
                            {
                                imgs[nim].data = ib;
                                imgs[nim].len = n2;
                                imgs[nim].w = 620;
                                imgs[nim].h = 440;
                                nim++;
                            }
                            else free(ib);
                        }
                    }
                }
            }
            i = gt + 1;
        }
    }

    int ok = pages > 0;
    WbToDoc(d, &out);
    for (int i = 0; i < nim; i++)
    {
        d->pos = d->anchor = QDocTotal(d);
        QDocSplitPara(d);
        d->pos = d->anchor = QDocTotal(d);
        QDocInsertImageBytes(d, imgs[i].data, imgs[i].len, imgs[i].w, imgs[i].h);
        free(imgs[i].data);
    }
    free(imgs);
    WbFree(&out);
    OOZipFree(&z);
    return ok;
}
