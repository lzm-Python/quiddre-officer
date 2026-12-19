/*
 * txt.h - 纯文本读写（Quiddre Officer 0.9.9）
 *
 *   0.7 起只有 TxtSave（一律 UTF-8 无 BOM），读不进来。
 *   这里补上编码选择与读入：UTF-8 / UTF-8(BOM) / GBK / UTF-16LE / UTF-16BE，
 *   读的时候先看 BOM，没有 BOM 就走 UTF-8 严格校验，坏了按 GBK 解。
 */
#ifndef TXT_H
#define TXT_H

#include <windows.h>
#include "qdoc.h"

#define TXT_UTF8      0
#define TXT_UTF8_BOM  1
#define TXT_GBK       2
#define TXT_UTF16LE   3
#define TXT_UTF16BE   4

int TxtSaveEnc(const QDoc *d, const wchar_t *path, int enc);
int TxtLoad(QDoc *d, const wchar_t *path);

#endif
