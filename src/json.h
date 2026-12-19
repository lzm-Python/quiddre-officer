/*
 * json.h - JSON 读写（Quiddre Officer 0.9.9）
 *
 *   写的口径：首行当表头且各格非空不重复 → 对象数组 [{...},{...}]；
 *             否则退化成二维数组 [[...],[...]]，怎么都不会丢数据。
 *   读的口径：数组套对象（列名取并集，按首次出现顺序）、数组套数组、单层对象（键值两列）。
 */
#ifndef JSON_H
#define JSON_H

#include <wchar.h>
#include "qref.h"

#ifdef _WIN32
#define JSON_PATH wchar_t
#else
#define JSON_PATH char
#endif

int JsonSaveSheet(const QRef *s, const wchar_t *path);
int JsonLoadSheet(QRef *s, const wchar_t *path);

#endif
