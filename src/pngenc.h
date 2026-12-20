/*
 * pngenc.h - 最小 PNG 编码器（RGBA8 -> PNG，store 方式，不压缩）
 *
 *   0.9.9 的 oozip.c 只有 INFLATE（解压），没有 DEFLATE（压缩）。
 *   PNG 的 IDAT 允许使用 zlib 的 stored 块（BTYPE=00），字节原样放进去即可，
 *   文件比压缩版大两三成，但任何看图软件、Word、WPS 都认，而且不引 zlib。
 */
#ifndef PNGENC_H
#define PNGENC_H

#ifdef __cplusplus
extern "C" {
#endif

/* rgba：w*h*4 字节，行序自上而下。成功返回 1，*out 为 malloc 缓冲（调用方 free），*outlen 为字节数。 */
int PngEncodeRGBA(const unsigned char *rgba, int w, int h, unsigned char **out, int *outlen);

#ifdef __cplusplus
}
#endif
#endif
