/* mk32.c —— 出一份 .qrsl 样本，给 --printpdf 验幻灯片打印用 */
#include "../src/qsl.h"
#include "../src/qref.h"
#include <stdio.h>
#include <string.h>

#ifdef _WIN32
typedef wchar_t PCH;
#else
typedef char PCH;
#endif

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

int main(int argc, char **argv)
{
    char path[512];
    snprintf(path, sizeof(path), "%s/p-test.qrsl", argc > 1 ? argv[1] : ".");
    PCH wp[600];
    ToPath(path, wp, 600);

    QSl d;
    QSlInit(&d);
    QSlSetText(&d, 0, 0, L"Quiddre Officer 3.0");
    QSlSetText(&d, 0, 1, L"打印直出：一页幻灯片一页纸，字是矢量的");
    int p1 = QSlAddPage(&d, 0);
    if (p1 > 0)
    {
        QSlSetText(&d, p1, 0, L"第二页标题");
        QSlSetText(&d, p1, 1, L"这里验的是矢量绘制与分页");
    }
    int ok = QSlSave(&d, wp);
    printf("qrsl %s -> %s\n", ok ? "ok" : "FAIL", path);
    QSlFree(&d);
    return ok ? 0 : 1;
}
