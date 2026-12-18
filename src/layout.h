/*
 * layout.h - 行盒断行、段落流、分页
 */
#ifndef QLAYOUT_H
#define QLAYOUT_H

#include "qdoc.h"

typedef struct {
    int par;
    int s, e;      /* 段落内字符偏移 [s,e) */
    int x0;        /* 行左端（内容坐标） */
    int w;         /* 行宽 */
    int y;         /* 页内顶 */
    int h;         /* 行高 */
    int base;      /* 基线距行顶 */
} QLine;

/* 表格一行的外框，绘制边框/表头底色用 */
typedef struct {
    int page;
    int par;                 /* 该行段落号 */
    int x, y, w, h;
    int cols;
    int colx[QTBL_MAXCOL + 1];   /* 各列左边界（页内坐标） */
    int first;                   /* 1 = 表头行 */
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
} QLayout;

void LayoutBuild(QLayout *L, const QDoc *d);
void LayoutFree(QLayout *L);

int  LayoutCaretRect(const QLayout *L, const QDoc *d, int pos, int *page, int *x, int *y, int *h);
int  LayoutHitTest(const QLayout *L, const QDoc *d, int page, int x, int y);
int  LayoutPageAtY(const QLayout *L, int docY);

/* 绘制与度量用 */
HFONT LayoutFont(int pt, int bold, int *h, int *asc);
int   LayoutCharW(int pt, int bold, wchar_t c);
int   LayoutRangeW(const QPara *p, int from, int to);

#endif
