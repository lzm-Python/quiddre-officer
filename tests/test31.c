/*
 * test31.c - 3.0 公式落盘自检（Windows / Linux 共用）
 *
 * 跑法：test31 <工作目录>
 * 验证三件事：
 *   1. .qref 存/读之后公式还在、重算出来的值还对；
 *   2. .xlsx 里公式格写成 <f> + <v>，读回来值对；
 *   3. .xls 里公式格写成 FORMULA 记录（带缓存结果），读回来值对。
 */
#include "../src/qref.h"
#include "../src/xls.h"
#include "../src/xlsw.h"
#include "../src/xlspg.h"
#include "../src/cfb.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#ifdef _WIN32
typedef wchar_t PCH;
#else
typedef char PCH;
#endif

int OOXlsxImport(QRef *s, const char *path);
int OOXlsxExport(const QRef *s, const char *path, const void *base);
int XlsLoad(QRef *s, const unsigned char *wb, int len);
int XlsWrite(QRef *s, XLSW_PATH path);

static int fails = 0;

static void Chk(const char *name, int ok)
{
    if (ok) printf("  ok   %s\n", name);
    else { printf("  FAIL %s\n", name); fails++; }
}

static void Make(QRef *s)
{
    QRefInit(s);
    QRefReset(s, 6, 4);
    QRefSetCell(s, 0, 0, L"1");
    QRefSetCell(s, 1, 0, L"2");
    QRefSetCell(s, 2, 0, L"3");
    QRefSetCell(s, 0, 1, L"苹果");
    QRefSetCell(s, 1, 1, L"香蕉");
    QRefSetCell(s, 0, 2, L"10");
    QRefSetCell(s, 1, 2, L"20");
    QRefSetCell(s, 0, 3, L"=SUM(A1:A3)");
    QRefSetCell(s, 1, 3, L"=SUM(A1:A3)*2");
    QRefSetCell(s, 2, 3, L"=IF(C1>15,\"贵\",\"便宜\")");
    QRefRecalc(s);
}

static double Num(QRef *s, int r, int c)
{
    wchar_t b[128];
    const wchar_t *t = QRefDisp(s, r, c, b, 128);
    return wcstod(t, NULL);
}

static void ToPath(const char *u8, PCH *out, int cap)
{
    int n = (int)strlen(u8);
    if (n > cap - 2) n = cap - 2;
#ifdef _WIN32
    for (int i = 0; i < n; i++) out[i] = (PCH)(unsigned char)u8[i];
    out[n] = 0;
#else
    memcpy(out, u8, (size_t)n);
    out[n] = 0;
#endif
}

/* 只查字符串出现（zip 里的 XML 是明文 deflate，搜索前先确认是存储式或可搜） */
static int FileHas(const char *path, const char *needle)
{
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n <= 0 || n > 64 * 1024 * 1024) { fclose(f); return 0; }
    char *b = (char *)malloc((size_t)n + 1);
    if (!b) { fclose(f); return 0; }
    size_t got = fread(b, 1, (size_t)n, f);
    b[got] = 0;
    fclose(f);
    int hit = 0;
    for (long i = 0; i + (long)strlen(needle) <= (long)got; i++)
    {
        if (!memcmp(b + i, needle, strlen(needle))) { hit = 1; break; }
    }
    free(b);
    return hit;
}

