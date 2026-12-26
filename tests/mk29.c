/*
 * mk29.c — 2.9 WPS 家族样本生成器。用法：mk29 <输出目录>
 * 造出五种壳：OLE2 老二进制、ZIP 壳、RTF、HTML、纯文本，外加两条
 * "WPS 私有二进制"（OLE2 里没有 Office 流，只有自建文字流）。
 */
#include "qdoc.h"
#include "qref.h"
#include "qsl.h"
#include "docw.h"
#include "xlsw.h"
#include "pptw.h"
#include "rtf.h"
#include "html.h"
#include "cfbw.h"
#include "ooxml.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <stdlib.h>

static void P(QDoc *d, const wchar_t *t)
{
    d->pos = d->anchor = QDocTotal(d);
    QDocInsert(d, t, (int)wcslen(t), 12, 0, 0);
    d->pos = d->anchor = QDocTotal(d);
    QDocSplitPara(d);
}

static void U16(const wchar_t *t, unsigned char *out, int *len)
{
    int n = (int)wcslen(t);
    for (int i = 0; i < n; i++)
    {
        out[i * 2] = (unsigned char)(t[i] & 0xFF);
        out[i * 2 + 1] = (unsigned char)((t[i] >> 8) & 0xFF);
    }
    *len = n * 2;
}

int main(int argc, char **argv)
{
    if (argc < 2) { fprintf(stderr, "usage: mk29 <dir>\n"); return 2; }
    const char *dir = argv[1];
    char path[1200];

    /* 1) w1.wps：Word 97 老二进制 */
    FILE *f = NULL;
    {
        QDoc d;
        QDocInit(&d);
        P(&d, L"WPS 老二进制样例");
        P(&d, L"第二段：A&B 与 中文，验证段落与实体");
        P(&d, L"第三段：结尾");
        snprintf(path, sizeof(path), "%s/w1.wps", dir);
        int ok = DocWrite(&d, path);
        printf("w1.wps doc-bin %s\n", ok ? "ok" : "FAIL");
        QDocFree(&d);
    }

    /* 2) w2.wps：DOCX 壳 */
    {
        QDoc d;
        QDocInit(&d);
        P(&d, L"WPS 里其实是 DOCX");
        P(&d, L"第二段：ZIP 壳要按 word/document.xml 认");
        snprintf(path, sizeof(path), "%s/w2.wps", dir);
        int ok = OODocxExport(&d, path, NULL);
        printf("w2.wps docx-shell %s\n", ok ? "ok" : "FAIL");
        QDocFree(&d);
    }

    /* 3) w3.wps：RTF */
    {
        QDoc d;
        QDocInit(&d);
        P(&d, L"WPS 里其实是 RTF");
        P(&d, L"第二段：花括号开头");
        snprintf(path, sizeof(path), "%s/w3.wps", dir);
        wchar_t wpath[1200];
        mbstowcs(wpath, path, 1200);
        int ok = RtfSave(&d, wpath);
        printf("w3.wps rtf %s\n", ok ? "ok" : "FAIL");
        QDocFree(&d);
    }

    /* 4) w4.wps：纯文本（UTF-8） */
    {
        snprintf(path, sizeof(path), "%s/w4.wps", dir);
        f = fopen(path, "wb");
        const char *txt = "WPS 里其实是纯文本\n第二行：中文直接落盘\n";
        fwrite(txt, 1, strlen(txt), f);
        fclose(f);
        printf("w4.wps text ok\n");
    }

    /* 5) w5.wps：私有二进制（OLE2 + 自建 WpsText 流，UTF-16LE） */
    {
        wchar_t t[400];
        wcscpy(t, L"WPS 私有二进制样例\r\n第二行：正文只在私有流里\r\n第三行：末尾");
        unsigned char buf[900];
        int bl = 0;
        U16(t, buf, &bl);
        unsigned char junk[256];
        for (int i = 0; i < 256; i++) junk[i] = (unsigned char)(i * 7 + 3);
        CfbW *w = CfbWNew();
        CfbWAdd(w, L"WpsText", buf, bl);
        CfbWAdd(w, L"Data", junk, 256);
        snprintf(path, sizeof(path), "%s/w5.wps", dir);
        int ok = CfbWSave(w, path);
        printf("w5.wps private %s\n", ok ? "ok" : "FAIL");
        CfbWFree(w);
    }

    /* 6) w6.wps：HTML */
    {
        QDoc d;
        QDocInit(&d);
        P(&d, L"WPS 里其实是网页");
        P(&d, L"第二段：<html> 开头");
        snprintf(path, sizeof(path), "%s/w6.wps", dir);
        wchar_t wpath[1200];
        mbstowcs(wpath, path, 1200);
        int ok = HtmlSave(&d, wpath);
        printf("w6.wps html %s\n", ok ? "ok" : "FAIL");
        QDocFree(&d);
    }

    /* 7) s1.et：Excel 97 二进制 */
    {
        QRef s;
        QRefInit(&s);
        QRefReset(&s, 3, 4);
        QRefSetCell(&s, 0, 0, L"项目");
        QRefSetCell(&s, 0, 1, L"数量");
        QRefSetCell(&s, 1, 0, L"键盘");
        QRefSetCell(&s, 1, 1, L"12");
        snprintf(path, sizeof(path), "%s/s1.et", dir);
        int ok = XlsWrite(&s, path);
        printf("s1.et xls-bin %s\n", ok ? "ok" : "FAIL");
        QRefFree(&s);
    }

    /* 8) s2.et：私有二进制（表格私有流） */
    {
        wchar_t t[400];
        wcscpy(t, L"WPS 表格私有样例\r\n第一行：项目 数量\r\n第二行：键盘 12");
        unsigned char buf[900];
        int bl = 0;
        U16(t, buf, &bl);
        CfbW *w = CfbWNew();
        CfbWAdd(w, L"SheetText", buf, bl);
        snprintf(path, sizeof(path), "%s/s2.et", dir);
        int ok = CfbWSave(w, path);
        printf("s2.et private %s\n", ok ? "ok" : "FAIL");
        CfbWFree(w);
    }

    /* 9) s3.et：XLSX 壳 */
    {
        QRef s;
        QRefInit(&s);
        QRefReset(&s, 2, 4);
        QRefSetCell(&s, 0, 0, L"项目");
        QRefSetCell(&s, 0, 1, L"数量");
        QRefSetCell(&s, 1, 0, L"鼠标");
        QRefSetCell(&s, 1, 1, L"7");
        snprintf(path, sizeof(path), "%s/s3.et", dir);
        int ok = OOXlsxExport(&s, path, NULL);
        printf("s3.et xlsx-shell %s\n", ok ? "ok" : "FAIL");
        QRefFree(&s);
    }

    /* 10) p1.dps：PPT 97 二进制 */
    {
        QSl d;
        QSlInit(&d);
        QSlSetText(&d, 0, 0, L"WPS 演示样例");
        QSlSetText(&d, 0, 1, L"第一页正文：PPT 老二进制");
        int p1 = QSlAddPage(&d, 0);
        if (p1 > 0)
        {
            QSlSetText(&d, p1, 0, L"第二页标题");
            QSlSetText(&d, p1, 1, L"第二页正文");
        }
        snprintf(path, sizeof(path), "%s/p1.dps", dir);
        int ok = PptWrite(&d, path);
        printf("p1.dps ppt-bin %s\n", ok ? "ok" : "FAIL");
        QSlFree(&d);
    }

    return 0;
}
