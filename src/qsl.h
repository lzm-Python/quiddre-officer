/*
 * qsl.h - QRSL 幻灯片模型（Quiddre Officer 0.9.4）
 *
 * 一套幻灯片 = 若干页，每页若干框（文本框或图片框）。
 * 画布坐标固定 960 × 540（16:9，25.4cm × 14.29cm @ 96dpi 档），落盘就是这套坐标。
 * 文本框里是纯文字，行内用 \n 分行；字号 pt、加粗、对齐（左/中/右）三个属性。
 * 图片框存原始图片字节（PNG/JPEG/BMP/GIF），落盘转 base64 内嵌，文件仍是纯文本。
 */
#ifndef QSL_H
#define QSL_H

#include <wchar.h>

#define QSL_MAXBOX  64
#define QSL_MAXPAGE 256
#define QSL_MAXEXTRA 8

#ifdef _WIN32
#define QSL_PATH wchar_t
#else
#define QSL_PATH char
#endif

typedef struct {
    int x, y, w, h;      /* 画布坐标 */
    int pt;              /* 字号（磅） */
    int bold;
    int align;           /* 0 左 1 中 2 右 */
    int kind;            /* 0 文字框 1 图片框 2 矩形 3 圆角矩形 4 椭圆 5 右箭头 6 直线 */
    unsigned int fill;   /* 形状填充色 0xRRGGBB，0 = 用默认蓝 */
    unsigned int ln;     /* 形状描边色 0xRRGGBB，0 = 用默认深蓝 */
    unsigned char *img;  /* 图片框：原始图片字节 */
    int imgLen;
    wchar_t *t;
    int len, cap;
    char *raw;           /* 外来占位符形状的原始 XML（bullets/字体/颜色等都靠它） */
    int rawLen;
    unsigned int rawHash;/* 导入时文字指纹：文字没改动就把 raw 原样贴回 */
} QSlBox;

/* 页面上原样保留、不参与编辑的片段：图表 / SmartArt / 组合形状 / 表格 */
typedef struct {
    char *xml;
    int len;
} QSlExtra;

typedef struct {
    QSlBox b[QSL_MAXBOX];
    int nb;
    QSlExtra ex[QSL_MAXEXTRA];
    int nex;
} QSlPage;

typedef struct {
    int w, h;            /* 画布尺寸，默认 960 × 540 */
    QSlPage *p;          /* 页数组 */
    int np, cap;
    int cur;             /* 当前页 */
    int cb;              /* 当前框 */
    int care;            /* 框内光标（字符下标，含 \n） */
    int dirty;
    char src[512];       /* 从哪个文件打开（UTF-8），另存为时拿它当母版底 */
} QSl;

/* ---- 生命周期 ---- */
void QSlInit(QSl *d);                  /* 960×540，一页，标题框 + 正文框 */
void QSlFree(QSl *d);

/* ---- 页 ---- */
int  QSlAddPage(QSl *d, int at);       /* 在 at 页后面插一页，返回新页号 */
int  QSlDelPage(QSl *d, int at);
int  QSlMovePage(QSl *d, int at, int dir);   /* dir<0 上移 dir>0 下移 */

/* ---- 框 ---- */
int  QSlAddBox(QSl *d, int page);      /* 新框，返回框号 */
int  QSlDelBox(QSl *d, int page, int box);
void QSlSetText(QSl *d, int page, int box, const wchar_t *t);
int  QSlBoxLen(const QSl *d, int page, int box);
const wchar_t *QSlBoxText(const QSl *d, int page, int box);
void QSlInsert(QSl *d, int page, int box, int at, const wchar_t *t, int n);
void QSlErase(QSl *d, int page, int box, int at, int n);
int  QSlLineCount(const wchar_t *t, int n);            /* 文字里几行 */
void QSlLineRange(const wchar_t *t, int n, int line, int *s, int *e);  /* 第 line 行的起止 */

/* ---- 图片框 ---- */
int  QSlAddImageBox(QSl *d, int page, const unsigned char *bytes, int len,
                    int x, int y, int w, int h);       /* 新图片框，返回框号 */
int  QSlSetImage(QSl *d, int page, int box, const unsigned char *bytes, int len);
int  QSlBoxIsImage(const QSl *d, int page, int box);
const unsigned char *QSlBoxImage(const QSl *d, int page, int box, int *len);

/* ---- 外来形状原样保留 ---- */
int  QSlAddExtra(QSl *d, int page, const char *xml, int len);       /* 图表/组合/表格片段 */
int  QSlSetBoxRaw(QSl *d, int page, int box, const char *xml, int len);  /* 占位符原文 */

/* ---- 形状换色 ---- */
int  QSlCycleColor(QSl *d, int page, int box);   /* 换下一个预设色，返回 1=换了 */
void QSlSetSrc(QSl *d, const char *u8);
const char *QSlSrc(const QSl *d);
unsigned int QSlTextHash(const wchar_t *t);                         /* 文字指纹 */

/* ---- 存储 ---- */
int  QSlSave(const QSl *d, const QSL_PATH *path);      /* QRSL 3，UTF-8 文本（读兼容 1/2） */
int  QSlLoad(QSl *d, const QSL_PATH *path);

#endif
