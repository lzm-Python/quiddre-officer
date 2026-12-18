/*
 * qrender.c - 命令行渲染器：qrof → 每页 PNG
 *   qrender in.qrof out-prefix [scale] [maxpages]
 *   用来在没有窗口的情况下验收排版、表格、分页。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <cairo/cairo.h>

#include "qdoc.h"
#include "layout.h"
#include "render.h"

static void W2U(const wchar_t *s, char *out, int cap)
{
    int o = 0;
    for (int i = 0; s[i] && o < cap - 5; i++)
    {
        unsigned int v = (unsigned int)s[i];
        if (v < 0x80) out[o++] = (char)v;
        else if (v < 0x800) { out[o++] = (char)(0xC0 | (v >> 6)); out[o++] = (char)(0x80 | (v & 0x3F)); }
        else if (v < 0x10000)
        {
            out[o++] = (char)(0xE0 | (v >> 12));
            out[o++] = (char)(0x80 | ((v >> 6) & 0x3F));
            out[o++] = (char)(0x80 | (v & 0x3F));
        }
        else
        {
            out[o++] = (char)(0xF0 | (v >> 18));
            out[o++] = (char)(0x80 | ((v >> 12) & 0x3F));
            out[o++] = (char)(0x80 | ((v >> 6) & 0x3F));
            out[o++] = (char)(0x80 | (v & 0x3F));
        }
    }
    out[o] = 0;
}

int main(int argc, char **argv)
{
    if (argc < 3)
    {
        fprintf(stderr, "用法: qrender in.qrof out-prefix [scale] [maxpages]\n");
        return 2;
    }
    wchar_t wpath[1024];
    {
        int n = MultiByteToWideChar(CP_UTF8, 0, argv[1], -1, NULL, 0);
        MultiByteToWideChar(CP_UTF8, 0, argv[1], -1, wpath, n);
    }

    QDoc d;
    QDocInit(&d);
    if (!QrofLoad(&d, wpath))
    {
        fprintf(stderr, "读不出来: %s\n", argv[1]);
        return 1;
    }

    QLayout L;
    memset(&L, 0, sizeof(L));
    LayoutBuild(&L, &d);

    double scale = argc > 3 ? atof(argv[3]) : 1.0;
    if (scale <= 0.05) scale = 1.0;
    int maxp = argc > 4 ? atoi(argv[4]) : 999;

    printf("段落=%d 表=%d 页=%d 字=%d\n", d.npar, d.ntbl, L.n, QDocTextLen(&d));

    for (int i = 0; i < L.n && i < maxp; i++)
    {
        int w = (int)(PAGE_W * scale + 0.5), h = (int)(PAGE_H * scale + 0.5);
        cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
        cairo_t *cr = cairo_create(s);
        cairo_set_source_rgb(cr, 1, 1, 1);
        cairo_paint(cr);
        RenderPage(cr, &d, &L, i, 0, 0, scale);
        char path[1200];
        snprintf(path, sizeof(path), "%s-p%d.png", argv[2], i + 1);
        cairo_surface_write_to_png(s, path);
        cairo_destroy(cr);
        cairo_surface_destroy(s);
        printf("写出 %s (%dx%d)\n", path, w, h);
    }

    LayoutFree(&L);
    QDocFree(&d);
    return 0;
}
