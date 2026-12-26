/*
 * render.c - cairo 页面绘制
 */
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <wchar.h>

#include <pango/pangocairo.h>
#include <cairo/cairo-pdf.h>

#include "render.h"

/* 垫层里的编码转换与字体描述（见 shim.c） */
PangoFontDescription *qplat_font_desc(int pt, int bold);
PangoFontDescription *qplat_font_desc_ex(int pt, int bold, int italic, int face);

static int g_guides = 1;

/* 是否画页边距参考线（导出 PDF 时关） */
void RenderSetGuides(int on) { g_guides = on ? 1 : 0; }

/* ---------- 小工具 ---------- */

static char *U8(const wchar_t *s, int n)
{
    if (n < 0) n = (int)wcslen(s);
    char *b = (char *)malloc((size_t)n * 4 + 1);
    int o = 0;
    for (int i = 0; i < n; i++)
    {
        unsigned int v = (unsigned int)s[i];
        if (v < 0x80) b[o++] = (char)v;
        else if (v < 0x800) { b[o++] = (char)(0xC0 | (v >> 6)); b[o++] = (char)(0x80 | (v & 0x3F)); }
        else if (v < 0x10000)
        {
            b[o++] = (char)(0xE0 | (v >> 12));
            b[o++] = (char)(0x80 | ((v >> 6) & 0x3F));
            b[o++] = (char)(0x80 | (v & 0x3F));
        }
        else
        {
            b[o++] = (char)(0xF0 | (v >> 18));
            b[o++] = (char)(0x80 | ((v >> 12) & 0x3F));
            b[o++] = (char)(0x80 | ((v >> 6) & 0x3F));
            b[o++] = (char)(0x80 | (v & 0x3F));
        }
    }
    b[o] = 0;
    return b;
}

static PangoContext *PCtx(cairo_t *cr)
{
    return pango_cairo_create_context(cr);
}

/* 单字 PangoLayout 缓存：绘制与定位都靠它，避免每帧重建 */
#define LC 4096
struct LEnt { int pt, bold, italic, face; wchar_t c; PangoLayout *lay; void *desc; };
static struct LEnt g_lc[LC];

static PangoLayout *CharLayoutEx(cairo_t *cr, int pt, int bold, int italic, int face,
                                wchar_t c, int *w, int *baseline);

static PangoLayout *CharLayout(cairo_t *cr, int pt, int bold, wchar_t c, int *w, int *baseline)
{
    return CharLayoutEx(cr, pt, bold, 0, 0, c, w, baseline);
}

static PangoLayout *CharLayoutEx(cairo_t *cr, int pt, int bold, int italic, int face,
                                wchar_t c, int *w, int *baseline)
{
    unsigned h = ((unsigned)pt * 131u) ^ ((unsigned)bold << 7) ^ (unsigned)c;
    struct LEnt *e = &g_lc[h % LC];
    if (e->lay && e->pt == pt && e->bold == bold && e->c == c)
    {
        if (w) { int pw = 0, ph = 0; pango_layout_get_pixel_size(e->lay, &pw, &ph); *w = pw; }
        if (baseline) *baseline = pango_layout_get_baseline(e->lay) / PANGO_SCALE;
        return e->lay;
    }
    if (e->lay) { g_object_unref(e->lay); e->lay = NULL; }
    if (e->desc) { pango_font_description_free((PangoFontDescription *)e->desc); e->desc = NULL; }

    PangoLayout *lay = pango_cairo_create_layout(cr);
    PangoFontDescription *d = qplat_font_desc_ex(pt, bold, italic, face);
    pango_layout_set_font_description(lay, d);
    pango_layout_set_width(lay, -1);
    char u8[8];
    int n = 0;
    {
        unsigned int v = (unsigned int)c;
        if (v < 0x80) u8[n++] = (char)v;
        else if (v < 0x800) { u8[n++] = (char)(0xC0 | (v >> 6)); u8[n++] = (char)(0x80 | (v & 0x3F)); }
        else
        {
            u8[n++] = (char)(0xE0 | (v >> 12));
            u8[n++] = (char)(0x80 | ((v >> 6) & 0x3F));
            u8[n++] = (char)(0x80 | (v & 0x3F));
        }
    }
    pango_layout_set_text(lay, u8, n);

    e->pt = pt; e->bold = bold; e->italic = italic; e->face = face;
    e->c = c; e->lay = lay; e->desc = d;
    if (w) { int pw = 0, ph = 0; pango_layout_get_pixel_size(lay, &pw, &ph); *w = pw; }
    if (baseline) *baseline = pango_layout_get_baseline(lay) / PANGO_SCALE;
    return lay;
}


