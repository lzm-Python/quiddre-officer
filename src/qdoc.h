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

/* 3.1 内置段落样式号 */
#define QSTY_BODY  0
#define QSTY_H1    1
#define QSTY_H2    2
#define QSTY_H3    3
#define QSTY_TOCH  4     /* 目录标题 */
#define QSTY_TOC   5     /* 目录条目 */
#define QSTY_COUNT 6

/* 样式：套用时把下面的具体值写进段落与 run */
typedef struct {
    wchar_t      name[16];
    int          size;      /* 字号（磅） */
    int          bold;
    int          italic;
    int          face;      /* 与 QRun.face 同义 */
    int          align;     /* 0 左 1 中 2 右 */
    int          line;      /* 0/1/2 */
    int          indent;    /* 1 = 首行缩进两字 */
    int          sb, sa;    /* 段前/段后（磅） */
    unsigned int color;
} QStyle;

#define QIMG_CH   ((wchar_t)0xFFFC)   /* 内联图在正文里占一个字符位 */
#define QCELL_CH  ((wchar_t)0x0007)   /* 表格单元格分隔符：零宽、不可删 */
#define QTBL_MAXCOL 16

/* 表格：一行 = 一个段落；行内用 QCELL_CH 分隔单元格 */
typedef struct {
    int rows;                  /* 逻辑行数（与段落数保持一致） */
    int cols;
    int colw[QTBL_MAXCOL];     /* 各列宽 px，合计 = 版心宽 */
    int hdr;                   /* 表头行数（跨页时重复），0 = 无 */
} QTable;

typedef struct {
    wchar_t *text;
    int      len;
    int      cap;
    int      size;      /* 磅 */
    int      bold;
    int      under;
    int      italic;    /* 1.2：斜体 */
    int      vert;      /* 1.2：0 正常 1 上标 -1 下标 */
    int      face;      /* 1.2：字体族 0 默认 1 宋体 2 黑体 3 楷体 4 仿宋 5 雅黑 6 Arial 7 Times */
    unsigned int color; /* 1.2：0xRRGGBB，0 = 默认黑 */
    int      kind;      /* 0 文字 1 图片 */
    unsigned char *img; /* 图片原始字节（PNG / JPEG / BMP / GIF），kind=1 时有效 */
    int      imglen;
    int      imgW;      /* 显示宽 px@96dpi */
    int      imgH;      /* 显示高 */
    int      rev;       /* 3.2：0 原文 1 插入（修订） 2 删除（修订） */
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
    int   sb;           /* 段前距（磅） */
    int   sa;           /* 段后距（磅） */
    int   list;         /* 0 无 1 项目符号 2 编号 */
    int   sty;          /* 3.1：QSTY_* 段落样式号 */
    int   tocSrc;       /* 3.1：目录条目对应的标题段号，-1 = 无 */
    unsigned char cspan[QTBL_MAXCOL];    /* 该格跨几列 */
    unsigned char crspan[QTBL_MAXCOL];   /* 该格跨几行 */
    unsigned char cborder[QTBL_MAXCOL];  /* 该格四边：bit0 上 bit1 右 bit2 下 bit3 左 */
} QPara;

typedef struct {
    int par;                 /* 3.2：批注所在段落号 */
    int off;                 /* 段内起始偏移（字符） */
    int len;                 /* 覆盖字符数，0 = 只挂在插入点 */
    wchar_t author[24];
    wchar_t text[512];
    int solved;              /* 1 = 已处理（导出到 docx 时标 done） */
} QCmt;

typedef struct {
    QPara *paras;
    int    npar;
    int    cappar;
    int    pos;         /* 插入点（扁平偏移） */
    int    anchor;      /* 选区另一端 */
    int    curSize;     /* 输入格式 */
    int    curBold;
    int    curUnder;
    int    curItalic;
    int    curVert;
    int    curFace;
    unsigned int curColor;
    wchar_t header[256];/* 页眉，{P} 当前页 {N} 总页数 */
    wchar_t footer[256];/* 页脚 */
    QTable *tbls;
    int     ntbl;
    int     captbl;
    int     pw, ph;                 /* 纸张尺寸 px@96dpi */
    int     ml, mt, mr, mb;         /* 四边距 */
    /* 3.1：样式表与目录状态 */
    QStyle  stys[QSTY_COUNT];
    int     tocPar;                 /* 目录标题段号，-1 = 没有目录 */
    int     tocN;                   /* 目录条目段数 */
    int     tocLv;                  /* 收集到几级标题 1..3 */
    /* 3.2：批注与修订 */
    QCmt   *cmts;                   /* 批注数组 */
    int     ncmt;
    int     cacmt;
    int     track;                  /* 1 = 修订模式（输入标插入、删除标删除线） */
} QDoc;

