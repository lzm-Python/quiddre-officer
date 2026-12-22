/*
 * more.h - Office 同族的冷门格式（2.0）
 *
 *   Word 2003 XML（.xml 的 WordprocessingML）、Excel 2003 XML（SpreadsheetML）、
 *   单文件网页（.mht / .mhtml）、flat ODF（.fodt / .fods / .fodp）。
 *   原则：只做「读得进、看得见」，读不了就返回 0，不生成假内容。
 */
#ifndef MORE_H
#define MORE_H

#include <windows.h>
#include "qdoc.h"
#include "qref.h"
#include "qsl.h"

/* 判断 .xml 到底是哪一种：1 = Word 2003、2 = Excel 2003、0 = 不认识 */
int XmlProbe(const wchar_t *path);

int WmlLoad(QDoc *d, const wchar_t *path);     /* Word 2003 XML */
int SpmlLoad(QRef *s, const wchar_t *path);    /* Excel 2003 XML（SpreadsheetML） */
int MhtLoad(QDoc *d, const wchar_t *path);     /* .mht / .mhtml */

int FodtLoad(QDoc *d, const wchar_t *path);    /* flat ODF 文档 */
int FodsLoad(QRef *s, const wchar_t *path);    /* flat ODF 表格 */
int FodpLoad(QSl *d, const wchar_t *path);     /* flat ODF 演示 */

#endif