/* 清字形缓存：PangoLayout 绑在创建它的 cairo 上下文上，
 * 换目标（屏幕 ↔ PDF）时必须先清，否则 pango 会拿着旧上下文画到新面上直接崩。 */
void RenderFlushFontCache(void)
{
    for (int i = 0; i < LC; i++)
    {
        if (g_lc[i].lay) { g_object_unref(g_lc[i].lay); g_lc[i].lay = NULL; }
        if (g_lc[i].desc) { pango_font_description_free((PangoFontDescription *)g_lc[i].desc); g_lc[i].desc = NULL; }
    }
}

int RenderCharW(int pt, int bold, wchar_t c)
{
    return RenderCharWEx(pt, bold, 0, 0, c);
}

int RenderCharWEx(int pt, int bold, int italic, int face, wchar_t c)
{
    cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 8, 8);
    cairo_t *cr = cairo_create(s);
    int w = 0;
    CharLayoutEx(cr, pt, bold, italic, face, c, &w, NULL);
    cairo_destroy(cr);
    cairo_surface_destroy(s);
    return w;
}

static void DrawTextEx(cairo_t *cr, int pt, int bold, int under, int italic, int face,
                       int vert, const wchar_t *s, int from, int to, int x, int baseline,
                       double r, double g, double b);

/* 画一串同格式文字：逐字走，位置与 LayoutCharW 完全对齐 */
static void DrawText(cairo_t *cr, int pt, int bold, int under,
                     const wchar_t *s, int from, int to, int x, int baseline,
                     double r, double g, double b)
{
    DrawTextEx(cr, pt, bold, under, 0, 0, 0, s, from, to, x, baseline, r, g, b);
}

/* 1.2：斜体 / 字体族 / 颜色 / 上下标都从这里过 */
static void DrawTextEx(cairo_t *cr, int pt, int bold, int under, int italic, int face,
                       int vert, const wchar_t *s, int from, int to, int x, int baseline,
                       double r, double g, double b)
{
    int eff = pt, dy = 0;
    if (vert)
    {
        eff = (pt * 58 + 50) / 100;
        if (eff < 4) eff = 4;
        dy = (vert > 0) ? -(pt * 34 / 100) : (pt * 12 / 100);
    }
    cairo_set_source_rgb(cr, r, g, b);
    int xx = x;
    for (int i = from; i < to; i++)
    {
        wchar_t c = s[i];
        if (c == QCELL_CH || c == QIMG_CH) continue;
        if (c == L'\r' || c == L'\n') continue;
        int w = 0, base = 0;
        PangoLayout *lay = CharLayoutEx(cr, eff, bold, italic, face, c, &w, &base);
        cairo_move_to(cr, xx, baseline - base + dy);
        pango_cairo_show_layout(cr, lay);
        xx += w;
    }
    if (under && xx > x)
    {
        cairo_set_line_width(cr, 1.0);
        cairo_move_to(cr, x, baseline + 2.5);
        cairo_line_to(cr, xx, baseline + 2.5);
        cairo_stroke(cr);
    }
}

/* PNG 内存解码成 cairo 表面 */
struct MemRead { const unsigned char *p; size_t n, off; };
static cairo_status_t MemPngRead(void *cl, unsigned char *buf, unsigned int len)
{
    struct MemRead *m = (struct MemRead *)cl;
    size_t left = m->n - m->off;
    if (len > left) len = (unsigned int)left;
    memcpy(buf, m->p + m->off, len);
    m->off += len;
    return CAIRO_STATUS_SUCCESS;
}

