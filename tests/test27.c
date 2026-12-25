#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "qdoc.h"
#include "more27.h"
#include "cfbw.h"

static void DumpDoc(QDoc *d)
{
    for (int i = 0; i < d->npar; i++)
    {
        printf("[%02d] ", i);
        QPara *p = &d->paras[i];
        for (int j = 0; j < p->nrun; j++)
        {
            QRun *r = &p->runs[j];
            if (r->kind == 1) { printf("<IMG %dx%d %dB>", r->imgW, r->imgH, r->imglen); continue; }
            for (int k = 0; k < r->len; k++)
            {
                wchar_t c[2] = { r->text[k], 0 };
                char u8[8] = { 0 };
                if (c[0] == QCELL_CH) { printf("|"); continue; }
                if (c[0] == QIMG_CH) { printf("<img>"); continue; }
                WideCharToMultiByte(CP_UTF8, 0, c, 1, u8, 8, NULL, NULL);
                printf("%s", u8);
            }
        }
        printf("\n");
    }
}

static int MakeMsg(const char *path)
{
    CfbW *w = CfbWNew();
    char subj[] = "季度对账（.msg 测试）";
    char body[] = "老王：\n本月对账差价 1,204 元，附件是明细，麻烦核一下。\n—— 阿李";
    char from[] = "李经理";
    char mail[] = "li@example.com";
    char to[] = "wang@example.com";
    char cc[] = "cc@example.com";
    char att[] = "对账明细.xlsx";
    char wp[512];
    snprintf(wp, sizeof(wp), "%s", path);
    CfbWAdd(w, L"__substg1.0_0037", subj, (int)strlen(subj));
    CfbWAdd(w, L"__substg1.0_1000", body, (int)strlen(body));
    CfbWAdd(w, L"__substg1.0_0C1A", from, (int)strlen(from));
    CfbWAdd(w, L"__substg1.0_0C1F", mail, (int)strlen(mail));
    CfbWAdd(w, L"__substg1.0_0E04", to, (int)strlen(to));
    CfbWAdd(w, L"__substg1.0_0E03", cc, (int)strlen(cc));
    CfbWAdd(w, L"__substg1.0_3707", att, (int)strlen(att));
    CfbWAdd(w, L"__substg1.0_3704", "dummy", 5);
    int ok = CfbWSave(w, wp);
    CfbWFree(w);
    return ok;
}

int main(int argc, char **argv)
{
    if (argc > 2 && !strcmp(argv[1], "mkmsg"))
    {
        int r = MakeMsg(argv[2]);
        printf("mkmsg %s => %d\n", argv[2], r);
        return r ? 0 : 1;
    }

    QDoc doc;
    QDocInit(&doc);
    wchar_t wpath[512];
    MultiByteToWideChar(CP_UTF8, 0, argv[1], -1, wpath, 512);

    int mode = argc > 2 ? atoi(argv[2]) : 0;   /* 0 读 1 读后存回 */
    int ok = 0;
    const char *ext = strrchr(argv[1], '.');
    if (!strcmp(ext, ".ics")) ok = IcsLoad(&doc, wpath);
    else if (!strcmp(ext, ".vcf")) ok = VcfLoad(&doc, wpath);
    else if (!strcmp(ext, ".eml")) { ok = EmlLoad2(&doc, wpath); if (!ok) ok = 0; }
    else if (!strcmp(ext, ".msg")) ok = MsgLoad(&doc, wpath);
    else if (!strcmp(ext, ".xps") || !strcmp(ext, ".oxps")) ok = XpsLoad(&doc, wpath);
    printf("== load %s => %d, paras=%d\n", argv[1], ok, doc.npar);
    DumpDoc(&doc);

    if (mode == 1 && argc > 3)
    {
        wchar_t wout[512];
        MultiByteToWideChar(CP_UTF8, 0, argv[3], -1, wout, 512);
        int sv = 0;
        if (!strcmp(ext, ".ics")) sv = IcsSave(&doc, wout);
        else if (!strcmp(ext, ".vcf")) sv = VcfSave(&doc, wout);
        else if (!strcmp(ext, ".eml")) sv = EmlSave2(&doc, wout);
        printf("== save => %d %s\n", sv, argv[3]);
    }
    QDocFree(&doc);
    return ok ? 0 : 1;
}
