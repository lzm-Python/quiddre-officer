/*
 * layout.h - 行盒断行、段落流、分页
 * 0.9.0：页面度量进文档（纸张/四边距）、段前段后距、项目符号与编号、
 *        表格 colspan/rowspan/独立边框/表头跨页重复
 */
#ifndef QLAYOUT_H
#define QLAYOUT_H

#include "qdoc.h"

typedef struct {
    int par;
    int s, e;      /* 段落内字符偏移 [s,e) */
    int x0;        /* 行左端（页面坐标） */
    int w;         /* 行宽 */
    int y;         /* 页内顶 */
    int h;         /* 行高 */
    int base;      /* 基线距行顶 */
    int mk;        /* 列表标记：0 无 1 点 2 编号 */
    int mn;        /* 编号值 */
    int ms;        /* 标记字号（磅） */
} QLine;

/* 表格一行的外框 + 每格盒子（跨列/跨行后每格是一块矩形） */
#define QFRAG_MAXBOX QTBL_MAXCOL
typedef struct {
    int x, w, y, h;
    unsigned char bd;   /* bit0 上 bit1 右 bit2 下 bit3 左 */
    int fill;           /* 1 = 表头底色 */
    int clipped;        /* 1 = 本格被分页切开，只画上半 */
} QCellBox;

typedef struct {
    int page;
    int par;                 /* 该行段落号 */
    int x, y, w, h;
    int cols;
    int nbox;
    QCellBox box[QFRAG_MAXBOX];
    int first;                   /* 1 = 表头行 */
    int cont;                    /* 1 = 跨页后重复出来的表头 */
} QTableFrag;

typedef struct {
    QLine *lines;
    int    n, cap;
} QPage;

typedef struct {
    QPage      *pages;
    int         n, cap;
    QTableFrag *frags;
    int         nfrag, capfrag;
    int pw, ph, ml, mt, mr, mb;   /* 本次排版的页面度量（来自文档） */
} QLayout;

void LayoutBuild(QLayout *L, const QDoc *d);
void LayoutFree(QLayout *L);

int  LayoutCaretRect(const QLayout *L, const QDoc *d, int pos, int *page, int *x, int *y, int *h);
int  LayoutHitTest(const QLayout *L, const QDoc *d, int page, int x, int y);
int  LayoutPageAtY(const QLayout *L, int docY);
int  LayoutTopLine(const QLayout *L, int par);   /* 该段第一行所在页，找不到 -1 */

/* 绘制与度量用 */
HFONT LayoutFont(int pt, int bold, int *h, int *asc);
HFONT LayoutFontEx(int pt, int bold, int italic, int face, int *h, int *asc);  /* 1.2 */
int   LayoutCharW(int pt, int bold, wchar_t c);
int   LayoutCharWEx(int pt, int bold, int italic, int face, wchar_t c);         /* 1.2 */
int   LayoutRangeW(const QPara *p, int from, int to);

#endif