/* JPEG：libjpeg 解成 RGB，再填一张 ARGB32 表面 */
#include <jpeglib.h>
#include <setjmp.h>

struct JErr { struct jpeg_error_mgr pub; jmp_buf jb; };
static void JErrExit(j_common_ptr ci)
{
    struct JErr *e = (struct JErr *)ci->err;
    longjmp(e->jb, 1);
}

static cairo_surface_t *LoadJpeg(const unsigned char *p, int n)
{
    struct jpeg_decompress_struct ci;
    struct JErr je;
    ci.err = jpeg_std_error(&je.pub);
    je.pub.error_exit = JErrExit;
    if (setjmp(je.jb)) { jpeg_destroy_decompress(&ci); return NULL; }

    jpeg_create_decompress(&ci);
    jpeg_mem_src(&ci, (unsigned char *)p, (unsigned long)n);
    if (jpeg_read_header(&ci, TRUE) != JPEG_HEADER_OK) { jpeg_destroy_decompress(&ci); return NULL; }
    ci.out_color_space = JCS_RGB;
    jpeg_start_decompress(&ci);

    int w = (int)ci.output_width, h = (int)ci.output_height;
    if (w <= 0 || h <= 0 || w > 20000 || h > 20000) { jpeg_destroy_decompress(&ci); return NULL; }

    cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
    unsigned char *data = cairo_image_surface_get_data(s);
    int stride = cairo_image_surface_get_stride(s);
    unsigned char *row = (unsigned char *)malloc((size_t)w * 3);

    while (ci.output_scanline < ci.output_height)
    {
        int y = (int)ci.output_scanline;
        JSAMPROW rp = row;
        jpeg_read_scanlines(&ci, &rp, 1);
        unsigned char *d = data + (size_t)y * stride;
        for (int x = 0; x < w; x++)
        {
            unsigned char r = row[x * 3], g = row[x * 3 + 1], b = row[x * 3 + 2];
            d[x * 4 + 0] = (unsigned char)((b * 255 + 127) / 255);
            d[x * 4 + 1] = g;
            d[x * 4 + 2] = r;
            d[x * 4 + 3] = 255;
        }
    }
    free(row);
    jpeg_finish_decompress(&ci);
    jpeg_destroy_decompress(&ci);
    cairo_surface_mark_dirty(s);
    return s;
}

/* BMP：24/32 位与 8 位调色板，兼容自下而上与自上而下 */
static cairo_surface_t *LoadBmp(const unsigned char *p, int n)
{
    if (n < 54 || p[0] != 'B' || p[1] != 'M') return NULL;
    unsigned off = (unsigned)p[10] | ((unsigned)p[11] << 8) | ((unsigned)p[12] << 16) | ((unsigned)p[13] << 24);
    int w = (int)(p[18] | (p[19] << 8) | (p[20] << 16) | (p[21] << 24));
    int h = (int)(p[22] | (p[23] << 8) | (p[24] << 16) | (p[25] << 24));
    int bpp = p[28] | (p[29] << 8);
    int topDown = 0;
    if (h < 0) { h = -h; topDown = 1; }
    if (w <= 0 || h <= 0 || w > 20000 || h > 20000) return NULL;
    if (bpp != 24 && bpp != 32 && bpp != 8) return NULL;
    if (off >= (unsigned)n) return NULL;

    int palCount = (bpp == 8) ? 256 : 0;
    const unsigned char *pal = p + 14 + 40;
    int stride = ((w * bpp + 31) / 32) * 4;
    if (off + (size_t)stride * h > (size_t)n) return NULL;

    cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
    unsigned char *data = cairo_image_surface_get_data(s);
    int dstride = cairo_image_surface_get_stride(s);

    for (int y = 0; y < h; y++)
    {
        int sy = topDown ? y : (h - 1 - y);
        const unsigned char *src = p + off + (size_t)sy * stride;
        unsigned char *d = data + (size_t)y * dstride;
        for (int x = 0; x < w; x++)
        {
            unsigned char r, g, b;
            if (bpp == 8)
            {
                int idx = src[x];
                if (idx >= palCount) idx = 0;
                b = pal[idx * 4 + 0]; g = pal[idx * 4 + 1]; r = pal[idx * 4 + 2];
            }
            else
            {
                const unsigned char *q = src + x * (bpp / 8);
                b = q[0]; g = q[1]; r = q[2];
            }
            d[x * 4 + 0] = b;
            d[x * 4 + 1] = g;
            d[x * 4 + 2] = r;
            d[x * 4 + 3] = 255;
        }
    }
    cairo_surface_mark_dirty(s);
    return s;
}

