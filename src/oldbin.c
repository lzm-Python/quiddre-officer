/*
 * oldbin.c — 老式二进制 Office 文件的统一入口。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "oldbin.h"
#include "cfb.h"
#include "doc.h"
#include "xls.h"
#include "ppt.h"

int OldBinKind(OLD_PATH path)
{
    Cfb *c = CfbOpen(path);
    if (!c) return 0;
    int k = 0;
    if (CfbHas(c, L"WordDocument")) k = 1;
    else if (CfbHas(c, L"Workbook") || CfbHas(c, L"Book")) k = 2;
    else if (CfbHas(c, L"PowerPoint Document")) k = 3;
    CfbClose(c);
    return k;
}

int OldBinLoadDoc(QDoc *d, OLD_PATH path)
{
    Cfb *c = CfbOpen(path);
    if (!c) return 0;
    int wl = 0, al = 0, bl = 0;
    unsigned char *w = CfbStreamByName(c, L"WordDocument", &wl);
    unsigned char *t0 = CfbStreamByName(c, L"0Table", &al);
    unsigned char *t1 = CfbStreamByName(c, L"1Table", &bl);
    int ok = 0;
    if (w && wl > 0) ok = DocLoad(d, w, wl, t0, al, t1, bl);
    free(w); free(t0); free(t1);
    CfbClose(c);
    return ok;
}

int OldBinLoadXls(QRef *s, OLD_PATH path)
{
    Cfb *c = CfbOpen(path);
    if (!c) return 0;
    int n = 0;
    unsigned char *wb = CfbStreamByName(c, L"Workbook", &n);
    if (!wb) wb = CfbStreamByName(c, L"Book", &n);
    int ok = 0;
    if (wb && n > 0) ok = XlsLoad(s, wb, n);
    free(wb);
    CfbClose(c);
    return ok;
}

int OldBinLoadPpt(QSl *d, OLD_PATH path)
{
    Cfb *c = CfbOpen(path);
    if (!c) return 0;
    int n = 0;
    unsigned char *doc = CfbStreamByName(c, L"PowerPoint Document", &n);
    int ok = 0;
    if (doc && n > 0) ok = PptLoad(d, doc, n);
    free(doc);
    CfbClose(c);
    return ok;
}
