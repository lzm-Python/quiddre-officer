/*
 * oldbin.h — 老式二进制 Office 文件的统一入口。
 *
 * .doc / .xls / .ppt 都是 OLE2 复合文档，先认流名判断是哪一种，
 * 再把对应流交给 doc.c / xls.c / ppt.c。1.3 起一律「只读导入」：
 * 打开后进编辑器，保存走 QROF / QREF / QRSL 或另存新格式，原文件不动。
 */
#ifndef OLDBIN_H
#define OLDBIN_H

#include "qdoc.h"
#include "qref.h"
#include "qsl.h"

#ifdef _WIN32
#define OLD_PATH const wchar_t *
#else
#define OLD_PATH const char *
#endif

/* 0 不是老二进制 1 .doc 2 .xls 3 .ppt */
int OldBinKind(OLD_PATH path);

int OldBinLoadDoc(QDoc *d, OLD_PATH path);
int OldBinLoadXls(QRef *s, OLD_PATH path);
int OldBinLoadPpt(QSl *d, OLD_PATH path);

#endif
