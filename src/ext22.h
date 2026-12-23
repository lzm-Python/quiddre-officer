/*
 * ext22.h - 2.2 新增格式：表格交换（SYLK / DIF）、dBASE、邮件、StarOffice 1.x、Lotus 1-2-3
 *
 *   这些都是"老办公现场"的文件：财务导出、ERP 导表、邮件存档、20 年前的
 *   StarOffice / Lotus 文档。全部只依赖已经有的模型层，不引第三方库。
 *
 *   .slk .dif .dbf  读写（表格模型 QRef）
 *   .eml          读写（文档模型 QDoc，邮件正文进正文，头部三行进开头）
 *   .sxw .sxc .sxi 只读导入（StarOffice 1.x，zip 里 content.xml 结构与 ODF 同源）
 *   .wk1 .wk3 .123 只读导入（Lotus 1-2-3，记录式二进制）
 */
#ifndef EXT22_H
#define EXT22_H

#include "qdoc.h"
#include "qref.h"
#include "qsl.h"

#ifdef __cplusplus
extern "C" {
#endif

int SlkLoad(QRef *s, const wchar_t *path);          /* SYLK */
int SlkSave(const QRef *s, const wchar_t *path);

int DifLoad(QRef *s, const wchar_t *path);          /* DIF */
int DifSave(const QRef *s, const wchar_t *path);

int DbfLoad(QRef *s, const wchar_t *path);          /* dBASE III/IV */
int DbfSave(const QRef *s, const wchar_t *path);

int EmlLoad(QDoc *d, const wchar_t *path);          /* 邮件 .eml */
int EmlSave(const QDoc *d, const wchar_t *path);

int SxwLoad(QDoc *d, const wchar_t *path);          /* StarOffice Writer 1.x */
int SxcLoad(QRef *s, const wchar_t *path);          /* StarOffice Calc 1.x */
int SxiLoad(QSl *d, const wchar_t *path);           /* StarOffice Impress 1.x */

int LotusLoad(QRef *s, const wchar_t *path);        /* .wk1 / .wk3 / .123 */

#ifdef __cplusplus
}
#endif
#endif
