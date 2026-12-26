/*
 * wps.c — WPS Office 家族（.wps/.wpt/.et/.ett/.dps/.dpt）按容器认路。
 *
 * 后缀只是提示。真实结构有五种，认的顺序是「头 → 目录 → 部件」：
 *   1 OLE2（D0CF11E0）：看流名。WordDocument → 走 Word 97 通道；
 *     Workbook/Book → Excel 97 通道；PowerPoint Document → PPT 97 通道；
 *     都不是 → 老 WPS 私有二进制，按流里的可读文字尽力提取。
 *   2 ZIP（PK）：看部件。word/document.xml / xl/workbook.xml /
 *     ppt/presentation.xml 决定是 docx / xlsx / pptx 壳。
 *   3 RTF（{\rtf）：走 RTF 通道。
 *   4 HTML / MHT：走网页通道（MHT 即单文件网页）。
 *   5 其它：按纯文本读（自动判 UTF-8 / GBK / UTF-16）。
 * 保存时按打开时认到的容器写回，后缀不变：Office 壳写回 Word/Excel/PPT
 * 二进制或 OOXML，RTF/HTML/文本各自写回。私有二进制只读，存回返回 0。
 */
#include "wps.h"
#include "cfb.h"
#include "oldbin.h"
#include "oozip.h"
#include "ooxml.h"
#include "docw.h"
#include "xlsw.h"
#include "pptw.h"
#include "rtf.h"
#include "html.h"
#include "more.h"
#include "txt.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

/* 容器家族：打开时记下来，保存时据此写回 */
#define WF_NONE   0
#define WF_CFBDOC 1
#define WF_ZIPDOC 2
#define WF_RTF    3
#define WF_HTML   4
#define WF_MHT    5
#define WF_TEXT   6
#define WF_KS     7      /* WPS 私有二进制（只读） */

#define WF_S_CFB 1       /* 表格：Excel 97 二进制 */
#define WF_S_ZIP 2       /* 表格：xlsx 壳 */
#define WF_S_KS  3       /* 表格：私有二进制（只读） */

#define WF_D_CFB 1       /* 演示：PPT 97 二进制 */
#define WF_D_ZIP 2       /* 演示：pptx 壳 */

#define SNF_NONE 0
#define SNF_CFB  1
#define SNF_ZIP  2
#define SNF_RTF  3
#define SNF_HTML 4
#define SNF_MHT  5
#define SNF_TEXT 6

#define WPS_CAP (100 * 1024 * 1024)   /* 与 docx 的读入口径一致 */
#define WPS_MAXLINE 600               /* 私有二进制最多提取这么多行 */

static int g_docFam;
static int g_sheetFam;
static int g_deckFam;

/* ---------- 路径：宽字符 → UTF-8 ---------- */
static int W2U8(const wchar_t *w, char *out, int cap)
{
    int k = 0;
    if (!w || !out || cap < 2) return 0;
    for (; *w; w++)
    {
        unsigned c = (unsigned)*w;
        if (c < 0x80) { if (k + 1 > cap - 1) break; out[k++] = (char)c; }
        else if (c < 0x800)
        {
            if (k + 2 > cap - 1) break;
            out[k++] = (char)(0xC0 | (c >> 6));
            out[k++] = (char)(0x80 | (c & 0x3F));
        }
        else
        {
            if (k + 3 > cap - 1) break;
            out[k++] = (char)(0xE0 | (c >> 12));
            out[k++] = (char)(0x80 | ((c >> 6) & 0x3F));
            out[k++] = (char)(0x80 | (c & 0x3F));
        }
    }
    out[k] = 0;
    return k > 0;
}

static FILE *WFOpen(const wchar_t *path, const char *mode)
{
#ifdef _WIN32
    wchar_t m[8];
    int i = 0;
    for (; mode[i] && i < 7; i++) m[i] = (wchar_t)(unsigned char)mode[i];
    m[i] = 0;
    return _wfopen(path, m);
#else
    char u8[1200];
    if (!W2U8(path, u8, (int)sizeof(u8))) return NULL;
    return fopen(u8, mode);
#endif
}

/* ---------- 扩展名 ---------- */
static int EndsRaw(const wchar_t *s, const wchar_t *suf)
{
    int n = (int)wcslen(s), m = (int)wcslen(suf);
    if (n < m) return 0;
    for (int i = 0; i < m; i++)
    {
        wchar_t a = s[n - m + i], b = suf[i];
        if (a >= L'A' && a <= L'Z') a = (wchar_t)(a - L'A' + L'a');
        if (b >= L'A' && b <= L'Z') b = (wchar_t)(b - L'A' + L'a');
        if (a != b) return 0;
    }
    return 1;
}