static cairo_surface_t *LoadImg(const unsigned char *p, int n)
{
    if (!p || n <= 0) return NULL;

    static const unsigned char sig[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n' };
    if (n >= 8 && memcmp(p, sig, 8) == 0)
    {
        struct MemRead m = { p, (size_t)n, 0 };
        cairo_surface_t *s = cairo_image_surface_create_from_png_stream(MemPngRead, &m);
        if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(s); return NULL; }
        return s;
    }
    if (n >= 3 && p[0] == 0xFF && p[1] == 0xD8 && p[2] == 0xFF) return LoadJpeg(p, n);
    if (n >= 2 && p[0] == 'B' && p[1] == 'M') return LoadBmp(p, n);
    return NULL;
}

/* 对外：内存图片 -> cairo 表面（0.9.4 幻灯片/表格插图用） */
cairo_surface_t *QImgLoad(const unsigned char *p, int n)
{
    return LoadImg(p, n);
}

/* 页眉页脚字段 */
static void FmtField(const wchar_t *src, wchar_t *out, int cap, int page, int total)
{
    int o = 0;
    for (int i = 0; src[i] && o < cap - 12; i++)
    {
        if (src[i] == L'{' && (src[i + 1] == L'P' || src[i + 1] == L'p' ||
                                src[i + 1] == L'N' || src[i + 1] == L'n') && src[i + 2] == L'}')
        {
            wchar_t t[16];
            swprintf(t, 16, L"%d", (src[i + 1] == L'P' || src[i + 1] == L'p') ? page : total);
            for (int k = 0; t[k] && o < cap - 2; k++) out[o++] = t[k];
            i += 2;
        }
        else out[o++] = src[i];
    }
    out[o] = 0;
}

/* ---------- 对外 ---------- */

double RenderDocHeight(const QLayout *L, double s)
{
    double ph = (L && L->ph > 0) ? L->ph : PAGE_H;
    return (double)L->n * (ph * s + QPAGE_GAP) - QPAGE_GAP;
}

