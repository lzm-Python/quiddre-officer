/*
 * csv.h - CSV / TSV 读写（0.9.7）
 *   读：.csv 逗号、.tsv 制表符；自动判 UTF-8 / GBK / UTF-16LE
 *   写：UTF-8 带 BOM，含分隔符或引号的格自动加引号
 */
#ifndef CSV_H
#define CSV_H

#include "qref.h"

int     QCsvLoad(QRef *s, const QREF_PATH *path, wchar_t sep);
int     QCsvSave(const QRef *s, const QREF_PATH *path, wchar_t sep, int bom);
wchar_t QCsvSepFor(const QREF_PATH *path);   /* 按扩展名给默认分隔符 */

#endif