int WpsIsDocExt(const wchar_t *p)
{
    return p && (EndsRaw(p, L".wps") || EndsRaw(p, L".wpt"));
}

int WpsIsSheetExt(const wchar_t *p)
{
    return p && (EndsRaw(p, L".et") || EndsRaw(p, L".ett"));
}

int WpsIsDeckExt(const wchar_t *p)
{
    return p && (EndsRaw(p, L".dps") || EndsRaw(p, L".dpt"));
}

/* ---------- 读整文件 + 认壳 ---------- */
static unsigned char *Slurp(const wchar_t *path, int *outLen)
{
    *outLen = 0;
    FILE *f = WFOpen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long sz = ftell(f);
    if (sz <= 0 || sz > WPS_CAP) { fclose(f); return NULL; }
    fseek(f, 0, SEEK_SET);
    unsigned char *b = (unsigned char *)malloc((size_t)sz);
    if (!b) { fclose(f); return NULL; }
    size_t got = fread(b, 1, (size_t)sz, f);
    fclose(f);
    if (got != (size_t)sz) { free(b); return NULL; }
    *outLen = (int)sz;
    return b;
}

static int StartsTag(const unsigned char *b, int n, int off, const char *tag)
{
    int m = (int)strlen(tag);
    if (off + m > n) return 0;
    for (int i = 0; i < m; i++)
    {
        unsigned char a = b[off + i], c = (unsigned char)tag[i];
        if (a >= 'A' && a <= 'Z') a = (unsigned char)(a - 'A' + 'a');
        if (a != c) return 0;
    }
    return 1;
}

static int Sniff(const unsigned char *b, int n)
{
    if (!b || n <= 0) return SNF_NONE;
    if (n >= 8 && b[0] == 0xD0 && b[1] == 0xCF && b[2] == 0x11 && b[3] == 0xE0 &&
        b[4] == 0xA1 && b[5] == 0xB1 && b[6] == 0x1A && b[7] == 0xE1) return SNF_CFB;
    if (n >= 4 && b[0] == 'P' && b[1] == 'K' &&
        ((b[2] == 3 && b[3] == 4) || (b[2] == 5 && b[3] == 6))) return SNF_ZIP;
    if (n >= 5 && b[0] == '{' && b[1] == '\\' &&
        StartsTag(b, n, 2, "rtf")) return SNF_RTF;
    /* 头 512 字节里找特征：MIME 头优先于 HTML，MHT 也是 HTML 正文 */
    int lim = n < 512 ? n : 512;
    for (int i = 0; i < lim; i++)
    {
        if (StartsTag(b, n, i, "mime-version")) return SNF_MHT;
        if (StartsTag(b, n, i, "content-type: multipart")) return SNF_MHT;
        if (StartsTag(b, n, i, "<!doctype html")) return SNF_HTML;
        if (StartsTag(b, n, i, "<html")) return SNF_HTML;
    }
    return SNF_TEXT;
}

/* ZIP 壳里是哪一种：1 docx 2 xlsx 3 pptx 0 都不是 */
static int ZipFam(const unsigned char *b, int n)
{
    OOZip z;
    memset(&z, 0, sizeof(z));
    if (!OOZipReadMem(&z, b, n)) return 0;
    int fam = 0;
    if (OOZipFind(&z, "word/document.xml") >= 0) fam = 1;
    else if (OOZipFind(&z, "xl/workbook.xml") >= 0) fam = 2;
    else if (OOZipFind(&z, "ppt/presentation.xml") >= 0) fam = 3;
    OOZipFree(&z);
    return fam;
}

static int CfbKindOf(const unsigned char *b, int n)
{
    Cfb *c = CfbOpenMem(b, n);
    if (!c) return 0;
    int k = 0;
    if (CfbHas(c, L"WordDocument")) k = 1;
    else if (CfbHas(c, L"Workbook") || CfbHas(c, L"Book")) k = 2;
    else if (CfbHas(c, L"PowerPoint Document")) k = 3;
    CfbClose(c);
    return k;
}

/* ---------- 老二进制通道：Windows 宽路径 / Linux UTF-8 ---------- */
static int OldDoc(QDoc *d, const wchar_t *p)
{
#ifdef _WIN32
    return OldBinLoadDoc(d, p);
#else
    char u8[1200];
    return W2U8(p, u8, (int)sizeof(u8)) ? OldBinLoadDoc(d, u8) : 0;
#endif
}

