/*
 * xlsw.h — Excel 97-2003（.xls / BIFF8）写入器。
 *
 * 1.5 起 .xls 不再是「只读导入」，改完能存回 .xls。
 * 写侧只写值 + 单元格字体/数字格式 + 列宽 + 合并区 + 多工作表，
 * 公式按求值结果写数字（BIFF8 的公式树需要 ptg 序列，暂不生成）。
 */
#ifndef XLSW_H
#define XLSW_H

#include "qref.h"

#ifdef _WIN32
#define XLSW_PATH const wchar_t *
#else
#define XLSW_PATH const char *
#endif

int XlsWrite(QRef *s, XLSW_PATH path);

#endif
