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
    wchar_t *f;      /* 1.2：公式源（含开头的 =），无则 NULL */
    int      flen, fcap;
    wchar_t *v;      /* 公式求值结果缓存 */
    int      vlen, vcap;
    double   vnum;   /* 3.0：公式结果的数值缓存（写回 xls/xlsx 用） */
    unsigned char vkind;  /* 0 数字 1 文本 2 布尔 3 错误 */
    unsigned char verr;   /* vkind==3 时的错误码 */
    unsigned char fmt;   /* 数字格式：0 常规 1 两位小数 2 千分位 3 百分比 4 货币 5 整数 */
    unsigned char rev;   /* 3.3：修订标记 0 无 1 新增 2 删除 */
} QRefCellT;

typedef struct {
    int r1, c1, r2, c2;   /* 合并区左上 / 右下（含端点，0 基） */
} QRefMerge;

/* 3.2：单元格批注（3.3 起一格可挂多条，正文上限 511 字） */
typedef struct {
    int r, c;             /* 所在格子（0 基） */
    int solved;           /* 1 = 已处理 */
    wchar_t author[32];
    wchar_t text[512];
} QRefCmt;

#define QREF_MAXMERGE 64
#define QREF_MAXSHEET 16

/* 1.2：非当前工作表的快照 */
typedef struct {
    wchar_t name[32];
    int rows, cols;
    QRefCellT *c;
    int cw[QREF_MAXCOL];
    int *rh;
    QRefMerge mg[QREF_MAXMERGE];
    int nmg;
    int frzR, frzC;              /* 2.4：冻结行数 / 冻结列数 */
    unsigned char *hid;          /* 2.4：被筛选隐藏的行（rows 长，1 = 隐藏） */
    QRefCmt *cmts;               /* 3.2：这张表的批注 */
    int ncmt, cacmt;
    int track;                   /* 3.3：这张表的修订开关 */
} QRefSheet;

typedef struct {
    int rows, cols;
    QRefCellT *c;                 /* rows*cols，行优先（当前工作表） */
    int cw[QREF_MAXCOL];         /* 列宽 px */
    int *rh;                     /* 每行行高 px，NULL = 全部 QREF_ROWH */
    QRefMerge mg[QREF_MAXMERGE]; /* 合并单元格区 */
    int nmg;
    int frzR, frzC;              /* 2.4：冻结行数 / 冻结列数（0 = 不冻） */
    unsigned char *hid;          /* 2.4：筛选隐藏标记，rows 长，1 = 这一行不显示 */
    int cr, cc, ce;              /* 当前格行列 + 格内光标 */
    int dirty;
    QRefSheet *slots;            /* 1.2：各表元信息；cur 位置为空壳（内容在本体） */
    int nslots;
    int cur;
    QRefCmt *cmts;               /* 3.2：当前表的批注 */
    int ncmt, cacmt;
    int track;                   /* 3.3：当前表的修订开关（0 关 1 开） */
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

/* ---- 3.2 批注 ---- */
int  QRefCmtAdd(QRef *s, int r, int c, const wchar_t *author, const wchar_t *text); /* 追加一条，返回该表批注总数 */
int  QRefCmtCount(const QRef *s);
const QRefCmt *QRefCmtRef(const QRef *s, int i);
int  QRefCmtAt(const QRef *s, int r, int c);          /* 该格第一条的全局下标，无则 -1 */
int  QRefCmtCountAt(const QRef *s, int r, int c);     /* 3.3：这一格挂了几条 */
int  QRefCmtIdxAt(const QRef *s, int r, int c, int k);/* 3.3：这一格第 k 条（0 基）的全局下标 */
int  QRefCmtDel(QRef *s, int i);
int  QRefCmtDelLast(QRef *s, int r, int c);           /* 3.3：删这一格最后一条 */
int  QRefCmtSolve(QRef *s, int i);
void QRefCmtClear(QRef *s);

/* ---- 3.3 表格修订 ---- */
int  QRefRevCount(const QRef *s);                     /* 带上修订标记的格子数 */
int  QRefCellRev(const QRef *s, int r, int c);        /* 0 无 1 新增 2 删除 */
int  QRefRevMark(QRef *s, int r, int c, int kind);    /* 打标记，kind=0 清除 */
int  QRefEnsure(QRef *s, int rows, int cols);            /* 3.6：网格至少撑到 rows×cols */
int  QRefRevAcceptAll(QRef *s);                       /* 接受：新增转正、删除真删，返回处理格数 */
int  QRefRevRejectAll(QRef *s);                       /* 拒绝：新增撤掉、删除复原，返回处理格数 */
void QRefSetTrack(QRef *s, int on);
int  QRefTrack(const QRef *s);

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

QRefCellT *QRefCellP(QRef *s, int r, int c);

/* ---- 1.2：多工作表 ---- */
int  QRefSheetCount(const QRef *s);
int  QRefSheetCur(const QRef *s);
const wchar_t *QRefSheetName(const QRef *s, int i);
void QRefSheetRename(QRef *s, int i, const wchar_t *name);
int  QRefSheetSelect(QRef *s, int i);
int  QRefSheetAdd(QRef *s, const wchar_t *name);
int  QRefSheetDel(QRef *s, int i);

/* ---- 1.2：公式与数字格式 ---- */
void QRefSetFormula(QRef *s, int r, int c, const wchar_t *expr);
const wchar_t *QRefFormula(const QRef *s, int r, int c);
void QRefRecalc(QRef *s);
const wchar_t *QRefDisp(const QRef *s, int r, int c, wchar_t *buf, int cap);
void QRefFormatNum(const QRef *s, int r, int c, double v, wchar_t *out, int cap);
void QRefSetFmt(QRef *s, int r, int c, int fmt);
int  QRefCellFmt(const QRef *s, int r, int c);
double QCalcEvalExpr(QRef *s, const wchar_t *expr, int *ok);
double QRefCellResult(const QRef *s, int r, int c, int *kind);   /* 3.0：公式格的缓存结果 */

/* ---- 2.4：冻结 / 排序 / 筛选 ---- */
void QRefSetFreeze(QRef *s, int rows, int cols);
int  QRefFrzR(const QRef *s);
int  QRefFrzC(const QRef *s);
int  QRefSortRows(QRef *s, int byCol, int asc);        /* 整行重排，合并区会清掉；返回 1 成功 */
int  QRefFilter(QRef *s, int byCol, const wchar_t *needle);  /* 包含匹配，needle 空 = 取消筛选 */
int  QRefRowHidden(const QRef *s, int r);
int  QRefHiddenCount(const QRef *s);
void QCalcNumStr(double v, wchar_t *out, int cap);

/* ---- 存储 ---- */
int  QRefSave(const QRef *s, const QREF_PATH *path);   /* QREF 7，UTF-8（读兼容 1/2/3/4/5/6） */
int  QRefLoad(QRef *s, const QREF_PATH *path);
int  QRefTxtSave(const QRef *s, const QREF_PATH *path);/* TSV，给 Excel/WPS 吃 */

#endif