static int OldSheet(QRef *s, const wchar_t *p)
{
#ifdef _WIN32
    return OldBinLoadXls(s, p);
#else
    char u8[1200];
    return W2U8(p, u8, (int)sizeof(u8)) ? OldBinLoadXls(s, u8) : 0;
#endif
}

static int OldDeck(QSl *d, const wchar_t *p)
{
#ifdef _WIN32
    return OldBinLoadPpt(d, p);
#else
    char u8[1200];
    return W2U8(p, u8, (int)sizeof(u8)) ? OldBinLoadPpt(d, u8) : 0;
#endif
}

static int WriteDoc(QDoc *d, const wchar_t *p)
{
#ifdef _WIN32
    return DocWrite(d, p);
#else
    char u8[1200];
    return W2U8(p, u8, (int)sizeof(u8)) ? DocWrite(d, u8) : 0;
#endif
}

static int WriteSheet(QRef *s, const wchar_t *p)
{
#ifdef _WIN32
    return XlsWrite(s, p);
#else
    char u8[1200];
    return W2U8(p, u8, (int)sizeof(u8)) ? XlsWrite(s, u8) : 0;
#endif
}

static int WriteDeck(QSl *d, const wchar_t *p)
{
#ifdef _WIN32
    return PptWrite(d, p);
#else
    char u8[1200];
    return W2U8(p, u8, (int)sizeof(u8)) ? PptWrite(d, u8) : 0;
#endif
}

/* ---------- 私有二进制：从流里提取可读文字 ---------- */
typedef struct
{
    wchar_t **v;
    int n, cap;
} HL;

static void HLFree(HL *h)
{
    for (int i = 0; i < h->n; i++) free(h->v[i]);
    free(h->v);
    h->v = NULL;
    h->n = h->cap = 0;
}

static int LineOk(const wchar_t *t, int n)
{
    if (n < 2 || n > 300) return 0;
    int cjk = 0, alpha = 0, odd = 0;
    for (int i = 0; i < n; i++)
    {
        int c = (int)t[i];
        if (c >= 0x4E00 && c <= 0x9FFF) cjk++;
        else if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) alpha++;
        else if (!((c >= 0x20 && c < 0x7F) || (c >= 0x3000 && c <= 0x303F) ||
                   (c >= 0xFF00 && c <= 0xFFEF))) odd++;
    }
    /* 二进制里随机凑出来的"可读"片段会有大量怪字符，四分之一以上就丢掉 */
    if (odd * 4 > n) return 0;
    if (cjk >= 2) return 1;
    return alpha >= 4;
}

/* GBK 解出来的行常常带着前面一串二进制残渣（控制字符后面的 ASCII 碎片），
   从第一个汉字起截掉；只有残渣里带标点才截，避免把 "WPS 中文" 这种前缀切掉 */
static int TrimLine(const wchar_t *t, int n, wchar_t *out, int cap)
{
    int c0 = -1;
    for (int i = 0; i < n; i++)
        if (t[i] >= 0x4E00 && t[i] <= 0x9FFF) { c0 = i; break; }
    int start = 0;
    if (c0 > 0)
    {
        int bad = 0;
        for (int i = 0; i < c0; i++)
            if (!((t[i] >= '0' && t[i] <= '9') || (t[i] >= 'A' && t[i] <= 'Z') ||
                  (t[i] >= 'a' && t[i] <= 'z') || t[i] == ' ')) bad++;
        if (bad >= 2) start = c0;
    }
    int end = n;
    while (end > start && !((t[end - 1] >= 0x20 && t[end - 1] < 0x7F) ||
                            (t[end - 1] >= 0x4E00 && t[end - 1] <= 0x9FFF)))
        end--;
    while (start < end && t[start] == ' ') start++;
    int m = end - start;
    if (m > cap - 1) m = cap - 1;
    for (int i = 0; i < m; i++) out[i] = t[start + i];
    out[m] = 0;
    return m;
}

