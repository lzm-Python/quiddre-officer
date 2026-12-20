/*
 * render.h - 页面绘制（cairo + Pango）
 *   与 Windows 版 DrawPageTo 一一对应：同样的页边距参考线、页眉页脚位置、
 *   表格两阶段绘制、逐字定位，位置数字来自 layout.c，绘制只负责上色。
 */
#ifndef QRENDER_H
#define QRENDER_H

#include <cairo/cairo.h>
#include "qdoc.h"
#include "layout.h"

#define QPAGE_GAP 20

/* 缩放 s 下整个文档的像素高度 */
double RenderDocHeight(const QLayout *L, double s);

/* 画一页：文档坐标 × s，左上角落在 (ox, oy) */
void RenderPage(cairo_t *cr, const QDoc *d, const QLayout *L, int page,
                double ox, double oy, double s);

/* 画一个视口（含背景、页面阴影），scrollY 为文档像素偏移 */
void RenderView(cairo_t *cr, const QDoc *d, const QLayout *L,
                double s, double scrollY, int viewW, int viewH);

/* 是否绘制页边距参考线（导出 PDF 前关掉） */
void RenderSetGuides(int on);

/* 清字形缓存（换渲染目标前后必须调） */
void RenderFlushFontCache(void);

/* 导出 PDF（cairo PDF 后端，矢量、文字可选）；成功返回 1 */
int RenderExportPdf(const QDoc *d, const QLayout *L, const char *path);

/* 单字宽（与排版同源，供光标/选区精确定位） */
int RenderCharW(int pt, int bold, wchar_t c);
int RenderCharWEx(int pt, int bold, int italic, int face, wchar_t c);  /* 1.2 */

/* 从内存里的图片字节解出一张 cairo 表面（PNG / JPEG / BMP）；失败返回 NULL。
 * 幻灯片插图、表格格内图片都用它，调用方负责 cairo_surface_destroy。 */
cairo_surface_t *QImgLoad(const unsigned char *p, int n);

#endif
