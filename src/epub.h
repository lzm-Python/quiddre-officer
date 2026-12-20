/*
 * epub.h - EPUB 电子书读写（1.1）
 *
 *   EPUB 也是 zip 装 XHTML：mimetype（第一个条目、不压缩）+ META-INF/container.xml
 *   + OPF（manifest/spine）+ 若干章节 xhtml。
 *   读：按 spine 顺序把章节文字抽出来，一段一段落进文档。
 *   写：整篇做成单章节，够用、能用别的阅读器打开。
 */
#ifndef EPUB_H
#define EPUB_H

#include "qdoc.h"

#ifdef __cplusplus
extern "C" {
#endif

int EpubLoad(QDoc *d, const wchar_t *path);
int EpubSave(const QDoc *d, const wchar_t *path);

#ifdef __cplusplus
}
#endif
#endif
