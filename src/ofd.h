/*
 * ofd.h - OFD 版式文件读写（Quiddre Officer 1.2）
 */
#ifndef OFD_H
#define OFD_H

#include "qdoc.h"

#ifdef _WIN32
#define OFD_PATH wchar_t
#else
#define OFD_PATH char
#endif

int OfdSave(const QDoc *d, const OFD_PATH *path);
int OfdLoad(QDoc *d, const OFD_PATH *path);

#endif
