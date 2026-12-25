/* test28 - UOF 读写测试器：dump 段落 / 读后存回 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>
#include "qdoc.h"
#include "uof.h"

static void Dump(QDoc *d)
{
    printf("paras=%d total=%d\n", d->npar, QDocTotal(d));
    for (int i = 0; i < d->npar; i++)
    {
        printf("[%d] ", i);
        for (int j = 0; j < d->paras[i].nrun; j++)
        {
            QRun *r = &d->paras[i].runs[j];
            if (r->kind != 0) { printf("<img>"); continue; }
            for (int k = 0; k < r->len; k++)
            {
                wchar_t c = r->text[k];
                if (c == QCELL_CH) printf(" | ");
                else if (c == L'\n') printf("\\n");
                else if (c == L'\t') printf("\\t");
                else
                {
                    char u8[8] = {0};
                    WideCharToMultiByte(CP_UTF8, 0, &c, 1, u8, 7, NULL, NULL);
                    fputs(u8, stdout);
                }
            }
        }
        printf("\n");
    }
}

int main(int argc, char **argv)
{
    if (argc < 2) { printf("usage: test28 <in> [1 <out>]\n"); return 1; }
    wchar_t wp[1024];
    MultiByteToWideChar(CP_UTF8, 0, argv[1], -1, wp, 1024);
    QDoc d; memset(&d, 0, sizeof(d));
    if (!UofLoad(&d, wp)) { printf("load fail\n"); return 1; }
    Dump(&d);
    if (argc >= 4)
    {
        wchar_t op[1024];
        MultiByteToWideChar(CP_UTF8, 0, argv[3], -1, op, 1024);
        int isQrof = 0;
        { const char *e = argv[3]; int l = (int)strlen(e); if (l > 5 && !strcmp(e + l - 5, ".qrof")) isQrof = 1; }
        printf("save=%d\n", isQrof ? (QrofSave(&d, op) ? 1 : 0) : UofSave(&d, op));
        if (isQrof) { QDocFree(&d); return 0; }
        QDoc d2; memset(&d2, 0, sizeof(d2));
        if (UofLoad(&d2, op)) { printf("-- readback --\n"); Dump(&d2); QDocFree(&d2); }
    }
    QDocFree(&d);
    return 0;
}
