/*
 * xlspg.h — 公式文本 → BIFF8 ptg 序列（.xls 写活公式用）。
 */
#ifndef XLSPG_H
#define XLSPG_H

#include <wchar.h>

/* 成功返回字节数，翻不动返回 -1（调用方退回"只写结果值"） */
int XlsPtg(const wchar_t *formula, unsigned char *out, int cap);

#endif
