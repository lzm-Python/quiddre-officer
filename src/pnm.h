/*
 * pnm.h - Netpbm 位图（PBM / PGM / PPM）解码
 *
 *   P1 P2 P3 是 ASCII 版，P4 P5 P6 是二进制版。
 *   P1/P4 = 黑白单色，P2/P5 = 灰度，P3/P6 = 彩色。
 *   一律解成 RGBA8，交给 pngenc 转 PNG 后拿去做文档插图。
 */
#ifndef PNM_H
#define PNM_H

#ifdef __cplusplus
extern "C" {
#endif

/* 看开头是不是 P1..P6 */
int PnmIsPnm(const unsigned char *b, int n);

/* 解成 RGBA8：*rgba 为 malloc 缓冲（w*h*4），调用方 free。成功返回 1。 */
int PnmDecode(const unsigned char *b, int n, unsigned char **rgba, int *w, int *h);

#ifdef __cplusplus
}
#endif
#endif
