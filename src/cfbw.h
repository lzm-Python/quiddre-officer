/*
 * cfbw.h — 复合文件二进制格式写入器（OLE2 / CFB 3）。
 *
 * 1.5 起 .doc / .xls / .ppt / .wri 都要能存回原格式，四种格式共用这一个容器：
 * 把几条命名流塞进 OLE2，交给 Word / Excel / PowerPoint 打开。
 * 只做「最小但合法」：单层目录（root 下平铺）、右链目录树、512 扇区、64 迷你扇区。
 */
#ifndef CFBW_H
#define CFBW_H

#include <wchar.h>
#include "cfb.h"          /* 复用 CFB_PATH（Windows 宽字符 / Linux UTF-8） */

typedef struct CfbW CfbW;

CfbW *CfbWNew(void);
void  CfbWFree(CfbW *w);
/* 加一条流；同名重复加会替换。name 用宽字符，data 会被拷一份 */
int   CfbWAdd(CfbW *w, const wchar_t *name, const void *data, int len);
/* 落盘，1 成功 */
int   CfbWSave(CfbW *w, CFB_PATH path);

#endif
