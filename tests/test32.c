/*
 * test32.c - 3.1 样式与目录自检（Windows / Linux 共用）
 *
 * 跑法：test32 <工作目录>
 * 验证：
 *   1. 内置六种样式的默认值在；
 *   2. 套标题样式后段落的字号/加粗确实写进了段落与 run；
 *   3. 插入目录得到“目录标题 + N 条目”，条目文字带点线与页码、tocSrc 指回标题段；
 *   4. QROF 6 存/读之后 sty、tocSrc、tocPar/tocN/tocLv 都在；
 *   5. docx 导出里 pStyle=HeadingN、styles.xml 有 Heading1–3 与 outlineLvl、正文含 TOC 域。
 */
#include "../src/qdoc.h"
#include "../src/qstyle.h"
#include "../src/layout.h"
#include "../src/ooxml.h"
#include "../src/oozip.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#ifdef _WIN32
typedef wchar_t WPATH;
#else
typedef char WPATH;
#endif

static int fails = 0;

static void Chk(const char *name, int ok)
{
    if (ok) printf("  ok   %s\n", name);
    else { printf("  FAIL %s\n", name); fails++; }
}

static void ToPath(const char *u8, WPATH *out, int cap)
{
    int n = (int)strlen(u8);
    if (n > cap - 2) n = cap - 2;
#ifdef _WIN32
    for (int i = 0; i < n; i++) out[i] = (WPATH)(unsigned char)u8[i];
    out[n] = 0;
#else
    memcpy(out, u8, (size_t)n);
    out[n] = 0;
#endif
}

static void AddP(QDoc *d, const wchar_t *t)
{
    d->pos = QDocTotal(d);
    QDocInsert(d, t, (int)wcslen(t), d->curSize, d->curBold, d->curUnder);
    QDocSplitPara(d);
}

/* 在文档里逐段找某段文字，返回段号，找不到 -1 */
static int FindP(const QDoc *d, const wchar_t *t)
{
    for (int i = 0; i < d->npar; i++)
    {
        if (d->paras[i].inTable) continue;
        int n = 0;
        wchar_t b[256];
        int L = QDocParaLen(d, i);
        if (L > 250) continue;
        /* 段落文字：把 run 拼起来 */
        int m = 0;
        for (int r = 0; r < d->paras[i].nrun && m < 250; r++)
        {
            const QRun *q = &d->paras[i].runs[r];
            for (int k = 0; k < q->len && m < 250; k++)
                b[m++] = q->text[k];
        }
        b[m] = 0;
        if (!wcscmp(b, t)) return i;
    }
    return -1;
}