static int HAdd(HL *h, const wchar_t *t, int n)
{
    if (h->n >= WPS_MAXLINE) return 0;
    if (!LineOk(t, n)) return 0;
    /* 与最近几行重复的丢掉：私有二进制里同一段文字常在多条流里重复存 */
    for (int i = h->n - 1; i >= 0 && i >= h->n - 6; i--)
    {
        int m = (int)wcslen(h->v[i]);
        if (m == n && memcmp(h->v[i], t, (size_t)n * sizeof(wchar_t)) == 0) return 0;
    }
    if (h->n + 1 > h->cap)
    {
        int nc = h->cap ? h->cap * 2 : 32;
        wchar_t **nv = (wchar_t **)realloc(h->v, (size_t)nc * sizeof(wchar_t *));
        if (!nv) return 0;
        h->v = nv;
        h->cap = nc;
    }
    wchar_t *p = (wchar_t *)malloc(((size_t)n + 1) * sizeof(wchar_t));
    if (!p) return 0;
    memcpy(p, t, (size_t)n * sizeof(wchar_t));
    p[n] = 0;
    h->v[h->n++] = p;
    return 1;
}

static int Utf16Run(HL *h, const unsigned char *b, int n)
{
    wchar_t buf[512];
    int m = 0, got = 0;
    for (int i = 0; i + 1 < n; i += 2)
    {
        int c = b[i] | (b[i + 1] << 8);
        if (c == 0x0D || c == 0x0A || c == 0x09 || c == 0)
        {
            got += HAdd(h, buf, m);
            m = 0;
            continue;
        }
        if (c >= 0x20 && c != 0x7F && c < 0xFFFD && !(c >= 0xD800 && c <= 0xDFFF))
        {
            if (m < 511) buf[m++] = (wchar_t)c;
        }
        else
        {
            got += HAdd(h, buf, m);
            m = 0;
        }
    }
    got += HAdd(h, buf, m);
    return got;
}

/* 两条主路都不出字时，按单字节/GBK 再捞一遍（老 WPS 97 的正文多是 GBK） */
static int GbkRun(HL *h, const unsigned char *b, int n)
{
    unsigned char run[1024];
    int m = 0, got = 0;
    for (int i = 0; i < n; i++)
    {
        unsigned char c = b[i];
        if (c == 0x0D || c == 0x0A || c == 0x09 || c == 0)
        {
            /* 断行 */
            if (m >= 4)
            {
                wchar_t w[700];
                int wl = MultiByteToWideChar(936, 0, (const char *)run, m, w, 699);
                if (wl > 0) { w[wl] = 0; got += HAdd(h, w, wl); }
            }
            m = 0;
            continue;
        }
        if ((c >= 0x20 && c != 0x7F) && m < 1023) run[m++] = c;
        else
        {
            if (m >= 4)
            {
                wchar_t w[700];
                int wl = MultiByteToWideChar(936, 0, (const char *)run, m, w, 699);
                if (wl > 0) { w[wl] = 0; got += HAdd(h, w, wl); }
            }
            m = 0;
        }
    }
    if (m >= 4)
    {
        wchar_t w[700];
        int wl = MultiByteToWideChar(936, 0, (const char *)run, m, w, 699);
        if (wl > 0) { w[wl] = 0; got += HAdd(h, w, wl); }
    }
    return got;
}

/* 一条流值不值得要：至少有一行像真文字（中文两字以上，或成句的英文） */
static int QualLine(const wchar_t *t, int n)
{
    int cjk = 0, alpha = 0, lower = 0, sp = 0;
    for (int i = 0; i < n; i++)
    {
        int c = (int)t[i];
        if (c >= 0x4E00 && c <= 0x9FFF) cjk++;
        else if (c >= 'a' && c <= 'z') { alpha++; lower++; }
        else if (c >= 'A' && c <= 'Z') alpha++;
        else if (c == ' ') sp++;
    }
    if (cjk >= 2) return 1;
    /* 纯英文行：至少六个字母、带空格、有小写，而且字母加空格要占七成以上，
       随机二进制凑出来的字母串通常被标点数字挤满，过不了这一关 */
    if (alpha < 8 || sp < 2 || lower < 2) return 0;
    return (alpha + sp) * 10 >= n * 8;
}

/* 流名字像文字的先要（Text / Content / Document / Word / Body / Main），
   一条这样的流有收成就只用它，省得把图片、二进制属性流里的碎片也倒出来；
   一条都没有才退回"所有流尽力提取"。 */
static int NameTexty(const wchar_t *name)
{
    static const wchar_t *KW[] = { L"text", L"content", L"document", L"word",
                                   L"body", L"main", L"doc", NULL };
    for (int k = 0; KW[k]; k++)
    {
        int m = (int)wcslen(KW[k]);
        for (int i = 0; name[i]; i++)
        {
            int j = 0;
            while (j < m && name[i + j])
            {
                wchar_t a = name[i + j], b = KW[k][j];
                if (a >= L'A' && a <= L'Z') a = (wchar_t)(a - L'A' + L'a');
                if (a != b) break;
                j++;
            }
            if (j == m) return 1;
        }
    }
    return 0;
}