void RenderPage(cairo_t *cr, const QDoc *d, const QLayout *L, int page,
                double ox, double oy, double s)
{
    if (page < 0 || page >= L->n) return;
    const QPage *pg = &L->pages[page];

    const int PW = L->pw > 0 ? L->pw : PAGE_W;
    const int PH = L->ph > 0 ? L->ph : PAGE_H;
    const int ML = L->ml, MT = L->mt, MR = L->mr, MB = L->mb;
    const int CW = PW - ML - MR;

    cairo_save(cr);
    cairo_translate(cr, ox, oy);
    cairo_scale(cr, s, s);

    /* 纸面 */
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_rectangle(cr, 0, 0, PW, PH);
    cairo_fill(cr);

    /* 页边距参考线（只在屏幕上画，导出 PDF 时关掉） */
    if (g_guides)
    {
    cairo_set_source_rgb(cr, 0.91, 0.915, 0.925);
    cairo_set_line_width(cr, 1.0);
    const double dash[2] = { 3, 3 };
    cairo_set_dash(cr, dash, 2, 0);
    cairo_move_to(cr, ML, 0);          cairo_line_to(cr, ML, PH);
    cairo_move_to(cr, PW - MR, 0);     cairo_line_to(cr, PW - MR, PH);
    cairo_move_to(cr, 0, MT);          cairo_line_to(cr, PW, MT);
    cairo_move_to(cr, 0, PH - MB);     cairo_line_to(cr, PW, PH - MB);
    cairo_stroke(cr);
    cairo_set_dash(cr, NULL, 0, 0);
    }

    /* 表头底色（在字下面） */
    for (int i = 0; i < L->nfrag; i++)
    {
        const QTableFrag *f = &L->frags[i];
        if (f->page != page) continue;
        for (int b = 0; b < f->nbox; b++)
        {
            if (!f->box[b].fill) continue;
            cairo_set_source_rgb(cr, 246 / 255.0, 247 / 255.0, 250 / 255.0);
            cairo_rectangle(cr, f->box[b].x, f->box[b].y, f->box[b].w, f->box[b].h);
            cairo_fill(cr);
        }
    }

    /* 正文 */
    for (int li = 0; li < pg->n; li++)
    {
        const QLine *ln = &pg->lines[li];
        const QPara *p = &d->paras[ln->par];
        int x = ln->x0;
        int acc = 0;
        int baseline = ln->y + ln->base;

        /* 项目符号 / 编号 */
        if (ln->mk)
        {
            int ms = ln->ms > 0 ? ln->ms : 12;
            wchar_t mk[24];
            int mn = 0;
            if (ln->mk == 1) { mk[0] = (wchar_t)0x2022; mk[1] = 0; }
            else
            {
                wchar_t t[16];
                swprintf(t, 16, L"%d.", ln->mn > 0 ? ln->mn : 1);
                int k = 0;
                while (t[k]) { mk[k] = t[k]; k++; }
                mk[k] = 0;
            }
            int w = 0;
            for (int i = 0; mk[i]; i++) w += RenderCharW(ms, 0, mk[i]);
            int hh = 0;
            CharLayout(cr, ms, 0, L'中', NULL, &hh);
            DrawText(cr, ms, 0, 0, mk, 0, (int)wcslen(mk), x - 8 - w,
                     ln->y + (ln->base > 0 ? ln->base : hh), 0.09, 0.09, 0.09);
        }

        for (int r = 0; r < p->nrun; r++)
        {
            const QRun *rn = &p->runs[r];
            int rs = acc, re = acc + rn->len;
            acc = re;
            if (re <= ln->s) continue;
            if (rs >= ln->e) break;
            int a = ln->s > rs ? ln->s : rs;
            int b = ln->e < re ? ln->e : re;

            if (rn->kind == 1)
            {
                cairo_surface_t *img = LoadImg(rn->img, rn->imglen);
                if (img)
                {
                    int dw = rn->imgW * (b - a);
                    cairo_save(cr);
                    cairo_translate(cr, x, ln->y);
                    cairo_scale(cr, (double)dw / cairo_image_surface_get_width(img),
                                    (double)rn->imgH / cairo_image_surface_get_height(img));
                    cairo_set_source_surface(cr, img, 0, 0);
                    cairo_paint(cr);
                    cairo_restore(cr);
                    cairo_surface_destroy(img);
                }
                else
                {
                    cairo_set_source_rgb(cr, 0.85, 0.85, 0.87);
                    cairo_rectangle(cr, x, ln->y, rn->imgW * (b - a), rn->imgH);
                    cairo_fill(cr);
                    DrawText(cr, 9, 0, 0, L"图片读不出", 0, 5, x + 6, ln->y + 14,
                             0.45, 0.45, 0.48);
                }
                x += rn->imgW * (b - a);
                continue;
            }

            /* a/b 是段落偏移，rn->text 从 run 头开始：减 rs 才是数组下标 */
            int ra = a - rs, rb = b - rs;

            /* 3.2：批注浅黄底衬（先垫在字下面） */
            for (int ci = 0; ci < d->ncmt; ci++)
            {
                const QCmt *cm = &d->cmts[ci];
                if (cm->par != ln->par || cm->len <= 0) continue;
                int cs = cm->off > a ? cm->off : a;
                int ce = (cm->off + cm->len) < b ? (cm->off + cm->len) : b;
                if (ce <= cs) continue;
                double cw = 0;
                for (int k = cs; k < ce; k++)
                {
                    int eff = rn->vert ? (rn->size * 58 + 50) / 100 : rn->size;
                    cw += RenderCharWEx(eff, rn->bold, rn->italic, rn->face, rn->text[k - rs]);
                }
                cairo_set_source_rgb(cr, 1.0, 0.957, 0.741);
                cairo_rectangle(cr, x, ln->y + 2, cw, rn->size * 96.0 / 72.0 + 4);
                cairo_fill(cr);
            }

            double cr_ = 0.09, cg_ = 0.09, cb_ = 0.09;
            if (rn->color)
            {
                cr_ = ((rn->color >> 16) & 0xFF) / 255.0;
                cg_ = ((rn->color >> 8) & 0xFF) / 255.0;
                cb_ = (rn->color & 0xFF) / 255.0;
            }
            if (rn->rev == 2) { cr_ = 0.60; cg_ = 0.59; cb_ = 0.57; }
            DrawTextEx(cr, rn->size, rn->bold, rn->under, rn->italic, rn->face, rn->vert,
                       rn->text, ra, rb, x, baseline, cr_, cg_, cb_);
            if (rn->rev)
            {
                double wsum = 0;
                for (int k = ra; k < rb; k++)
                {
                    wchar_t ch = rn->text[k];
                    if (ch == QCELL_CH || ch == QIMG_CH) continue;
                    int eff = rn->vert ? (rn->size * 58 + 50) / 100 : rn->size;
                    wsum += RenderCharWEx(eff, rn->bold, rn->italic, rn->face, ch);
                }
                double lh = rn->size * 96.0 / 72.0;
                if (rn->rev == 1) { cairo_set_source_rgb(cr, 0.08, 0.54, 0.35);
                                    cairo_rectangle(cr, x, baseline + 2, wsum, 1); }
                else { cairo_set_source_rgb(cr, 0.69, 0.24, 0.24);
                       cairo_rectangle(cr, x, baseline - lh * 0.30, wsum, 1); }
                cairo_fill(cr);
            }
            for (int k = ra; k < rb; k++)
                if (rn->text[k] != QCELL_CH && rn->text[k] != QIMG_CH)
                {
                    int eff = rn->vert ? (rn->size * 58 + 50) / 100 : rn->size;
                    if (rn->vert && eff < 4) eff = 4;
                    x += RenderCharWEx(eff, rn->bold, rn->italic, rn->face, rn->text[k]);
                }
        }
    }

    /* 表格框线（压在字上） */
    for (int i = 0; i < L->nfrag; i++)
    {
        const QTableFrag *f = &L->frags[i];
        if (f->page != page) continue;
        cairo_set_source_rgb(cr, 150 / 255.0, 153 / 255.0, 160 / 255.0);
        cairo_set_line_width(cr, 1.0);
        for (int b = 0; b < f->nbox; b++)
        {
            const QCellBox *bx = &f->box[b];
            double x0 = bx->x, y0 = bx->y, x1 = bx->x + bx->w, y1 = bx->y + bx->h;
            if (bx->bd & 1) { cairo_move_to(cr, x0, y0 + 0.5); cairo_line_to(cr, x1, y0 + 0.5); }
            if (bx->bd & 8) { cairo_move_to(cr, x0 + 0.5, y0); cairo_line_to(cr, x0 + 0.5, y1); }
            if (bx->bd & 2) { cairo_move_to(cr, x1 - 0.5, y0); cairo_line_to(cr, x1 - 0.5, y1); }
            if (bx->bd & 4) { cairo_move_to(cr, x0, y1 - 0.5); cairo_line_to(cr, x1, y1 - 0.5); }
        }
        cairo_stroke(cr);
    }

    /* 页眉页脚 */
    if (d->header[0] || d->footer[0])
    {
        cairo_set_source_rgb(cr, 0.44, 0.44, 0.44);
        if (d->header[0])
        {
            wchar_t hb[300];
            FmtField(d->header, hb, 300, page + 1, L->n);
            int hh = 0;
            CharLayout(cr, 9, 0, L'中', NULL, &hh);
            int w = 0;
            for (int i = 0; hb[i]; i++) w += RenderCharW(9, 0, hb[i]);
            int hx = ML + (CW - w) / 2;
            int hy = MT / 2 - hh / 2 + hh;      /* 基线 */
            DrawText(cr, 9, 0, 0, hb, 0, (int)wcslen(hb), hx, hy, 0.44, 0.44, 0.44);
            cairo_set_source_rgb(cr, 200 / 255.0, 201 / 255.0, 205 / 255.0);
            cairo_set_line_width(cr, 1.0);
            cairo_move_to(cr, ML, hy + 4.5);
            cairo_line_to(cr, ML + CW, hy + 4.5);
            cairo_stroke(cr);
        }
        if (d->footer[0])
        {
            wchar_t fb[300];
            FmtField(d->footer, fb, 300, page + 1, L->n);
            int w = 0;
            for (int i = 0; fb[i]; i++) w += RenderCharW(9, 0, fb[i]);
            int fx = ML + (CW - w) / 2;
            int fy = PH - MB / 2 + 4;
            cairo_set_source_rgb(cr, 200 / 255.0, 201 / 255.0, 205 / 255.0);
            cairo_set_line_width(cr, 1.0);
            cairo_move_to(cr, ML, fy - 6.5);
            cairo_line_to(cr, ML + CW, fy - 6.5);
            cairo_stroke(cr);
            DrawText(cr, 9, 0, 0, fb, 0, (int)wcslen(fb), fx, fy, 0.44, 0.44, 0.44);
        }
    }

    cairo_restore(cr);
}

