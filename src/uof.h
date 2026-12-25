/*
 * uof.h - 国产 UOF 流式文档（标文通 / GB 20916 家族）读写（2.8）
 *
 *   UOF 1.x 是单文件 XML，UOF 2.0 / 3.0 是 zip 装 XML（根 uof.xml + content.xml）。
 *   这里只做文字处理部分：.uof / .uot / .uof3 / .uot3 / .uott3。
 *   表格与演示（.uos* / .uop*）先按"取文字"处理，排版不保。
 */
#ifndef UOF_H
#define UOF_H

#include "qdoc.h"

#ifdef __cplusplus
extern "C" {
#endif

int UofLoad(QDoc *d, const wchar_t *path);          /* 1 = 成功 */
int UofSave(const QDoc *d, const wchar_t *path);

#ifdef __cplusplus
}
#endif
#endif
