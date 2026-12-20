/*
 * xlsbw.h — Excel 二进制工作簿（.xlsb / BIFF12）写入器。
 *
 * 1.5 起 .xlsb 能从只读导入变成「改完存回原格式」。
 * 写侧：zip 容器 + workbook.bin（BrtBundleSh）+ sharedStrings.bin + 各 sheetN.bin。
 */
#ifndef XLSBW_H
#define XLSBW_H

#include "qref.h"

#ifdef _WIN32
#define XLSBW_PATH const wchar_t *
#else
#define XLSBW_PATH const char *
#endif

int XlsbWrite(QRef *s, XLSBW_PATH path);

#endif
