/*
 * wps.h — WPS Office 家族格式（.wps/.wpt/.et/.ett/.dps/.dpt）按容器认路。
 *
 * 2.9：同一个后缀背后可能是五种壳（OLE2 复合文档 / ZIP 包 / RTF /
 * HTML 或 MHT / 纯文本），所以打开时先看文件头，再看 OLE2 目录里的流名，
 * 最后才决定交给哪个解析器。Office 兼容的壳走既有通道；
 * 真正的 WPS 私有二进制（OLE2 里没有 WordDocument / Workbook /
 * PowerPoint Document）按流里可读的文字尽力提取，只读导入。
 */
#ifndef WPS_H
#define WPS_H

#include "qdoc.h"
#include "qref.h"
#include "qsl.h"

/* 扩展名判断：只看字面后缀，不做 doc/xls/ppt 别名 */
int WpsIsDocExt(const wchar_t *path);     /* .wps  .wpt */
int WpsIsSheetExt(const wchar_t *path);   /* .et   .ett */
int WpsIsDeckExt(const wchar_t *path);    /* .dps  .dpt */

/* 打开：认得出容器才返回 1；认不出给 0，由调用方报不支持 */
int WpsDocLoad(QDoc *d, const wchar_t *path);
int WpsSheetLoad(QRef *s, const wchar_t *path);
int WpsDeckLoad(QSl *d, const wchar_t *path);

/* 存回：按打开时认到的容器写回同一后缀，容器不变 */
int WpsDocSave(const QDoc *d, const wchar_t *path);
int WpsSheetSave(QRef *s, const wchar_t *path);
int WpsDeckSave(const QSl *d, const wchar_t *path);

/* 2.9.5：新建文档 / 打开非 WPS 格式时，把上次认到的容器清掉，
   否则「另存为 .wpt」会沿用上一份文件的壳，写成 DOCX 而不是 Word 97。 */
void WpsForgetDoc(void);
void WpsForgetSheet(void);
void WpsForgetDeck(void);

#endif
