/*
 * render.c - cairo 页面绘制
 */
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <wchar.h>

#include <pango/pangocairo.h>

#include "render.h"

/* 垫层里的编码转换与字体描述（见 shim.c） */
PangoFontDescription *qplat_font_desc(int pt, int bold);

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
struct LEnt { int pt, bold; wchar_t c; PangoLayout *lay; void *desc; };
static struct LEnt g_lc[LC];

static PangoLayout *CharLayout(cairo_t *cr, int pt, int bold, wchar_t c, int *w, int *baseline)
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
    PangoFontDescription *d = qplat_font_desc(pt, bold);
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

    e->pt = pt; e->bold = bold; e->c = c; e->lay = lay; e->desc = d;
    if (w) { int pw = 0, ph = 0; pango_layout_get_pixel_size(lay, &pw, &ph); *w = pw; }
    if (baseline) *baseline = pango_layout_get_baseline(lay) / PANGO_SCALE;
    return lay;
}

int RenderCharW(int pt, int bold, wchar_t c)
{
    cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 8, 8);
    cairo_t *cr = cairo_create(s);
    int w = 0;
    CharLayout(cr, pt, bold, c, &w, NULL);
    cairo_destroy(cr);
    cairo_surface_destroy(s);
    return w;
}

/* 画一串同格式文字：逐字走，位置与 LayoutCharW 完全对齐 */
static void DrawText(cairo_t *cr, int pt, int bold, int under,
                     const wchar_t *s, int from, int to, int x, int baseline,
                     double r, double g, double b)
{
    cairo_set_source_rgb(cr, r, g, b);
    int xx = x;
    for (int i = from; i < to; i++)
    {
        wchar_t c = s[i];
        if (c == QCELL_CH || c == QIMG_CH) continue;
        if (c == L'\r' || c == L'\n') continue;
        int w = 0, base = 0;
        PangoLayout *lay = CharLayout(cr, pt, bold, c, &w, &base);
        cairo_move_to(cr, xx, baseline - base);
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

static cairo_surface_t *LoadImg(const unsigned char *p, int n)
{
    if (!p || n <= 0) return NULL;
    /* 只认 PNG（Linux 版先这样，JPEG 走后续版本） */
    static const unsigned char sig[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n' };
    if (n < 8 || memcmp(p, sig, 8) != 0) return NULL;
    struct MemRead m = { p, (size_t)n, 0 };
    cairo_surface_t *s = cairo_image_surface_create_from_png_stream(MemPngRead, &m);
    if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(s); return NULL; }
    return s;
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
    return (double)L->n * (PAGE_H * s + QPAGE_GAP) - QPAGE_GAP;
}

void RenderPage(cairo_t *cr, const QDoc *d, const QLayout *L, int page,
                double ox, double oy, double s)
{
    if (page < 0 || page >= L->n) return;
    const QPage *pg = &L->pages[page];

    cairo_save(cr);
    cairo_translate(cr, ox, oy);
    cairo_scale(cr, s, s);

    /* 纸面 */
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_rectangle(cr, 0, 0, PAGE_W, PAGE_H);
    cairo_fill(cr);

    /* 页边距参考线 */
    cairo_set_source_rgb(cr, 0.91, 0.915, 0.925);
    cairo_set_line_width(cr, 1.0);
    const double dash[2] = { 3, 3 };
    cairo_set_dash(cr, dash, 2, 0);
    cairo_move_to(cr, MARGIN, 0);          cairo_line_to(cr, MARGIN, PAGE_H);
    cairo_move_to(cr, PAGE_W - MARGIN, 0); cairo_line_to(cr, PAGE_W - MARGIN, PAGE_H);
    cairo_move_to(cr, 0, MARGIN);          cairo_line_to(cr, PAGE_W, MARGIN);
    cairo_move_to(cr, 0, PAGE_H - MARGIN); cairo_line_to(cr, PAGE_W, PAGE_H - MARGIN);
    cairo_stroke(cr);
    cairo_set_dash(cr, NULL, 0, 0);

    /* 表头底色（在字下面） */
    for (int i = 0; i < L->nfrag; i++)
    {
        const QTableFrag *f = &L->frags[i];
        if (f->page != page || !f->first) continue;
        cairo_set_source_rgb(cr, 246 / 255.0, 247 / 255.0, 250 / 255.0);
        cairo_rectangle(cr, f->x, f->y, f->w, f->h);
        cairo_fill(cr);
    }

    /* 正文 */
    for (int li = 0; li < pg->n; li++)
    {
        const QLine *ln = &pg->lines[li];
        const QPara *p = &d->paras[ln->par];
        int x = ln->x0;
        int acc = 0;
        int baseline = ln->y + ln->base;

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

            /* a/b 是段落偏移，rn->text 是从 run 头开始的：要减掉 rs 才是数组下标。
               x0 已经是本行首字的 x，所以不在前面补偏移；
               DrawText 画完要把 x 推到本 run 末尾，否则多 run 的行会叠着画。 */
            int ra = a - rs, rb = b - rs;
            DrawText(cr, rn->size, rn->bold, rn->under, rn->text, ra, rb, x, baseline,
                     0.09, 0.09, 0.09);
            for (int k = ra; k < rb; k++)
                if (rn->text[k] != QCELL_CH && rn->text[k] != QIMG_CH)
                    x += RenderCharW(rn->size, rn->bold, rn->text[k]);
            for (int k = a; k < b; k++)
                if (rn->text[k] != QCELL_CH && rn->text[k] != QIMG_CH)
                    x += RenderCharW(rn->size, rn->bold, rn->text[k]);
        }
    }

    /* 表格框线（压在字上） */
    for (int i = 0; i < L->nfrag; i++)
    {
        const QTableFrag *f = &L->frags[i];
        if (f->page != page) continue;
        cairo_set_source_rgb(cr, 150 / 255.0, 153 / 255.0, 160 / 255.0);
        cairo_set_line_width(cr, 1.0);
        for (int c = 0; c <= f->cols && c < QTBL_MAXCOL + 1; c++)
        {
            int cxp = f->x + f->colx[c] - f->colx[0];
            if (c == 0) cxp = f->x;
            if (c == f->cols) cxp = f->x + f->w;
            cairo_move_to(cr, cxp + 0.5, f->y);
            cairo_line_to(cr, cxp + 0.5, f->y + f->h);
        }
        cairo_move_to(cr, f->x, f->y + 0.5);       cairo_line_to(cr, f->x + f->w, f->y + 0.5);
        cairo_move_to(cr, f->x, f->y + f->h - 0.5); cairo_line_to(cr, f->x + f->w, f->y + f->h - 0.5);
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
            int hx = MARGIN + (CONTENT_W - w) / 2;
            int hy = MARGIN / 2 - hh / 2 + hh;      /* 基线 */
            DrawText(cr, 9, 0, 0, hb, 0, (int)wcslen(hb), hx, hy, 0.44, 0.44, 0.44);
            cairo_set_source_rgb(cr, 200 / 255.0, 201 / 255.0, 205 / 255.0);
            cairo_set_line_width(cr, 1.0);
            cairo_move_to(cr, MARGIN, hy + 4.5);
            cairo_line_to(cr, MARGIN + CONTENT_W, hy + 4.5);
            cairo_stroke(cr);
        }
        if (d->footer[0])
        {
            wchar_t fb[300];
            FmtField(d->footer, fb, 300, page + 1, L->n);
            int w = 0;
            for (int i = 0; fb[i]; i++) w += RenderCharW(9, 0, fb[i]);
            int fx = MARGIN + (CONTENT_W - w) / 2;
            int fy = PAGE_H - MARGIN / 2 + 4;
            cairo_set_source_rgb(cr, 200 / 255.0, 201 / 255.0, 205 / 255.0);
            cairo_set_line_width(cr, 1.0);
            cairo_move_to(cr, MARGIN, fy - 6.5);
            cairo_line_to(cr, MARGIN + CONTENT_W, fy - 6.5);
            cairo_stroke(cr);
            DrawText(cr, 9, 0, 0, fb, 0, (int)wcslen(fb), fx, fy, 0.44, 0.44, 0.44);
        }
    }

    cairo_restore(cr);
}

void RenderView(cairo_t *cr, const QDoc *d, const QLayout *L,
                double s, double scrollY, int viewW, int viewH)
{
    double step = PAGE_H * s + QPAGE_GAP;
    cairo_set_source_rgb(cr, 0.925, 0.929, 0.937);
    cairo_paint(cr);

    int first = (int)(scrollY / step);
    if (first < 0) first = 0;
    for (int i = first; i < L->n; i++)
    {
        double oy = i * step - scrollY;
        if (oy > viewH) break;
        double ox = (viewW - PAGE_W * s) / 2;
        if (ox < 8) ox = 8;
        /* 页影 */
        cairo_set_source_rgba(cr, 0, 0, 0, 0.10);
        cairo_rectangle(cr, ox + 2, oy + 2, PAGE_W * s, PAGE_H * s);
        cairo_fill(cr);
        cairo_set_source_rgb(cr, 0.72, 0.73, 0.75);
        cairo_set_line_width(cr, 1.0);
        cairo_rectangle(cr, ox - 0.5, oy - 0.5, PAGE_W * s + 1, PAGE_H * s + 1);
        cairo_stroke(cr);
        RenderPage(cr, d, L, i, ox, oy, s);
    }
}
