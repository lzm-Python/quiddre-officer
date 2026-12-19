/*
 * rtf.h - RTF 读写（Quiddre Officer 0.9.8）
 */
#ifndef RTF_H
#define RTF_H

#include <windows.h>
#include "qdoc.h"

int RtfSave(const QDoc *d, const wchar_t *path);
int RtfLoad(QDoc *d, const wchar_t *path);

#endif
