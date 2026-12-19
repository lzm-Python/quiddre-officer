/*
 * qref.h - Qref 纯表格模型（Quiddre Officer 0.9.2）
 *
 * 和文档模型 QDoc 完全分开：Qref 只有格子，没有段落、没有页。
 * 一个 .qref 文件 = 一张表：行列数 + 列宽 + 每格的文字。
 * 单元格文字是单行的，换行/制表符用转义写进文件。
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
} QRefCellT;

typedef struct {
    int rows, cols;
    QRefCellT *c;                 /* rows*cols，行优先 */
    int cw[QREF_MAXCOL];         /* 列宽 px */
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

/* ---- 结构 ---- */
int  QRefAddRow(QRef *s, int at);   /* 在 at 行下面插一行，返回新行号 */
int  QRefAddCol(QRef *s, int at);   /* 在 at 列右面插一列，返回新列号 */
int  QRefDelRow(QRef *s, int at);
int  QRefDelCol(QRef *s, int at);
void QRefClearAll(QRef *s);         /* 只清文字，不动行列数 */

/* ---- 存储 ---- */
int  QRefSave(const QRef *s, const QREF_PATH *path);   /* QREF 1，UTF-8 */
int  QRefLoad(QRef *s, const QREF_PATH *path);
int  QRefTxtSave(const QRef *s, const QREF_PATH *path);/* TSV，给 Excel/WPS 吃 */

#endif