typedef struct { HL h; int pref; } HSub;

static int Harvest(const unsigned char *b, int n, HL *h)
{
    Cfb *c = CfbOpenMem(b, n);
    if (!c) return 0;
    int cnt = CfbCount(c);
    if (cnt <= 0) { CfbClose(c); return 0; }
    HSub *subs = (HSub *)calloc((size_t)cnt, sizeof(HSub));
    if (!subs) { CfbClose(c); return 0; }
    int havePref = 0;

    for (int i = 0; i < cnt; i++)
    {
        int sl = 0;
        unsigned char *s = CfbStream(c, i, &sl);
        if (!s || sl <= 0) { free(s); continue; }
        HL *sub = &subs[i].h;
        int got = Utf16Run(sub, s, sl);
        if (!got) GbkRun(sub, s, sl);
        int keep = 0;
        for (int k = 0; k < sub->n && !keep; k++)
        {
            wchar_t tmp[320];
            int m = TrimLine(sub->v[k], (int)wcslen(sub->v[k]), tmp, 319);
            if (QualLine(tmp, m)) keep = 1;
        }
        if (keep)
        {
            subs[i].pref = NameTexty(CfbName(c, i));
            if (subs[i].pref) havePref = 1;
        }
        else HLFree(sub);
        free(s);
    }

    int got = 0;
    for (int i = 0; i < cnt; i++)
    {
        HL *sub = &subs[i].h;
        if (sub->n <= 0) continue;
        if (havePref && !subs[i].pref) continue;
        for (int k = 0; k < sub->n; k++)
        {
            wchar_t tmp[320];
            int m = TrimLine(sub->v[k], (int)wcslen(sub->v[k]), tmp, 319);
            if (m > 0 && QualLine(tmp, m)) got += HAdd(h, tmp, m);
        }
    }
    for (int i = 0; i < cnt; i++) HLFree(&subs[i].h);
    free(subs);
    CfbClose(c);
    return got > 0;
}

static void LinesToDoc(QDoc *d, HL *h)
{
    d->curSize = 12;
    d->curBold = 0;
    d->curUnder = 0;
    for (int i = 0; i < h->n; i++)
    {
        d->pos = d->anchor = QDocTotal(d);
        QDocInsert(d, h->v[i], (int)wcslen(h->v[i]), 12, 0, 0);
        d->pos = d->anchor = QDocTotal(d);
        QDocSplitPara(d);
    }
}

static int LinesToSheet(QRef *s, HL *h)
{
    int rows = h->n > 0 ? h->n : 1;
    if (rows > 1000) rows = 1000;
    QRefReset(s, rows, 4);
    for (int i = 0; i < rows && i < h->n; i++) QRefSetCell(s, i, 0, h->v[i]);
    return 1;
}

/* ---------- 文档 ---------- */
int WpsDocLoad(QDoc *d, const wchar_t *path)
{
    int len = 0, fam = WF_NONE, ok = 0;
    unsigned char *b = Slurp(path, &len);
    int s = b ? Sniff(b, len) : SNF_NONE;

    if (s == SNF_CFB)
    {
        int k = CfbKindOf(b, len);
        if (k == 1) { fam = WF_CFBDOC; ok = OldDoc(d, path); }
        else if (k == 0)
        {
            HL h;
            memset(&h, 0, sizeof(h));
            if (Harvest(b, len, &h))
            {
                fam = WF_KS;
                LinesToDoc(d, &h);
                ok = 1;
            }
            HLFree(&h);
        }
    }
    else if (s == SNF_ZIP)
    {
        if (ZipFam(b, len) == 1) { fam = WF_ZIPDOC; ok = QDocxLoad(d, path) ? 1 : 0; }
    }
    else if (s == SNF_RTF) { fam = WF_RTF; ok = RtfLoad(d, path) ? 1 : 0; }
    else if (s == SNF_HTML) { fam = WF_HTML; ok = HtmlLoad(d, path) ? 1 : 0; }
    else if (s == SNF_MHT) { fam = WF_MHT; ok = MhtLoad(d, path) ? 1 : 0; }
    else if (s == SNF_TEXT) { fam = WF_TEXT; ok = TxtLoad(d, path) ? 1 : 0; }

    free(b);
    if (ok) g_docFam = fam;
    return ok;
}

