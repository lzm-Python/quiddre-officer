/*
 * pptw.h — PowerPoint 97-2003（.ppt）写入器。
 *
 * 1.5 起 .ppt 从只读导入变成「改完存回原格式」。
 * 文字与页序完整写出；形状几何不写出（PowerPoint 里呈现为空页加大纲文字）。
 */
#ifndef PPTW_H
#define PPTW_H

#include "qsl.h"

#ifdef _WIN32
#define PPTW_PATH const wchar_t *
#else
#define PPTW_PATH const char *
#endif

int PptWrite(const QSl *d, PPTW_PATH path);   /* 1 = 成功 */

#endif