void RenderView(cairo_t *cr, const QDoc *d, const QLayout *L,
                double s, double scrollY, int viewW, int viewH)
{
    double ph = (L && L->ph > 0) ? L->ph : PAGE_H;
    double pw = (L && L->pw > 0) ? L->pw : PAGE_W;
    double step = ph * s + QPAGE_GAP;
    cairo_set_source_rgb(cr, 0.925, 0.929, 0.937);
    cairo_paint(cr);

    int first = (int)(scrollY / step);
    if (first < 0) first = 0;
    for (int i = first; i < L->n; i++)
    {
        double oy = i * step - scrollY;
        if (oy > viewH) break;
        double ox = (viewW - pw * s) / 2;
        if (ox < 8) ox = 8;
        /* 页影 */
        cairo_set_source_rgba(cr, 0, 0, 0, 0.10);
        cairo_rectangle(cr, ox + 2, oy + 2, pw * s, ph * s);
        cairo_fill(cr);
        cairo_set_source_rgb(cr, 0.72, 0.73, 0.75);
        cairo_set_line_width(cr, 1.0);
        cairo_rectangle(cr, ox - 0.5, oy - 0.5, pw * s + 1, ph * s + 1);
        cairo_stroke(cr);
        RenderPage(cr, d, L, i, ox, oy, s);
    }
}

