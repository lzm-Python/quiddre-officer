/*
 * doc.h — Word 97-2003（.doc）只读。
 * 老 .doc 的文字藏在 WordDocument 流的 piece table 里（FIB → Clx → PlcPcd），
 * 字符格式在 CHPX 里，1.3 只取文字与段落。
 */
#ifndef DOC_H
#define DOC_H

#include "qdoc.h"

/* t0 = "0Table" 流，t1 = "1Table" 流，多余的给 NULL 即可 */
int DocLoad(QDoc *d, const unsigned char *wd, int wdLen,
            const unsigned char *t0, int t0Len,
            const unsigned char *t1, int t1Len);

/* 纯检查：这是不是一份 .doc（不解析内容） */
int DocProbe(const unsigned char *wd, int wdLen);

#endif
