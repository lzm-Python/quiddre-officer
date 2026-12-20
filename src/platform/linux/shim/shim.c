/*
 * shim.c - Linux 上的 Win32 垫层实现
 *   字体度量用 Pango：pango_context_get_metrics 给行高/基线，pango_layout 给字宽。
 *   与 qplat_draw_text 共用同一 PangoContext 与同一分辨率（96dpi），
 *   所以「排出来的位置」和「画出来的位置」是同一套数字。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <errno.h>
#include <iconv.h>

#include <pango/pangocairo.h>

#include "windows.h"
#include "qdoc.h"

/* ---------------- UTF-8 ---------------- */

static int u8_encode(wchar_t c, char *out)
{
    unsigned int v = (unsigned int)c;
    if (v < 0x80) { out[0] = (char)v; return 1; }
    if (v < 0x800)
    {
        out[0] = (char)(0xC0 | (v >> 6));
        out[1] = (char)(0x80 | (v & 0x3F));
        return 2;
    }
    if (v < 0x10000)
    {
        out[0] = (char)(0xE0 | (v >> 12));
        out[1] = (char)(0x80 | ((v >> 6) & 0x3F));
        out[2] = (char)(0x80 | (v & 0x3F));
        return 3;
    }
    out[0] = (char)(0xF0 | (v >> 18));
    out[1] = (char)(0x80 | ((v >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((v >> 6) & 0x3F));
    out[3] = (char)(0x80 | (v & 0x3F));
    return 4;
}

/* 把 wchar 串转 UTF-8；dst 为 NULL 时只算长度（不含结尾 0） */
int WideCharToMultiByte(unsigned cp, DWORD flags, const wchar_t *src, int slen,
                        char *dst, int dlen, const char *defCh, BOOL *used)
{
    (void)cp; (void)flags; (void)defCh; (void)used;
    if (!src) return 0;
    /* 与 Win32 一致：slen<0 表示到 0 为止且把结尾 0 也写进去、也计入返回长度 */
    int n = 0;
    for (int i = 0; (slen < 0 ? (i == 0 || src[i - 1] != 0) : i < slen); i++)
    {
        char tmp[4];
        int k = u8_encode(src[i], tmp);
        if (dst && n + k <= dlen) memcpy(dst + n, tmp, (size_t)k);
        n += k;
    }
    return n;
}

/* GBK(936) -> wchar_t，走 iconv；非法字节输出 U+FFFD，不整串失败 */
static int gbk_to_wide(const char *src, int slen, wchar_t *dst, int dlen)
{
    iconv_t cd = iconv_open("WCHAR_T", "GB18030");
    if (cd == (iconv_t)-1) return 0;
    char *in = (char *)src;
    size_t inb = (size_t)slen;
    char *op;
    size_t outb;
    wchar_t one;
    int n = 0;
    /* 逐字节往前推：合理字节由 iconv 吞，坏字节单独记 U+FFFD，保证不丢后续内容 */
    while (inb > 0)
    {
        char *i0 = in;
        size_t b0 = inb;
        op = (char *)&one;
        outb = sizeof(one);
        size_t r = iconv(cd, &in, &inb, &op, &outb);
        if (r == (size_t)-1)
        {
            if (errno == E2BIG) { if (dst && n < dlen) dst[n] = one; n++; continue; }
            /* 坏字节：跳一个，记一个替换符 */
            in = i0 + 1; inb = b0 - 1;
            if (dst && n < dlen) dst[n] = (wchar_t)0xFFFD;
            n++;
            iconv(cd, NULL, NULL, NULL, NULL);
            continue;
        }
        if (op != (char *)&one) { if (dst && n < dlen) dst[n] = one; n++; }
    }
    iconv_close(cd);
    return n;
}

int MultiByteToWideChar(unsigned cp, DWORD flags, const char *src, int slen,
                        wchar_t *dst, int dlen)
{
    (void)flags;
    if (!src) return 0;
    if (slen < 0) slen = (int)strlen(src) + 1;
    if (cp == CP_936) return gbk_to_wide(src, slen, dst, dlen);
    /* slen<0：按 C 串处理，结尾 0 一并输出并计入返回长度 */
    int i = 0, n = 0;
    while (i < slen)
    {
        unsigned char b = (unsigned char)src[i];
        unsigned int v; int k;
        if (b < 0x80)        { v = b;            k = 1; }
        else if ((b & 0xE0) == 0xC0) { v = b & 0x1F; k = 2; }
        else if ((b & 0xF0) == 0xE0) { v = b & 0x0F; k = 3; }
        else if ((b & 0xF8) == 0xF0) { v = b & 0x07; k = 4; }
        else                 { v = 0xFFFD;       k = 1; }
        for (int j = 1; j < k && i + j < slen; j++)
            v = (v << 6) | ((unsigned char)src[i + j] & 0x3F);
        if (dst && n < dlen) dst[n] = (wchar_t)v;
        n++;
        i += k;
    }
    return n;
}

/* ---------------- 文件 IO ---------------- */

static char *w2u(const wchar_t *s)
{
    int n = WideCharToMultiByte(CP_UTF8, 0, s, -1, NULL, 0, NULL, NULL);
    char *b = (char *)malloc((size_t)n + 1);
    if (!b) return NULL;
    WideCharToMultiByte(CP_UTF8, 0, s, -1, b, n, NULL, NULL);
    b[n] = 0;
    return b;
}

HANDLE CreateFileW(const wchar_t *path, DWORD access, DWORD share, void *sa,
                   DWORD disposition, DWORD flags, void *tmpl)
{
    (void)share; (void)sa; (void)flags; (void)tmpl;
    char *p = w2u(path);
    if (!p) return INVALID_HANDLE_VALUE;
    int oflags = 0;
    if (disposition == CREATE_ALWAYS) oflags = O_CREAT | O_TRUNC | O_WRONLY;
    else oflags = (access & GENERIC_WRITE) ? O_WRONLY : O_RDONLY;
    int fd = open(p, oflags, 0644);
    free(p);
    return fd < 0 ? INVALID_HANDLE_VALUE : fd;
}

BOOL ReadFile(HANDLE h, void *buf, DWORD n, DWORD *got, void *ov)
{
    (void)ov;
    if (h < 0) return FALSE;
    ssize_t r = 0;
    size_t off = 0;
    while (off < n)
    {
        r = read(h, (char *)buf + off, n - off);
        if (r <= 0) break;
        off += (size_t)r;
    }
    if (got) *got = (DWORD)off;
    return off == n ? TRUE : (off > 0 ? TRUE : FALSE);
}

BOOL WriteFile(HANDLE h, const void *buf, DWORD n, DWORD *put, void *ov)
{
    (void)ov;
    if (h < 0) return FALSE;
    size_t off = 0;
    while (off < n)
    {
        ssize_t w = write(h, (const char *)buf + off, n - off);
        if (w <= 0) break;
        off += (size_t)w;
    }
    if (put) *put = (DWORD)off;
    return off == n ? TRUE : FALSE;
}

DWORD GetFileSize(HANDLE h, DWORD *high)
{
    struct stat st;
    if (high) *high = 0;
    if (h < 0 || fstat(h, &st) != 0) return 0;
    return (DWORD)st.st_size;
}

BOOL CloseHandle(HANDLE h)
{
    if (h < 0) return FALSE;
    return close(h) == 0 ? TRUE : FALSE;
}

/* ---------------- 字体（Pango） ---------------- */

#define FAMILY_CANDIDATES 4

struct QFontRec {
    int pt, bold;
    int italic, face;
    PangoFontDescription *desc;
    int h, asc, ext;
};

struct QDcRec { HFONT cur; };

static PangoContext *g_ctx = NULL;
static HFONT         g_stock = NULL;
static struct QDcRec g_dc = { NULL };

static const char *g_families[FAMILY_CANDIDATES] = {
    "Noto Serif CJK SC",   /* 宋体替代：衬线、字面接近 */
    "Source Han Serif SC",
    "AR PL UMing CN",
    "Noto Sans CJK SC",
};

static PangoContext *Ctx(void)
{
    if (!g_ctx)
    {
        PangoFontMap *fm = pango_cairo_font_map_get_default();
        g_ctx = pango_font_map_create_context(fm);
        pango_cairo_context_set_resolution(g_ctx, 96.0);
        pango_context_set_language(g_ctx, pango_language_from_string("zh-CN"));
        PangoDirection dir = PANGO_DIRECTION_LTR;
        pango_context_set_base_dir(g_ctx, dir);
    }
    return g_ctx;
}

/* 1.2：按字体族挑候选，再决定斜体/粗体 */
static const char *FACE_CANDS[8][3] = {
    { "Noto Serif CJK SC",   "AR PL UMing CN",   "Noto Sans CJK SC" },  /* 默认 */
    { "Noto Serif CJK SC",   "AR PL UMing CN",   "Noto Sans CJK SC" },  /* 宋体 */
    { "Noto Sans CJK SC",    "AR PL UKai CN",    "Noto Serif CJK SC" }, /* 黑体 */
    { "AR PL UKai CN",       "AR PL KaitiM GB",  "Noto Serif CJK SC" }, /* 楷体 */
    { "AR PL UMing CN",      "Noto Serif CJK SC","Noto Sans CJK SC" },  /* 仿宋 */
    { "Noto Sans CJK SC",    "DejaVu Sans",      "Noto Serif CJK SC" }, /* 雅黑 */
    { "Liberation Sans",     "DejaVu Sans",      "Noto Sans CJK SC" },  /* Arial */
    { "Liberation Serif",    "DejaVu Serif",     "Noto Serif CJK SC" }, /* Times */
};

static int HaveFamily(const char *name, PangoFontFamily **fams, int nfam)
{
    for (int j = 0; j < nfam; j++)
        if (strcmp(pango_font_family_get_name(fams[j]), name) == 0) return 1;
    return 0;
}

PangoFontDescription *qplat_font_desc_ex(int pt, int bold, int italic, int face)
{
    PangoContext *ctx = Ctx();
    PangoFontDescription *d = pango_font_description_new();
    PangoFontFamily **fams = NULL;
    int nfam = 0;
    pango_context_list_families(ctx, &fams, &nfam);
    if (face < 0 || face > 7) face = 0;
    const char *pick = NULL;
    for (int i = 0; i < 3 && !pick; i++)
        if (FACE_CANDS[face][i] && HaveFamily(FACE_CANDS[face][i], fams, nfam))
            pick = FACE_CANDS[face][i];
    if (!pick)
        for (int i = 0; i < FAMILY_CANDIDATES; i++)
            if (HaveFamily(g_families[i], fams, nfam)) { pick = g_families[i]; break; }
    if (!pick) pick = g_families[0];
    if (fams) g_free(fams);
    pango_font_description_set_family(d, pick);
    pango_font_description_set_size(d, pt * PANGO_SCALE);
    pango_font_description_set_weight(d, bold ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL);
    pango_font_description_set_style(d, italic ? PANGO_STYLE_ITALIC : PANGO_STYLE_NORMAL);
    return d;
}

/* 由 pt / 粗体造一个字体描述：家族按候选表取第一个系统里存在的 */
PangoFontDescription *qplat_font_desc(int pt, int bold)
{
    return qplat_font_desc_ex(pt, bold, 0, 0);
}

HDC CreateCompatibleDC(HDC like)
{
    (void)like;
    return &g_dc;
}

int SetBkMode(HDC dc, int mode) { (void)dc; (void)mode; return TRANSPARENT; }

HFONT CreateFontW(int height, int width, int esc, int orient, int weight,
                  DWORD italic, DWORD under, DWORD strike, DWORD charset,
                  DWORD outPrec, DWORD clipPrec, DWORD quality, DWORD pitch,
                  const wchar_t *face)
{
    (void)width; (void)esc; (void)orient; (void)italic; (void)under; (void)strike;
    (void)charset; (void)outPrec; (void)clipPrec; (void)quality; (void)pitch; (void)face;
    int pt = height < 0 ? (-height * 72 + 48) / 96 : height;
    if (pt < 1) pt = 1;

    struct QFontRec *f = (struct QFontRec *)calloc(1, sizeof(*f));
    f->pt = pt;
    f->bold = (weight >= FW_BOLD) ? 1 : 0;
    f->italic = italic ? 1 : 0;
    /* 高度 96dpi 磅值反推；face 用族名首字母散列不现实，这里用描述里的族名反查 */
    f->face = 0;
    for (int i = 1; i < 8; i++)
    {
        const wchar_t *nm = QDocFaceW(i);
        if (nm && nm[0] && face && !wcscmp(face, nm)) { f->face = i; break; }
    }
    f->desc = qplat_font_desc_ex(pt, f->bold, f->italic, f->face);

    PangoFontMetrics *m = pango_context_get_metrics(Ctx(), f->desc, NULL);
    if (m)
    {
        int asc = pango_font_metrics_get_ascent(m) / PANGO_SCALE;
        int desc2 = pango_font_metrics_get_descent(m) / PANGO_SCALE;
        f->asc = asc;
        f->h = asc + desc2;
        f->ext = 0;
        pango_font_metrics_unref(m);
    }
    else
    {
        f->h = (pt * 96 + 48) / 72;
        f->asc = f->h * 4 / 5;
        f->ext = 0;
    }
    if (!g_stock) g_stock = f;
    return f;
}

HGDIOBJ SelectObject(HDC dc, HGDIOBJ obj)
{
    if (!dc) return NULL;
    HFONT old = dc->cur;
    dc->cur = (HFONT)obj;
    return (HGDIOBJ)old;
}

BOOL DeleteObject(HGDIOBJ obj)
{
    struct QFontRec *f = (struct QFontRec *)obj;
    if (!f || f == g_stock) return TRUE;
    if (f->desc) pango_font_description_free(f->desc);
    free(f);
    return TRUE;
}

BOOL GetTextMetricsW(HDC dc, TEXTMETRICW *tm)
{
    HFONT f = dc && dc->cur ? dc->cur : g_stock;
    if (!f || !tm) return FALSE;
    memset(tm, 0, sizeof(*tm));
    tm->tmHeight = f->h;
    tm->tmAscent = f->asc;
    tm->tmDescent = f->h - f->asc;
    tm->tmExternalLeading = f->ext;
    tm->tmAveCharWidth = f->pt;
    tm->tmWeight = f->bold ? FW_BOLD : FW_NORMAL;
    return TRUE;
}

/* 一字宽。带缓存，排版里会问几十万次。 */
#define WCACHE 8192
struct WEnt { unsigned key; int w; };
static struct WEnt g_wc[WCACHE];

static int MeasureOne(HFONT f, wchar_t c)
{
    if (c == 0) return 0;
    unsigned key = ((unsigned)f->pt << 24) ^ ((unsigned)f->bold << 23) ^ (unsigned)c;
    struct WEnt *e = &g_wc[key % WCACHE];
    if (e->key == key && e->w > 0) return e->w;

    PangoLayout *lay = pango_layout_new(Ctx());
    pango_layout_set_font_description(lay, f->desc);
    pango_layout_set_width(lay, -1);
    char u8[8];
    int n = u8_encode(c, u8);
    pango_layout_set_text(lay, u8, n);
    int pw = 0, ph = 0;
    pango_layout_get_pixel_size(lay, &pw, &ph);
    g_object_unref(lay);

    e->key = key;
    e->w = pw > 0 ? pw : 0;
    if (e->w == 0) e->w = 1;   /* 让缓存命中判断不误伤零宽字 */
    return pw;
}

BOOL GetTextExtentPoint32W(HDC dc, const wchar_t *s, int n, SIZE *sz)
{
    HFONT f = dc && dc->cur ? dc->cur : g_stock;
    if (!f || !sz || !s) return FALSE;
    int w = 0;
    for (int i = 0; i < n; i++) w += MeasureOne(f, s[i]);
    sz->cx = w;
    sz->cy = f->h;
    return TRUE;
}

int MulDiv(int a, int b, int c)
{
    if (!c) return 0;
    long long v = (long long)a * (long long)b;
    return (int)(v >= 0 ? (v + c / 2) / c : -((-v + c / 2) / c));
}

/* ---- 0.9.8：RTF / PDF 用到的几个小 API ---- */
DWORD GetTempPathW(DWORD n, wchar_t *buf)
{
    const wchar_t *p = L"/tmp/";
    if (!buf || n < 6) return 0;
    int i = 0;
    while (p[i]) { buf[i] = p[i]; i++; }
    buf[i] = 0;
    return (DWORD)i;
}

BOOL DeleteFileW(const wchar_t *path)
{
    char *p = w2u(path);
    if (!p) return FALSE;
    int r = unlink(p);
    free(p);
    return r == 0 ? TRUE : FALSE;
}

wchar_t *lstrcpyW(wchar_t *d, const wchar_t *s) { return wcscpy(d, s); }
wchar_t *lstrcatW(wchar_t *d, const wchar_t *s) { return wcscat(d, s); }
wchar_t *lstrcpynW(wchar_t *d, const wchar_t *s, int n)
{
    if (n <= 0) return d;
    wcsncpy(d, s, (size_t)n - 1);
    d[n - 1] = 0;
    return d;
}
char *lstrcpynA(char *d, const char *s, int n)
{
    if (n <= 0) return d;
    strncpy(d, s, (size_t)n - 1);
    d[n - 1] = 0;
    return d;
}