/* 版心 */
#define QDocCW(d) ((d)->pw - (d)->ml - (d)->mr)
#define QDocCH(d) ((d)->ph - (d)->mt - (d)->mb)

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
void QDocSetCharAttr(QDoc *d, int from, int to, int what, int val); /* what 3 斜体 4 上下标 5 字体族 */
void QDocSetCharColor(QDoc *d, int from, int to, unsigned int rgb); /* 1.2：0xRRGGBB */
void QDocSyncCaretFmt(QDoc *d);
int  QDocCharFmtAt(const QDoc *d, int pos, int *size, int *bold, int *under);
/* 1.2：取光标处的完整字符格式（含斜体/上下标/字体族/颜色） */
int  QDocCharFmtEx(const QDoc *d, int pos, int *size, int *bold, int *under,
                   int *italic, int *vert, int *face, unsigned int *color);
/* 1.2：批量设当前输入格式（斜体/上下标/字体族/颜色），不影响已有文字 */
void QDocSetCurExt(QDoc *d, int italic, int vert, int face, unsigned int color);
/* 1.2：字体族名（face 索引 → UTF-8 名，写文件用） */
const char *QDocFaceName(int face);
const wchar_t *QDocFaceW(int face);
int  QDocFaceFromName(const wchar_t *name);

/* ---- 图片 ---- */
int  QDocImgProbe(const wchar_t *path, int *w, int *h);            /* 读文件头取宽高 */
int  QDocInsertImage(QDoc *d, const wchar_t *path, int w, int h);
/* 直接喂字节（PNM 先转成 PNG 再走这条） */
int  QDocInsertImageBytes(QDoc *d, const unsigned char *data, int n, int w, int h);  /* 在光标处插入内联图 */

/* ---- 表格 ---- */
int  QDocInsertTable(QDoc *d, int rows, int cols);   /* 在光标段落之后插入表格，返回表号，-1 失败 */
int  QDocTableAddRow(QDoc *d, int par);              /* 在第 par 行后加一行，返回新行段落号 */
int  QDocTableOf(const QDoc *d, int par);            /* 段落所属表号，-1 = 不是表格行 */
int  QDocCellCount(const QPara *p);                  /* 本行单元格数 */
void QDocCellAt(const QPara *p, int off, int *cell); /* 偏移落在第几格 */
void QDocCellSpan(const QPara *p, int cell, int *s, int *e);
int  QDocTableEnd(const QDoc *d, int par);           /* 该表最后一行的段落号 */
int  QDocTableMerge(QDoc *d, int par, int cell, int colspan, int rowspan); /* 合并单元格 */
int  QDocTableBorder(QDoc *d, int par, int cell, int mask, int on);        /* 改边框 */
int  QDocTableHeader(QDoc *d, int par, int rows);    /* 设表头行数 */

/* ---- 页面 ---- */
void QDocPageSetup(QDoc *d, int paper, int ml, int mt, int mr, int mb);  /* paper 0=A4 1=Letter */
int  QDocSetList(QDoc *d, int from, int to, int kind);   /* 0 无 1 点 2 编号 */
int  QDocSetSpacing(QDoc *d, int from, int to, int before, int after); /* 磅 */

/* ---- 结构：插/删整段（3.1，给目录重排用；pos/anchor 自动跟着走 ---- */
int  QDocInsPara(QDoc *d, int at, int size);
int  QDocDelPara(QDoc *d, int at, int npar);

/* ---- 3.2 批注与修订 ---- */
int  QDocCmtAdd(QDoc *d, int par, int off, int len, const wchar_t *author, const wchar_t *text);
int  QDocCmtDel(QDoc *d, int idx);
int  QDocCmtAt(const QDoc *d, int par, int off);
void QDocCmtClear(QDoc *d);
int  QDocSetRevRange(QDoc *d, int from, int to, int rev);
int  QDocRevCount(const QDoc *d);
int  QDocAcceptAll(QDoc *d);
int  QDocRejectAll(QDoc *d);

/* ---- 存储 ---- */
int  QrofSave(const QDoc *d, const wchar_t *path);
int  QrofLoad(QDoc *d, const wchar_t *path);
int  QDocxLoad(QDoc *d, const wchar_t *path);   /* 读 DOCX（只读，不写） */
int  QDocRowSetText(QDoc *d, int par, const wchar_t *s, int n); /* 整行重设文字（格用 QCELL_CH 分隔） */
int  TxtSave(const QDoc *d, const wchar_t *path);

#endif