int WpsDocSave(const QDoc *d, const wchar_t *path)
{
    switch (g_docFam)
    {
    case WF_CFBDOC: return WriteDoc((QDoc *)d, path);
    case WF_ZIPDOC:
    {
        char u8[1200];
        return W2U8(path, u8, (int)sizeof(u8)) ? OODocxExport(d, u8, NULL) : 0;
    }
    case WF_RTF: return RtfSave(d, path) ? 1 : 0;
    case WF_HTML: return HtmlSave(d, path) ? 1 : 0;
    case WF_TEXT: return TxtSaveEnc(d, path, TXT_UTF8) ? 1 : 0;
    case WF_KS: return 0;  /* 私有二进制只读 */
    case WF_NONE: return WriteDoc((QDoc *)d, path);   /* 另存为 .wps：按 Word 97 二进制写 */
    default: return 0;     /* MHT 只读 */
    }
}

/* 2.9.5：把上次认到的容器清掉。新建文档、或打开一份非 WPS 家族的文件时调用，
   免得「另存为 .wpt / .ett / .dpt」沿用上一份的壳。 */
void WpsForgetDoc(void)   { g_docFam = WF_NONE; }
void WpsForgetSheet(void) { g_sheetFam = WF_NONE; }
void WpsForgetDeck(void)  { g_deckFam = WF_NONE; }

/* ---------- 表格 ---------- */
int WpsSheetLoad(QRef *s, const wchar_t *path)
{
    int len = 0, fam = WF_NONE, ok = 0;
    unsigned char *b = Slurp(path, &len);
    int sn = b ? Sniff(b, len) : SNF_NONE;

    if (sn == SNF_CFB)
    {
        int k = CfbKindOf(b, len);
        if (k == 2) { fam = WF_S_CFB; ok = OldSheet(s, path); }
        else if (k == 0)
        {
            HL h;
            memset(&h, 0, sizeof(h));
            if (Harvest(b, len, &h)) { fam = WF_S_KS; ok = LinesToSheet(s, &h); }
            HLFree(&h);
        }
    }
    else if (sn == SNF_ZIP)
    {
        if (ZipFam(b, len) == 2)
        {
            char u8[1200];
            if (W2U8(path, u8, (int)sizeof(u8)) && OOXlsxImport(s, u8))
            {
                fam = WF_S_ZIP;
                ok = 1;
            }
        }
    }

    free(b);
    if (ok) g_sheetFam = fam;
    return ok;
}

int WpsSheetSave(QRef *s, const wchar_t *path)
{
    if (g_sheetFam == WF_S_CFB) return WriteSheet(s, path);
    if (g_sheetFam == WF_S_ZIP)
    {
        char u8[1200];
        return W2U8(path, u8, (int)sizeof(u8)) ? OOXlsxExport(s, u8, NULL) : 0;
    }
    if (g_sheetFam == WF_NONE) return WriteSheet(s, path);   /* 另存为 .et：按 Excel 97 写 */
    return 0;
}

/* ---------- 演示 ---------- */
int WpsDeckLoad(QSl *d, const wchar_t *path)
{
    int len = 0, fam = WF_NONE, ok = 0;
    unsigned char *b = Slurp(path, &len);
    int sn = b ? Sniff(b, len) : SNF_NONE;

    if (sn == SNF_CFB && CfbKindOf(b, len) == 3)
    {
        fam = WF_D_CFB;
        ok = OldDeck(d, path);
    }
    else if (sn == SNF_ZIP && ZipFam(b, len) == 3)
    {
        char u8[1200];
        if (W2U8(path, u8, (int)sizeof(u8)) && OOPptxImport(d, u8))
        {
            fam = WF_D_ZIP;
            ok = 1;
        }
    }

    free(b);
    if (ok) g_deckFam = fam;
    return ok;
}

int WpsDeckSave(const QSl *d, const wchar_t *path)
{
    if (g_deckFam == WF_D_CFB) return WriteDeck((QSl *)d, path);
    if (g_deckFam == WF_D_ZIP)
    {
        char u8[1200];
        return W2U8(path, u8, (int)sizeof(u8)) ? OOPptxExport(d, u8, NULL) : 0;
    }
    if (g_deckFam == WF_NONE) return WriteDeck((QSl *)d, path);   /* 另存为 .dps：按 PPT 97 写 */
    return 0;
}
