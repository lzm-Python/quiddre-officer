/*
 * qref.h - Qref 纯表格模型（Quiddre Officer 0.9.4）
 *
 * 和文档模型 QDoc 完全分开：Qref 只有格子，没有段落、没有页。
 * 一个 .qref 文件 = 一张表：行列数 + 列宽 + 每格的文字（可选：格里一张图片）。
 * 单元格文字是单行的，换行/制表符用转义写进文件；图片按 base64 内嵌，文件仍是纯文本。
 */
#ifndef QREF_H
#define QREF_H

#include <wchar.h>

#define QREF_MAXCOL 32
#define QREF_MINCOL 4
#define QREF_DEFCOLW 112
#define QREF_ROWH 24

#ifdef _WIN32
#define QREF_PATH wchar_t
#else
#define QREF_PATH char
#endif

typedef struct {
    wchar_t *t;      /* 文字（NUL 结尾） */
    int      len;
    int      cap;
    unsigned char *img;   /* 格里内嵌的图片原始字节，无则 NULL */
    int      imgLen;
} QRefCellT;

typedef struct {
    int r1, c1, r2, c2;   /* 合并区左上 / 右下（含端点，0 基） */
} QRefMerge;

#define QREF_MAXMERGE 64

typedef struct {
    int rows, cols;
    QRefCellT *c;                 /* rows*cols，行优先 */
    int cw[QREF_MAXCOL];         /* 列宽 px */
    int *rh;                     /* 每行行高 px，NULL = 全部 QREF_ROWH */
    QRefMerge mg[QREF_MAXMERGE]; /* 合并单元格区 */
    int nmg;
    int cr, cc, ce;              /* 当前格行列 + 格内光标 */
    int dirty;
} QRef;

/* ---- 生命周期 ---- */
void QRefInit(QRef *s);                       /* 24 行 × 8 列空表 */
void QRefFree(QRef *s);
void QRefReset(QRef *s, int rows, int cols);  /* 清空内容，保留尺寸 */

/* ---- 格子 ---- */
const wchar_t *QRefCell(const QRef *s, int r, int c);
int  QRefCellLen(const QRef *s, int r, int c);
void QRefSetCell(QRef *s, int r, int c, const wchar_t *t);
void QRefInsert(QRef *s, int r, int c, int at, const wchar_t *t, int n);
void QRefErase(QRef *s, int r, int c, int at, int n);   /* 从 at 删 n 个字符 */

/* ---- 格子里的图片 ---- */
int  QRefSetCellImage(QRef *s, int r, int c, const unsigned char *bytes, int len);
int  QRefCellImage(const QRef *s, int r, int c, int *len);   /* 无图返回 NULL */
const unsigned char *QRefCellImagePtr(const QRef *s, int r, int c, int *len);
void QRefClearCellImage(QRef *s, int r, int c);

/* ---- 行高（格里放图片时行会长高） ---- */
int  QRefRowH(const QRef *s, int r);
void QRefSetRowH(QRef *s, int r, int h);
int  QRefRowsHeight(const QRef *s);      /* 全表总高，界面算滚动用 */

/* ---- 结构 ---- */
int  QRefAddRow(QRef *s, int at);   /* 在 at 行下面插一行，返回新行号 */
int  QRefAddCol(QRef *s, int at);   /* 在 at 列右面插一列，返回新列号 */
int  QRefDelRow(QRef *s, int at);
int  QRefDelCol(QRef *s, int at);
void QRefClearAll(QRef *s);         /* 只清文字，不动行列数 */

/* ---- 合并单元格 ---- */
int  QRefAddMerge(QRef *s, int r1, int c1, int r2, int c2);   /* 规范化并去重，返回合并数 */
int  QRefMergeAt(const QRef *s, int r, int c, int *r1, int *c1, int *r2, int *c2); /* 命中返回 1 */
void QRefDelMerge(QRef *s, int r, int c);                      /* 拆掉盖住该格的合并 */
int  QRefMergeCount(const QRef *s);

/* ---- 存储 ---- */
int  QRefSave(const QRef *s, const QREF_PATH *path);   /* QREF 3，UTF-8（读兼容 1/2） */
int  QRefLoad(QRef *s, const QREF_PATH *path);
int  QRefTxtSave(const QRef *s, const QREF_PATH *path);/* TSV，给 Excel/WPS 吃 */

#endif
