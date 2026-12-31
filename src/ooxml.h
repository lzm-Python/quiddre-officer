/*
 * ooxml.h - OOXML 读写（docx / xlsx / pptx）
 *
 *   读：把 Office 文件搬进本项目自己的模型（QDoc / QRef / QSl）
 *   写：把模型写回 Office 文件；base 非空时表示"在原包上替换正文部件"，
 *       原包里我们没管的部件（styles / theme / 图片 / 自定义属性）原样带过去。
 *
 *   路径一律 UTF-8；Windows 平台在内部转宽字符。
 */
#ifndef OOXML_H
#define OOXML_H

#include "oozip.h"
#include "qdoc.h"
#include "qref.h"
#include "qsl.h"

/* ---- 写（base 可为 NULL：从零生成最小合法包） ---- */
int OODocxExport(const QDoc *d, const char *path, const OOZip *base);
int OOXlsxExport(const QRef *s, const char *path, const OOZip *base);
int OOPptxExport(const QSl *d, const char *path, const OOZip *base);
int OOPptxAddBoxes(const char *path, const QSl *d);   /* 增量插入新增文本框，版式不动 */
int OOPptxPatch(const char *path, QSl *d, const QSl *old); /* 1.9 增量回写：原框改字/挪位 + 追加新框 */

/* ---- 读 ---- */
int OOXlsxImport(QRef *s, const char *path);
int OOXlsxSharedIn(const char *wbxml, int len);   /* 3.8：workbook.xml 里有没有 fileSharing */
int OOXlsxWasShared(void);                          /* 3.8：上一次 OOXlsxImport 读到的是共享工作簿 */
int OOXlsxWasThreaded(void);                        /* 4.0：上一次 OOXlsxImport 读到的是 Excel 365 线程批注 */
int OOPptxImport(QSl *d, const char *path);

/* ---- 公共小工具（三个写手共用） ---- */
typedef struct { char *p; int n, cap; } SX;
void SXInit(SX *b);
void SXFree(SX *b);
void SXs(SX *b, const char *s);
void SXf(SX *b, const char *fmt, ...);
void SXw(SX *b, const wchar_t *s);              /* wchar → UTF-8 */
void SXwEsc(SX *b, const wchar_t *s, int n);    /* wchar → UTF-8 + XML 转义（换行转 <w:br/>，给 docx） */
void SXwEscX(SX *b, const wchar_t *s, int n);   /* wchar → UTF-8 + XML 转义（换行转 &#10;，给 xlsx/pptx） */
int  OOImgExt(const unsigned char *p, int n);   /* 0 png 1 jpeg 2 gif 3 bmp 4 tiff -1 未知 */
const char *OOImgMime(int k);
const char *OOImgSuffix(int k);

#endif
