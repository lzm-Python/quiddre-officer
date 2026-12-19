/*
 * oofile.h - GUI 与 Office 文件之间的桥（0.9.5）
 *
 *   保存 .docx / .xlsx / .pptx 时，先把磁盘上原来的包读成 base，
 *   只替换正文部件、其余原样搬回去 —— 样式、主题、媒体都不丢。
 *   覆盖前一律留一份同名 .bak。
 */
#ifndef OOFILE_H
#define OOFILE_H

#include "ooxml.h"

int  OFKind(const wchar_t *path);                 /* OO_DOCX / OO_XLSX / OO_PPTX / OO_NONE */

int  OFDocOpen(QDoc *d, const wchar_t *path);     /* .docx 读入 */
int  OFSheetOpen(QRef *s, const wchar_t *path);   /* .xlsx 读入 */
int  OFDeckOpen(QSl *d, const wchar_t *path);     /* .pptx 读入 */

int  OFDocSave(const QDoc *d, const wchar_t *path);
int  OFSheetSave(const QRef *s, const wchar_t *path);
int  OFDeckSave(const QSl *d, const wchar_t *path);

#endif
