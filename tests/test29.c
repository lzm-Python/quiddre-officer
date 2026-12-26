/*
 * test29.c — 2.9 WPS 家族按容器认路的自测。用法：test29 <样本目录>
 * 逐个打开 w1..w6.wps / s1..s3.et / p1.dps，打印识别结果；
 * 再验 w1.wps（Word 二进制）、w2.wps（DOCX 壳）存回后重新打开是否一致。
 */
#include "qdoc.h"
#include "qref.h"
#include "qsl.h"
#include "wps.h"
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include <stdlib.h>

static void ShowDoc(const char *tag, QDoc *d)
{
    printf("%-10s 段落=%-4d 字=%-5d 表=%d\n", tag, d->npar, QDocTotal(d), d->ntbl);
    if (d->npar > 0 && d->paras[0].len > 0 && d->paras[0].runs)
    {
        char u8[512] = { 0 };
        wcstombs(u8, d->paras[0].runs[0].text, sizeof(u8) - 1);
        printf("           首段：%s\n", u8);
    }
}

static int LoadDoc(const char *dir, const char *name, const char *tag)
{
    char p[1200];
    wchar_t wp[1200];
    snprintf(p, sizeof(p), "%s/%s", dir, name);
    mbstowcs(wp, p, 1200);
    QDoc d;
    QDocInit(&d);
    int ok = WpsDocLoad(&d, wp);
    if (!ok) printf("%-10s 打不开\n", tag);
    else ShowDoc(tag, &d);
    QDocFree(&d);
    return ok;
}

static int LoadSheet(const char *dir, const char *name, const char *tag)
{
    char p[1200];
    wchar_t wp[1200];
    snprintf(p, sizeof(p), "%s/%s", dir, name);
    mbstowcs(wp, p, 1200);
    QRef s;
    QRefInit(&s);
    int ok = WpsSheetLoad(&s, wp);
    if (!ok) printf("%-10s 打不开\n", tag);
    else
    {
        printf("%-10s 行=%-3d 列=%-3d A1=%.30ls B2=%.20ls\n", tag, s.rows, s.cols,
               s.c ? s.c[0].t : L"", (s.rows > 1 && s.cols > 1 && s.c) ? s.c[s.cols + 1].t : L"");
    }
    QRefFree(&s);
    return ok;
}

static int LoadDeck(const char *dir, const char *name, const char *tag)
{
    char p[1200];
    wchar_t wp[1200];
    snprintf(p, sizeof(p), "%s/%s", dir, name);
    mbstowcs(wp, p, 1200);
    QSl d;
    QSlInit(&d);
    int ok = WpsDeckLoad(&d, wp);
    if (!ok) printf("%-10s 打不开\n", tag);
    else printf("%-10s 页=%d 首页标题=%.30ls\n", tag, d.np, QSlBoxText(&d, 0, 0));
    QSlFree(&d);
    return ok;
}

int main(int argc, char **argv)
{
    if (argc < 2) { fprintf(stderr, "usage: test29 <dir>\n"); return 2; }
    const char *dir = argv[1];
    int bad = 0;

    bad += !LoadDoc(dir, "w1.wps", "w1(OLE2)");
    bad += !LoadDoc(dir, "w2.wps", "w2(ZIP)");
    bad += !LoadDoc(dir, "w3.wps", "w3(RTF)");
    bad += !LoadDoc(dir, "w4.wps", "w4(TXT)");
    bad += !LoadDoc(dir, "w5.wps", "w5(私有)");
    bad += !LoadDoc(dir, "w6.wps", "w6(HTML)");
    bad += !LoadSheet(dir, "s1.et", "s1(OLE2)");
    bad += !LoadSheet(dir, "s2.et", "s2(私有)");
    bad += !LoadSheet(dir, "s3.et", "s3(ZIP)");
    bad += !LoadDeck(dir, "p1.dps", "p1(OLE2)");

    /* ---- 存回：Word 二进制 ---- */
    {
        char src[1200], dst[1200];
        wchar_t ws[1200], wd[1200];
        snprintf(src, sizeof(src), "%s/w1.wps", dir);
        snprintf(dst, sizeof(dst), "%s/w1save.wps", dir);
        mbstowcs(ws, src, 1200);
        mbstowcs(wd, dst, 1200);

        QDoc a, b;
        QDocInit(&a);
        QDocInit(&b);
        int ok1 = WpsDocLoad(&a, ws);
        int tot1 = QDocTotal(&a), par1 = a.npar;
        int ok2 = ok1 ? WpsDocSave(&a, wd) : 0;
        int ok3 = ok2 ? WpsDocLoad(&b, wd) : 0;
        printf("w1 存回：读=%d 存=%d 再读=%d  段落 %d→%d  字 %d→%d\n",
               ok1, ok2, ok3, par1, b.npar, tot1, QDocTotal(&b));
        if (!ok3 || par1 != b.npar || tot1 != QDocTotal(&b)) { printf("w1 存回不一致\n"); bad++; }
        QDocFree(&a);
        QDocFree(&b);
    }

    /* ---- 存回：DOCX 壳（后缀还是 .wps，容器仍是 ZIP） ---- */
    {
        char src[1200], dst[1200];
        wchar_t ws[1200], wd[1200];
        snprintf(src, sizeof(src), "%s/w2.wps", dir);
        snprintf(dst, sizeof(dst), "%s/w2save.wps", dir);
        mbstowcs(ws, src, 1200);
        mbstowcs(wd, dst, 1200);

        QDoc a, b;
        QDocInit(&a);
        QDocInit(&b);
        int ok1 = WpsDocLoad(&a, ws);
        int par1 = a.npar;
        int ok2 = ok1 ? WpsDocSave(&a, wd) : 0;
        int ok3 = ok2 ? WpsDocLoad(&b, wd) : 0;

        /* 存出来的还是不是 ZIP 壳 */
        FILE *f = fopen(dst, "rb");
        unsigned char h[4] = { 0, 0, 0, 0 };
        if (f) { fread(h, 1, 4, f); fclose(f); }
        int isZip = h[0] == 'P' && h[1] == 'K';

        printf("w2 存回：读=%d 存=%d 再读=%d  段落 %d→%d  ZIP壳=%d\n",
               ok1, ok2, ok3, par1, b.npar, isZip);
        if (!ok3 || par1 != b.npar || !isZip) { printf("w2 存回不一致\n"); bad++; }
        QDocFree(&a);
        QDocFree(&b);
    }

    /* ---- 私有二进制只读：存回必须失败 ---- */
    {
        char src[1200], dst[1200];
        wchar_t ws[1200], wd[1200];
        snprintf(src, sizeof(src), "%s/w5.wps", dir);
        snprintf(dst, sizeof(dst), "%s/w5save.wps", dir);
        mbstowcs(ws, src, 1200);
        mbstowcs(wd, dst, 1200);
        QDoc a;
        QDocInit(&a);
        int ok1 = WpsDocLoad(&a, ws);
        int ok2 = ok1 ? WpsDocSave(&a, wd) : 0;
        printf("w5 私有：读=%d 存回=%d（应为 0）\n", ok1, ok2);
        if (!ok1 || ok2) bad++;
        QDocFree(&a);
    }

    printf(bad ? "\nFAIL %d\n" : "\nALL OK\n", bad);
    return bad ? 1 : 0;
}
