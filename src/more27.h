/*
 * more27.h - 2.7 冷门格式：Outlook 邮件（.msg）、日历（.ics）、名片（.vcf）、
 *            固定页（.xps / .oxps），外加 .eml 的 MIME 完善版。
 *
 *   .msg          只读（OLE2 复合文档，取 Subject/正文/收发件人/附件清单）
 *   .ics          读写（VEVENT / VTODO，基础时区与重复规则原样保留）
 *   .vcf          读写（vCard 3.0 / 4.0，多联系人）
 *   .xps .oxps    只读（ZIP + FixedPage XAML，取文字与图片重排进文档）
 *   .eml          读写（2.7 版：multipart 递归、HTML 正文兜底、附件清单、收发件人）
 */
#ifndef MORE27_H
#define MORE27_H

#include "qdoc.h"

#ifdef __cplusplus
extern "C" {
#endif

int MsgLoad(QDoc *d, const wchar_t *path);              /* Outlook .msg，只读 */
int IcsLoad(QDoc *d, const wchar_t *path);
int IcsSave(const QDoc *d, const wchar_t *path);
int VcfLoad(QDoc *d, const wchar_t *path);
int VcfSave(const QDoc *d, const wchar_t *path);
int XpsLoad(QDoc *d, const wchar_t *path);              /* .xps / .oxps，只读 */

int EmlLoad2(QDoc *d, const wchar_t *path);             /* 0 = 认不出来，调用方退回 2.2 版 */
int EmlSave2(const QDoc *d, const wchar_t *path);

#ifdef __cplusplus
}
#endif
#endif
