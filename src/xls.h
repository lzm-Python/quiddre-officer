/*
 * xls.h — Excel 97-2003（.xls / BIFF8）只读。
 */
#ifndef XLS_H
#define XLS_H

#include "qref.h"

/* wb = "Workbook"（BIFF8）或 "Book"（BIFF5，此处只认 8）流 */
int XlsLoad(QRef *s, const unsigned char *wb, int len);
int XlsProbe(const unsigned char *wb, int len);
/* 3.9：批注三段——TXO 的字符数、CONTINUE 里的正文、NOTE 的人与单元格 */
int XlsTxoCch(const unsigned char *d, int n);
int XlsTxoChunk(const unsigned char *d, int n, wchar_t *out, int cap);
int XlsNoteInfo(const unsigned char *d, int n, int *row, int *col, wchar_t *au, int cap);

#endif