int main(int argc, char **argv)
{
    const char *dir = argc > 1 ? argv[1] : ".";
    char p1[512], p2[512], p3[512];
    snprintf(p1, sizeof(p1), "%s/t31.qref", dir);
    snprintf(p2, sizeof(p2), "%s/t31.xlsx", dir);
    snprintf(p3, sizeof(p3), "%s/t31.xls", dir);

    QRef a;
    Make(&a);
    Chk("内存里 SUM=6", Num(&a, 0, 3) == 6.0);
    Chk("内存里 SUM*2=12", Num(&a, 1, 3) == 12.0);

    /* ---- 1. qref 往返 ---- */
    PCH w1[600];
    ToPath(p1, w1, 600);
    int ok1 = QRefSave(&a, w1);
    Chk("qref 存盘", ok1 == 1);
    QRef b;
    QRefInit(&b);
    int ok2 = QRefLoad(&b, w1);
    Chk("qref 读回", ok2 == 1);
    Chk("qref 公式还在", !wcscmp(QRefCell(&b, 0, 3), L"=SUM(A1:A3)"));
    Chk("qref 读回 SUM=6", Num(&b, 0, 3) == 6.0);
    QRefFree(&b);

    /* ---- 2. xlsx 往返 ---- */
    int ok3 = OOXlsxExport(&a, p2, NULL);
    Chk("xlsx 导出", ok3 == 1);
    QRef c;
    QRefInit(&c);
    int ok4 = OOXlsxImport(&c, p2);
    Chk("xlsx 读回", ok4 == 1);
    Chk("xlsx 读回 SUM=6", Num(&c, 0, 3) == 6.0);
    Chk("xlsx 读回 SUM*2=12", Num(&c, 1, 3) == 12.0);
    Chk("xlsx 读回 IF=便宜", !wcscmp(QRefCell(&c, 2, 3), L"便宜"));
    QRefFree(&c);

    /* ---- 3. xls 往返（FORMULA 记录）---- */
    PCH w3[600];
    ToPath(p3, w3, 600);
    int ok5 = XlsWrite(&a, w3);
    Chk("xls 导出", ok5 == 1);
    {
        /* 直接在 Workbook 流里找 FORMULA 记录字节：类型 0x06 0x00 + 长度字段，
           用不着解容器，读盘后扫一遍就够（小样本，全是明文记录） */
        FILE *f = fopen(p3, "rb");
        int gotFormula = 0;
        if (f)
        {
            fseek(f, 0, SEEK_END);
            long n = ftell(f);
            fseek(f, 0, SEEK_SET);
            unsigned char *raw = (unsigned char *)malloc((size_t)n);
            if (raw && fread(raw, 1, (size_t)n, f) == (size_t)n)
            {
                for (long i = 0; i + 4 < n; i++)
                {
                    if (raw[i] == 0x06 && raw[i + 1] == 0x00)
                    {
                        unsigned len = (unsigned)raw[i + 2] | ((unsigned)raw[i + 3] << 8);
                        if (len >= 20 && len <= 4096) { gotFormula = 1; break; }
                    }
                }
            }
            free(raw);
            fclose(f);
        }
        Chk("xls 里有 FORMULA 记录", gotFormula);
    }
    QRef d;
    QRefInit(&d);
    {
        /* 复用现有读入口：先剥 OLE2 拿 Workbook 流 */
        FILE *f = fopen(p3, "rb");
        int ok6 = 0;
        int wbn = 0;
        if (f)
        {
            fseek(f, 0, SEEK_END);
            long n = ftell(f);
            fseek(f, 0, SEEK_SET);
            unsigned char *raw = (unsigned char *)malloc((size_t)n);
            if (raw && fread(raw, 1, (size_t)n, f) == (size_t)n)
            {
                Cfb *cf = CfbOpenMem(raw, (int)n);
                unsigned char *wb = cf ? CfbStreamByName(cf, L"Workbook", &wbn) : NULL;
                if (wb)
                {
                    ok6 = XlsLoad(&d, wb, wbn);
                    free(wb);
                }
                if (cf) CfbClose(cf);
            }
            free(raw);
            fclose(f);
        }
        Chk("xls 读回", ok6 == 1);
    }
    Chk("xls 读回 SUM=6", Num(&d, 0, 3) == 6.0);
    Chk("xls 读回 SUM*2=12", Num(&d, 1, 3) == 12.0);
    QRefFree(&d);

    /* ptg 翻译本身：认得就出字节，认不得返回 -1 */
    {
        unsigned char buf[512];
        Chk("ptg SUM(A1:A3)", XlsPtg(L"=SUM(A1:A3)", buf, 512) > 0);
        Chk("ptg A1+2*3", XlsPtg(L"=A1+2*3", buf, 512) > 0);
        Chk("ptg 不认的函数退回", XlsPtg(L"=NOSUCH(1)", buf, 512) < 0);
    }

    QRefFree(&a);
    if (fails) { printf("\nFAIL %d\n", fails); return 1; }
    printf("\nALL OK\n");
    return 0;
}