/* 导出 PDF：每页一个 cairo 页，页面尺寸跟着文档的页面设置走 */
int RenderExportPdf(const QDoc *d, const QLayout *L, const char *path)
{
    int pw = L->pw > 0 ? L->pw : PAGE_W;
    int ph = L->ph > 0 ? L->ph : PAGE_H;
    /* PDF 的坐标单位是点（1pt = 1/72 英寸），文档是 96dpi 像素：先按 72/96 建成 A4 点尺寸，再整体缩放 */
    const double K = 72.0 / 96.0;
    cairo_surface_t *s = cairo_pdf_surface_create(path, pw * K, ph * K);
    if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS)
    {
        cairo_surface_destroy(s);
        return 0;
    }
    cairo_t *cr = cairo_create(s);
    RenderFlushFontCache();
    if (cairo_status(cr) != CAIRO_STATUS_SUCCESS)
    {
        cairo_destroy(cr);
        cairo_surface_destroy(s);
        return 0;
    }
    /* PDF 里不画页面阴影，只画页内容 */
    cairo_scale(cr, K, K);
    RenderSetGuides(0);
    for (int i = 0; i < L->n; i++)
    {
        RenderPage(cr, d, L, i, 0, 0, 1.0);
        cairo_show_page(cr);
    }
    cairo_destroy(cr);
    cairo_surface_finish(s);
    int bad = (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS);
    cairo_surface_destroy(s);
    RenderFlushFontCache();
    RenderSetGuides(1);
    return bad ? 0 : 1;
}
