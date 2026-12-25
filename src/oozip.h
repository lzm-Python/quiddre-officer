/*
 * oozip.h - OOXML 用的 zip 容器（读 + 写），平台无关
 *
 *   OOXML（docx / xlsx / pptx）本质是 zip 里装 XML。
 *   这里自己实现：中央目录解析、INFLATE 解压（RFC1951）、CRC32、store 方式打包。
 *   写出去一律用 store（不压缩）：任何 Office / WPS 都认，代码也不引 zlib。
 *   路径一律 UTF-8，Windows 上内部转 UTF-16 再开文件，中文路径不会丢。
 */
#ifndef OOZIP_H
#define OOZIP_H

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char          *name;   /* UTF-8 相对路径，如 "word/document.xml" */
    unsigned char *data;   /* 解压后的原始字节（malloc） */
    int            len;
    int            keep;   /* 1 = 打回包时带上（默认 1） */
    /* 下面三个：原包里的压缩块。没改动过的条目原样搬回去，
       这样存一次不会把 40 KB 的 docx 撑成 800 KB。 */
    unsigned char *raw;
    int            rawlen;
    int            method; /* 0 store / 8 deflate */
    unsigned       crc;
} OOEnt;

typedef struct {
    OOEnt *e;
    int    n, cap;
    int    ok;             /* 1 = 成功读到过 zip */
    int    own;            /* 1 = 条目内存归自己（OOZipRead 置 1；借用容器置 0，别 free） */
} OOZip;

/* ---- 容器 ---- */
int   OOZipRead(OOZip *z, const char *path);              /* 读盘 + 全解压，1 成功 */
int   OOZipReadMem(OOZip *z, const unsigned char *buf, int len); /* 已读进内存的包，同样全解压 */
void  OOZipFree(OOZip *z);
int   OOZipFind(const OOZip *z, const char *name);         /* 下标，-1 = 没有 */
unsigned char *OOZipGet(const OOZip *z, const char *name, int *len); /* malloc 副本，调用方 free */
const char *OOZipText(const OOZip *z, const char *name, int *len);   /* 直接指内部缓冲 */
int   OOZipSet(OOZip *z, const char *name, const void *data, int len); /* 有则替换，无则新增 */
int   OOZipDel(OOZip *z, const char *name);
int   OOZipWrite(const OOZip *z, const char *path);        /* store 打包写盘，1 成功 */

/* ---- 工具 ---- */
unsigned OOCrc32(const unsigned char *p, int n);
int   OOKindOf(const char *path);   /* 见下面 OO_* */
char *OOReadAll(const char *path, int *len);              /* 整文件读（malloc），失败 NULL */
int   OOWriteAll(const char *path, const void *data, int len);

#define OO_NONE 0
#define OO_DOCX 1
#define OO_XLSX 2
#define OO_PPTX 3
#define OO_MD   4
#define OO_CSV  5
#define OO_RTF  6
#define OO_PDF  7
#define OO_HTML 8
#define OO_JSON 9
#define OO_TXT  10
#define OO_WPL  11
#define OO_ODT  12
#define OO_ODS  13
#define OO_ODP  14
#define OO_EPUB 15
#define OO_PRC  16
#define OO_WRI  17
#define OO_FODT 18
#define OO_FODS 19
#define OO_FODP 20
#define OO_MHT  21
#define OO_UOF 22   /* 2.8：国产 UOF 文字处理（.uof/.uot/.uof3/.uot3/.uott3） */
#define OO_UOS 23   /* 2.8：UOF 电子表格，按取文字处理 */
#define OO_UOP 24   /* 2.8：UOF 演示，按取文字处理 */

#ifdef __cplusplus
}
#endif
#endif
