/*
 * pptp.h — PowerPoint 97-2003（.ppt）的「编辑式回写」。
 *
 * 1.5 的 pptw.c 是从零重建记录树，跨软件打开只剩文字层，版式全丢。
 * 1.6 改成原地改：打开时记下每段文字在流里的字节位置，存回时只替换这些
 * 字节、重算祖先容器的 len、平移目录偏移，其余字节一个不动 —— 母版、
 * 背景、图片、色块、位置大小天然 100% 保留。
 */
#ifndef PPTP_H
#define PPTP_H

#include <wchar.h>
#include "qsl.h"

#ifdef _WIN32
#define PPTP_PATH const wchar_t *
#else
#define PPTP_PATH const char *
#endif

#define PSL_MAX      512   /* 一个文件最多记这么多文字槽 */
#define PSL_MAXEXTRA 8     /* 同一个框里多余的原子，patch 时清空 */
#define PSL_MAXANC   20    /* 祖先容器最多这么深 */

typedef struct {
    int page, box;        /* 落在模型的第几页第几框 */
    int off;              /* 第一个 TextChars/TextBytes 记录头在流里的偏移 */
    int kind;             /* 4000 = UTF-16，4008 = 单字节 */
    int chars;            /* 原字符数（同一框所有原子之和） */
    int nExtra;           /* 同框多余原子个数 */
    int extra[PSL_MAXEXTRA];
    int styOff;           /* 同框 StyleTextPropAtom 记录头偏移，-1 无 */
    int ruOff;            /* 同框 TextRulerAtom 记录头偏移，-1 无 */
    int acOff;            /* 同框 ClientAnchor 记录头偏移，-1 无；1.7 起用来写回位置大小 */
    unsigned short ac[4]; /* 原 ClientAnchor 的 left/top/right/bottom（1/576 英寸） */
    int anc[PSL_MAXANC];  /* 祖先容器记录头的偏移，patch 时改 len */
    int nanc;
} PSlot;

/* 扫一遍 .ppt 流，填槽表；返回槽数 */
int PptSlotScan(const unsigned char *doc, int len);
int PptSlotCount(void);
const PSlot *PptSlotAt(int i);
void PptSlotFree(void);

/* 取 DocumentAtom 里的页面尺寸（1/576 英寸）；找不到给 0 */
void PptPageSize(const unsigned char *doc, int len, int *cx, int *cy);

/*
 * 编辑式回写：打开 path、读出全部流，只把 PowerPoint Document 换成
 * patch 后的版本，其余流原样搬过去。成功 1，失败 0（调用方退回全量重建）。
 */
int PptPatchSave(PPTP_PATH path, const QSl *d);

#endif
