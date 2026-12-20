/*
 * legacy.h - 两个老冷门格式的"只读"入口（1.1）
 *
 *   .prc  PalmDoc / Mobipocket 电子书：Palm 数据库 + LZ77 变体压缩，
 *         解出纯文字落进文档，出去另存 docx / odt。
 *   .wri  Windows Write：3.x 是"字符+属性字节"的裸文件，95 以后是 OLE 复合文档。
 *         这里只做尽力解析，目标是"能看"，不保证还原排版。
 */
#ifndef LEGACY_H
#define LEGACY_H

#include "qdoc.h"

#ifdef __cplusplus
extern "C" {
#endif

int PrcLoad(QDoc *d, const wchar_t *path);   /* 1 = 成功 */
int WriLoad(QDoc *d, const wchar_t *path);   /* 1 = 成功 */
int PrcSave(const QDoc *d, const wchar_t *path);   /* 1.5：存回 .prc */
int WriSave(const QDoc *d, const wchar_t *path);   /* 1.5：存回 .wri */

#ifdef __cplusplus
}
#endif
#endif
