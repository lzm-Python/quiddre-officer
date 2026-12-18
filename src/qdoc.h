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
} QDoc;

/* ---- 生命周期 ---- */
void  QDocInit(QDoc *d);
void  QDocFree(QDoc *d);
void  QDocClear(QDoc *d);
QDoc *QDocClone(const QDoc *d);
void  QDocCopy(QDoc *dst, const QDoc *src);

/* ---- 位置换算 ---- */
int  QDocTotal(const QDoc *d);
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

/* ---- 存储 ---- */
int  QrofSave(const QDoc *d, const wchar_t *path);
int  QrofLoad(QDoc *d, const wchar_t *path);
int  TxtSave(const QDoc *d, const wchar_t *path);

#endif
