/*
 * docw.h — Word 97-2003（.doc）写入器。
 *
 * 1.5 起 .doc 从只读导入变成「改完存回原格式」。
 * 写出 WordDocument + 1Table 两条流，正文 UTF-16，字符/段落格式走 CHPX/PAPX FKP。
 */
#ifndef DOCW_H
#define DOCW_H

#include "qdoc.h"

#ifdef _WIN32
#define DOCW_PATH const wchar_t *
#else
#define DOCW_PATH const char *
#endif

int DocWrite(const QDoc *d, DOCW_PATH path);   /* 1 = 成功 */

#endif
