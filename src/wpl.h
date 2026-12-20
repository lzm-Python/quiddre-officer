/*
 * wpl.h - Windows Media 播放列表（.wpl）读写（1.0）
 *
 *   .wpl 是 XML，里面一行 <media src="路径"/> 对应一个媒体文件。
 *   这里把它当"路径清单文档"处理：打开是一行一条路径，保存时按行写回 XML。
 *   不负责播放，只负责让这个后缀能被认出来、能看能改。
 */
#ifndef WPL_H
#define WPL_H

#include "qdoc.h"

#ifdef __cplusplus
extern "C" {
#endif

int WplLoad(QDoc *d, const wchar_t *path);        /* 1 = 成功 */
int WplSave(const QDoc *d, const wchar_t *path);  /* 1 = 成功 */

#ifdef __cplusplus
}
#endif
#endif