int main(int argc, char **argv)
{
    const char *dir = argc > 1 ? argv[1] : ".";
    char p1[512], p2[512];
    snprintf(p1, sizeof(p1), "%s/t32.qrof", dir);
    snprintf(p2, sizeof(p2), "%s/t32.docx", dir);

    QDoc d;
    QDocInit(&d);

    /* ---- 1. 内置样式 ---- */
    Chk("六种内置样式", QSTY_COUNT == 6);
    Chk("正文 12pt 宋体", d.stys[QSTY_BODY].size == 12);
    Chk("标题1 18pt 加粗", d.stys[QSTY_H1].size == 18 && d.stys[QSTY_H1].bold == 1);
    Chk("标题2 16pt", d.stys[QSTY_H2].size == 16);
    Chk("目录条目 12pt", d.stys[QSTY_TOC].size == 12);

    /* ---- 2. 正文 + 三个标题 ---- */
    AddP(&d, L"第一章 总则");
    AddP(&d, L"1.1 适用范围");
    AddP(&d, L"1.1.1 定义");
    AddP(&d, L"正文一段用来凑页数的文字，写长一点好让目录页码有值。");
    for (int i = 0; i < 40; i++) AddP(&d, L"填充段落，让内容足够长，目录页码才不会是空值。");

    int p1i = FindP(&d, L"第一章 总则");
    int p2i = FindP(&d, L"1.1 适用范围");
    int p3i = FindP(&d, L"1.1.1 定义");
    Chk("找得到三个标题段", p1i >= 0 && p2i >= 0 && p3i >= 0);

    QDocApplyStyOne(&d, p1i, QSTY_H1);
    QDocApplyStyOne(&d, p2i, QSTY_H2);
    QDocApplyStyOne(&d, p3i, QSTY_H3);
    Chk("sty 记到 H1/H2/H3", d.paras[p1i].sty == QSTY_H1 && d.paras[p2i].sty == QSTY_H2 &&
                            d.paras[p3i].sty == QSTY_H3);
    {
        int sz = 0, b = 0, u = 0;
        QDocCharFmtAt(&d, QDocOffset(&d, p1i, 0), &sz, &b, &u);
        Chk("标题1 套用后字号 18pt 加粗", sz == 18 && b == 1);
    }

    /* ---- 3. 插目录 ---- */
    QLayout L;
    memset(&L, 0, sizeof(L));
    d.pos = 0;
    LayoutBuild(&L, &d);
    int nent = QDocInsertToc(&d, 3, &L);
    Chk("目录插入了 3 条", nent == 3);
    Chk("tocPar/tocN 记账", d.tocPar >= 0 && d.tocN == 3);
    Chk("目录标题段文字=目录", FindP(&d, L"目录") == d.tocPar);
    if (d.tocPar >= 0 && d.tocN > 0)
    {
        const QPara *e = &d.paras[d.tocPar + 1];
        Chk("首条目 sty=目录条目", e->sty == QSTY_TOC);
        Chk("首条目 tocSrc 指回标题段", e->tocSrc >= 0);
        int n = QDocParaLen(&d, d.tocPar + 1);
        Chk("条目文字里有点线", n > 4);
        int dot = 0;
        for (int r = 0; r < e->nrun; r++)
            for (int k = 0; k < e->runs[r].len; k++)
                if (e->runs[r].text[k] == 0x00B7 || e->runs[r].text[k] == L'.') dot++;
        Chk("点线不少于 5 个", dot >= 5);
    }
    LayoutFree(&L);

    /* ---- 4. QROF 6 往返 ---- */
    WPATH w1[600];
    ToPath(p1, w1, 600);
    Chk("qrof 存盘", QrofSave(&d, w1) == 1);
    QDoc r;
    QDocInit(&r);
    Chk("qrof 读回", QrofLoad(&r, w1) == 1);
    /* 插目录后段落序号整体后移，读回后按文字重新定位 */
    int r1 = FindP(&r, L"第一章 总则");
    int r3 = FindP(&r, L"1.1.1 定义");
    Chk("读回后还能找到标题段", r1 >= 0 && r3 >= 0);
    Chk("读回 sty 还在", r1 >= 0 && r.paras[r1].sty == QSTY_H1 &&
                        r3 >= 0 && r.paras[r3].sty == QSTY_H3);
    Chk("读回 toc 记账还在", r.tocPar == d.tocPar && r.tocN == d.tocN && r.tocLv == 3);
    Chk("读回条目 tocSrc 还在", r.tocN > 0 && r.paras[r.tocPar + 1].tocSrc == d.paras[d.tocPar + 1].tocSrc);
    Chk("读回样式默认值还在", r.stys[QSTY_H2].size == 16);
    QDocFree(&r);

    /* ---- 5. docx 导出 ---- */
    Chk("docx 导出", OODocxExport(&d, p2, NULL) == 1);
    {
        OOZip z;
        memset(&z, 0, sizeof(z));
        int okz = OOZipRead(&z, p2);
        Chk("docx 能当 zip 读", okz == 1);
        int nl = 0;
        const char *doc = OOZipText(&z, "word/document.xml", &nl);
        Chk("document.xml 有", doc && nl > 0);
        int hasFld = doc ? 0 : 0;
        int hasSty = 0;
        if (doc)
        {
            for (int i = 0; i + 16 < nl; i++)
            {
                if (!memcmp(doc + i, "<w:fldChar w:fld", 16)) hasFld = 1;
                if (!memcmp(doc + i, "<w:pStyle w:val=", 16)) hasSty = 1;
            }
        }
        Chk("正文里有 TOC 域标记", hasFld);
        Chk("正文里有 pStyle", hasSty);
        const char *sty = OOZipText(&z, "word/styles.xml", &nl);
        Chk("styles.xml 里 Heading1", sty && strstr(sty, "w:styleId=\"Heading1\""));
        Chk("styles.xml 里 Heading3", sty && strstr(sty, "w:styleId=\"Heading3\""));
        Chk("styles.xml 里有 outlineLvl", sty && strstr(sty, "w:outlineLvl"));
        Chk("styles.xml 只闭合一次", sty && !strstr((char *)sty + 6, "</w:styles></w:styles>"));
        OOZipFree(&z);
    }

    QDocFree(&d);
    if (fails) { printf("\nFAIL %d\n", fails); return 1; }
    printf("\nALL OK\n");
    return 0;
}
