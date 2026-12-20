/*
 * cfb.h — OLE2 / 复合文件二进制格式（Compound File Binary）读取。
 * 1.3 起 .doc / .xls / .ppt 这三个老二进制格式都装在这种容器里，
 * 这一层只负责「把里面的流按名字倒出来」，怎么解交给各自格式的模块。
 */
#ifndef CFB_H
#define CFB_H

#ifdef _WIN32
#define CFB_PATH const wchar_t *
#else
#define CFB_PATH const char *
#endif

typedef struct Cfb Cfb;

Cfb *CfbOpenMem(const unsigned char *data, int len);   /* 从头里解，内部会拷一份 */
Cfb *CfbOpen(const CFB_PATH path);                     /* 读文件再解 */
void CfbClose(Cfb *c);

int CfbCount(const Cfb *c);                            /* 流个数（不含 storage 与 root） */
const wchar_t *CfbName(const Cfb *c, int i);
int CfbSize(const Cfb *c, int i);

/* 取流内容，返回 malloc 的缓冲，*outLen 给长度；失败给 NULL */
unsigned char *CfbStream(const Cfb *c, int i, int *outLen);

/* 按名字找流（大小写不敏感，名字用 ASCII 也能查），失败给 NULL */
unsigned char *CfbStreamByName(const Cfb *c, const wchar_t *name, int *outLen);
int CfbHas(const Cfb *c, const wchar_t *name);

#endif
