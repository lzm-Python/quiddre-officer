/*
 * qstyle.h - 3.1 段落样式与目录
 *
 *   内置六种样式：正文、标题 1/2/3、目录标题、目录条目。
 *   样式只存"该段落应有的样子"（字号/加粗/字体/对齐/段距/缩进），
 *   套用样式时把这些具体值写进段落与 run，排版层不必再认样式。
 *   标题级别记在 p->sty 上，目录靠它收集条目。
 */
#ifndef QSTYLE_H
#define QSTYLE_H

#include "qdoc.h"
#include "layout.h"

void QDocStylesDefault(QDoc *d);

/* 光标处段落的样式号 */
int  QDocStyAt(const QDoc *d, int pos);

/* 套样式：单段 / 扁平偏移范围（含两端所在段） */
void QDocApplyStyOne(QDoc *d, int par, int sty);
void QDocApplyStyRange(QDoc *d, int from, int to, int sty);

/* 目录：在光标段之后插入"目录"占位 + 条目；返回条目数，-1 失败
   L 可为 NULL（此时页码先按 1 填，之后调 QDocTocUpdate 再算） */
int  QDocInsertToc(QDoc *d, int lv, const QLayout *L);
int  QDocTocUpdate(QDoc *d, const QLayout *L);   /* 重排目录条目并按 L 回填页码 */
int  QDocDropToc(QDoc *d);                        /* 删掉目录块，返回删了几段 */
int  QDocHasToc(const QDoc *d);                   /* 1 = 有目录 */

#endif
