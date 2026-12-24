/*
 * qrdm.h - QRDM 图表模型（Quiddre Officer 2.4）
 *
 * 命名跟着办公族走：Q + 三字母，前两位固定 QR，DM = Diagram。
 * 现有的 QROF（文档）/ QREF（表格）/ QRSL（幻灯）/ QRDM（图表）四件一套前缀。
 *
 * 一张图 = 若干节点 + 若干连线。流程图（flow）与思维导图（mind）共用这一套模型，
 * 靠 kind 区分默认布局和工具栏；落盘就是纯文本行式，跟 QRSL 同一个路子，方便 diff。
 *
 * 文件头 "QRDM 1"，之后每行一条记录：
 *   kind=flow|mind        图类型
 *   nextid=N              下一个可用节点号
 *   node <id> <parent> <x> <y> <w> <h> <shape> <fill> <ln> <col> "<text>"
 *   edge <from> <to> <kind> "<label>"
 *
 * 坐标是 960 × 540 画布上的像素；shape 0 矩形 1 圆角 2 菱形 3 椭圆 4 平行四边形
 * 5 文档形 6 数据库柱 7 注释框；kind 0 正交 1 曲线 2 直线。
 */
#ifndef QRDM_H
#define QRDM_H

#include <wchar.h>
#include "qsl.h"   /* 2.6 起：导图能转成幻灯大纲 */

#define QD_MAXTEXT 128
#define QD_MAXLABEL 64

/* 两端都用宽路径：Linux 侧 shim 的 CreateFileW 自己转 UTF-8 */
typedef wchar_t QD_PATH;

typedef struct {
    int id;
    int parent;          /* 0 = 根 */
    int x, y, w, h;      /* 画布坐标 */
    int shape;           /* 见文件头 */
    unsigned int fill;   /* 0xRRGGBB，0 = 用默认色 */
    unsigned int ln;
    int col;             /* 分支配色号（思维导图用） */
    wchar_t text[QD_MAXTEXT];
} QdNode;

typedef struct {
    int from, to;
    int kind;            /* 0 正交 1 曲线 2 直线 */
    wchar_t label[QD_MAXLABEL];
} QdEdge;

typedef struct {
    int kind;            /* 0 流程图 1 思维导图 */
    QdNode *nd;
    int n, cap;
    QdEdge *ed;
    int en, ecap;
    int nextId;
    int cur;             /* 当前选中节点下标 */
} Qd;

void QdInit(Qd *d, int kind);
void QdFree(Qd *d);

int  QdAddNode(Qd *d, int parent, const wchar_t *text, int shape,
               int x, int y, int w, int h);
int  QdAddEdge(Qd *d, int from, int to, int kind, const wchar_t *label);
int  QdIndexById(const Qd *d, int id);
int  QdCountChildren(const Qd *d, int id);

int  QdLoad(Qd *d, const QD_PATH *path);
int  QdSave(const Qd *d, const QD_PATH *path);

void QdLayoutMind(Qd *d);            /* 思维导图：左右发散树形紧凑布局 */
void QdLayoutFlow(Qd *d);            /* 流程图：全在 (0,0) 的节点按网格摊开 */


/* ---------- 2.5 新增 ---------- */

/* 正交折线的点列（画布坐标），最多 10 段点 */
typedef struct { int x[10], y[10]; int n; } QdPath;

/* 算一条连线的正交折线：会绕开中间的节点；返回 1 表示用的是折线（kind 0） */
int QdRouteOrtho(const Qd *d, int edgeIndex, QdPath *out);

/* 拖动落点时吸附：4 px 网格 + 跟别的节点左/中/右、上/中/下对齐；返回 1 表示有改动 */
int QdSnap(Qd *d, int selfIdx, int *x, int *y, int w, int h);

/* 导出：FreeMind .mm / Markdown */
int QdExportMm(const Qd *d, const QD_PATH *path);
int QdExportMd(const Qd *d, const QD_PATH *path);

/* 导入（只读进模型，进来之后按当前类型重新排版）：.mm / OPML / .drawio */
int QdImportMm(Qd *d, const QD_PATH *path);
int QdImportOpml(Qd *d, const QD_PATH *path);
int QdImportDrawio(Qd *d, const QD_PATH *path);

/* 2.6：思维导图 → 幻灯大纲（根当封面、一级分支各一页、后代按层级缩进当要点）
 * 只看 kind==1 的思维导图；流程图返回 0。成功返回生成的页数。 */
int QdOutlineSlides(const Qd *d, QSl *s);

/* 把一张 8 位 RGB 位图写成一页 PDF（图表导出用，双端同一套） */
int QdWritePdfImage(const unsigned char *rgb, int w, int h, const QD_PATH *path);

#endif
