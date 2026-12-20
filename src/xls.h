/*
 * xls.h — Excel 97-2003（.xls / BIFF8）只读。
 */
#ifndef XLS_H
#define XLS_H

#include "qref.h"

/* wb = "Workbook"（BIFF8）或 "Book"（BIFF5，此处只认 8）流 */
int XlsLoad(QRef *s, const unsigned char *wb, int len);
int XlsProbe(const unsigned char *wb, int len);

#endif
