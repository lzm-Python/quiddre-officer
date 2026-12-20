/*
 * ppt.h — PowerPoint 97-2003（.ppt）只读。
 */
#ifndef PPT_H
#define PPT_H

#include "qsl.h"

/* doc = "PowerPoint Document" 流 */
int PptLoad(QSl *d, const unsigned char *doc, int len);
int PptProbe(const unsigned char *doc, int len);

#endif
