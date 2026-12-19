/*
 * html.h - HTML 读写（Quiddre Officer 0.9.9）
 *
 *   写：模型 → 单文件 HTML5（CSS 内嵌，图片 base64 内嵌，不产生外部目录）。
 *   读：HTML → 模型。跳过 head / script / style，认 p / div / br / h1-h6 /
 *       ul / ol / li / blockquote / table / tr / td / th / b / strong / i / em /
 *       u / span(style) / img(data URI 或相对路径)。
 */
#ifndef HTML_H
#define HTML_H

#include <windows.h>
#include "qdoc.h"

int HtmlSave(const QDoc *d, const wchar_t *path);
int HtmlLoad(QDoc *d, const wchar_t *path);

#endif
