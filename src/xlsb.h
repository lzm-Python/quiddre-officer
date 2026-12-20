/*
 * xlsb.h — Excel 二进制工作簿（.xlsb / BIFF12）只读。
 *
 * .xlsb 不是 OLE2 复合文档，而是 zip 里装 *.bin 的二进制记录流：
 *   xl/workbook.bin      → 工作表清单（BrtBundleSh：名字 + relID）
 *   xl/sharedStrings.bin → 共享字符串表（BrtSstItem）
 *   xl/worksheets/sheetN.bin → 单元格（BrtCell* / BrtFmla*）
 * 记录头是变长的：类型 1–2 字节、长度 1–4 字节，每字节低 7 位有效、
 * 最高位表示「还有下一个字节」。这和 BIFF8 固定的 4 字节头完全不同。
 */
#ifndef XLSB_H
#define XLSB_H

#include "qref.h"

#ifdef _WIN32
#define XLSB_PATH const wchar_t *
#else
#define XLSB_PATH const char *
#endif

/* buf = 整个 .xlsb 文件（zip 原样字节），len = 字节数 */
int XlsbLoad(QRef *s, const unsigned char *buf, int len);
int XlsbProbe(const unsigned char *buf, int len);

/* 直接从路径读：两个平台的主程序都走这个入口 */
int XlsbLoadPath(QRef *s, XLSB_PATH path);

#endif
