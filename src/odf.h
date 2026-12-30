/*
 * odf.h - ODF 三件套（.odt / .ods / .odp）读写（1.1）
 *
 *   ODF 和 OOXML 是一个思路：zip 里装 XML。所以复用 oozip 解包、store 打包。
 *   与 Office 的差别在 XML 命名空间和元素名：段落是 text:p，表格是 table:table，
 *   页面是 draw:page。这里做最小可用集：段落/标题/列表、单元格与合并、
 *   幻灯片文本框与图片框。
 *   写出去的是 ODF 1.2（LibreOffice / WPS 都能开）。
 */
#ifndef ODF_H
#define ODF_H

#include "qdoc.h"
#include "qref.h"
#include "qsl.h"

#ifdef __cplusplus
extern "C" {
#endif

int OdtLoad(QDoc *d, const wchar_t *path);          /* 1 = 成功 */
int OdtSave(const QDoc *d, const wchar_t *path);

/* flat ODF（.fodt/.fods/.fodp）复用：直接喂整份 XML 文本 */
int OdtLoadBody(QDoc *d, const char *xml, int xmlLen);
int OdsLoadBody(QRef *s, const char *xml, int xmlLen);
int OdpLoadBody(QSl *d, const char *xml, int xmlLen, const void *zv); /* zv = OOZip* 或 NULL */

int OdsLoad(QRef *s, const wchar_t *path);
int OdsSave(const QRef *s, const wchar_t *path);
int OdsSelfCheck(const wchar_t *path, int *oExp, int *oImp, int *oSheet, int *oCmt2, int *oTrack, int *oRev);  /* 3.6 */

int OdpLoad(QSl *d, const wchar_t *path);
int OdpSave(const QSl *d, const wchar_t *path);

/* flat ODF（.fodt/.fods/.fodp）单文件输出 */
int OdtSaveFlat(const QDoc *d, const wchar_t *path);
int OdsSaveFlat(const QRef *s, const wchar_t *path);
int OdpSaveFlat(const QSl *d, const wchar_t *path);

#ifdef __cplusplus
}
#endif
#endif
