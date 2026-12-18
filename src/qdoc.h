/*
 * qdoc.h - Quiddre Officer 文档模型
 * 段落流 + 字符 run。坐标与度量全部按 96dpi 文档单位，绘制时再缩放。
 * 0.7.0：run 增加图片种类（内联图），文档增加页眉/页脚。
 */
#ifndef QDOC_H
#define QDOC_H

#include <windows.h>

#define PAGE_W    794          /* A4 @96dpi */
#define PAGE_H    1123
#define MARGIN    96           /* 2.54cm */
#define CONTENT_W (PAGE_W - 2 * MARGIN)
#define CONTENT_H (PAGE_H - 2 * MARGIN)

#define QIMG_CH   ((wchar_t)0xFFFC)   /* 内联图在正文里占一个字符位 */
#define QCELL_CH  ((wchar_t)0x0007)   /* 表格单元格分隔符：零宽、不可删 */
#define QTBL_MAXCOL 16

/* 表格：一行 = 一个段落；行内用 QCELL_CH 分隔单元格 */
typedef struct {
    int rows;                  /* 逻辑行数（与段落数保持一致） */
    int cols;
    int colw[QTBL_MAXCOL];     /* 各列宽 px，合计 = CONTENT_W */
} QTable;

typedef struct {
    wchar_t *text;
    int      len;
    int      cap;
    int      size;      /* 磅 */
    int      bold;
    int      under;
    int      kind;      /* 0 文字 1 图片 */
    unsigned char *img; /* 图片原始字节（PNG / JPEG / BMP / GIF），kind=1 时有效 */
    int      imglen;
    int      imgW;      /* 显示宽 px@96dpi */
    int      imgH;      /* 显示高 */
} QRun;

typedef struct {
    QRun *runs;
    int   nrun;
    int   caprun;
    int   len;          /* 字符总数（不含段落符） */
    int   align;        /* 0 左 1 中 2 右 */
    int   line;         /* 0 单倍 1 1.5 2 双倍 */
    int   indent;       /* 首行缩进两字 */
    int   inTable;      /* 1 = 本段是表格的一行 */
    int   tbl;          /* 表号 */
    int   row;          /* 表内第几行 */
} QPara;

typedef struct {
    QPara *paras;
    int    npar;
    int    cappar;
    int    pos;         /* 插入点（扁平偏移） */
    int    anchor;      /* 选区另一端 */
    int    curSize;     /* 输入格式 */
    int    curBold;
    int    curUnder;
    wchar_t header[256];/* 页眉，{P} 当前页 {N} 总页数 */
    wchar_t footer[256];/* 页脚 */
    QTable *tbls;
    int     ntbl;
    int     captbl;
} QDoc;

/* ---- 生命周期 ---- */
void  QDocInit(QDoc *d);
void  QDocFree(QDoc *d);
void  QDocClear(QDoc *d);
QDoc *QDocClone(const QDoc *d);
void  QDocCopy(QDoc *dst, const QDoc *src);

/* ---- 位置换算 ---- */
int  QDocTotal(const QDoc *d);
int  QDocTextLen(const QDoc *d);   /* 真实字数：不含单元格分隔符与图片占位 */
void QDocLocate(const QDoc *d, int pos, int *par, int *off);
int  QDocOffset(const QDoc *d, int par, int off);
int  QDocParaLen(const QDoc *d, int par);

/* ---- 编辑（pos/anchor 同步维护） ---- */
void QDocInsert(QDoc *d, const wchar_t *s, int n, int size, int bold, int under);
void QDocDeleteSel(QDoc *d);
void QDocDeleteRange(QDoc *d, int from, int to);
void QDocSplitPara(QDoc *d);
void QDocAppendChar(QDoc *d, wchar_t c);   /* 用 curSize/curBold/curUnder */
void QDocSetParaAttr(QDoc *d, int from, int to, int what, int val);
void QDocSetCharAttr(QDoc *d, int from, int to, int what, int val);
void QDocSyncCaretFmt(QDoc *d);
int  QDocCharFmtAt(const QDoc *d, int pos, int *size, int *bold, int *under);

/* ---- 图片 ---- */
int  QDocImgProbe(const wchar_t *path, int *w, int *h);            /* 读文件头取宽高 */
int  QDocInsertImage(QDoc *d, const wchar_t *path, int w, int h);  /* 在光标处插入内联图 */

/* ---- 表格 ---- */
int  QDocInsertTable(QDoc *d, int rows, int cols);   /* 在光标段落之后插入表格，返回表号，-1 失败 */
int  QDocTableAddRow(QDoc *d, int par);              /* 在第 par 行后加一行，返回新行段落号 */
int  QDocTableOf(const QDoc *d, int par);            /* 段落所属表号，-1 = 不是表格行 */
int  QDocCellCount(const QPara *p);                  /* 本行单元格数 */
void QDocCellAt(const QPara *p, int off, int *cell); /* 偏移落在第几格 */
void QDocCellSpan(const QPara *p, int cell, int *s, int *e);
int  QDocTableEnd(const QDoc *d, int par);           /* 该表最后一行的段落号 */

/* ---- 存储 ---- */
int  QrofSave(const QDoc *d, const wchar_t *path);
int  QrofLoad(QDoc *d, const wchar_t *path);
int  TxtSave(const QDoc *d, const wchar_t *path);

#endif
