/*
 * md.h - Markdown 读写（0.9.7）
 *   读：.md / .markdown → QDoc（标题、粗体、列表、引用、代码块、管道表格、行内图片）
 *   写：QDoc → .md（标题按字号、粗体往返、列表、表格、图片占位）
 */
#ifndef MD_H
#define MD_H

#include "qdoc.h"

int MdLoad(QDoc *d, const wchar_t *path);
int MdSave(const QDoc *d, const wchar_t *path);

#endif
