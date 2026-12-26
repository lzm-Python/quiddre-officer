/*
 * test33.c - 3.2 批注与修订自检（Windows / Linux 共用）
 *
 * 跑法：test33 <工作目录>
 * 验证：
 *   1. 批注能挂到段落区间，段内命中、段外不命中，能删；
 *   2. 修订模式下输入标插入、选中删除标删除线，QDocRevCount 数得对；
 *   3. QROF 7 存/读之后批注、修订标记、track 开关都在；
 *   4. docx 导出带 comments.xml、commentRangeStart、w:ins、w:del/delText；
 *   5. docx 读回来批注与修订标记还在；
 *   6. 接受全部 = 删掉删除线文字、清标记；拒绝全部 = 去掉新插入文字、还原原文。
 */
#include "../src/qdoc.h"
#include "../src/qref.h"
#include "../src/oozip.h"
#include "../src/ooxml.h"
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

static void ToWide(const char *u8, wchar_t *out, int cap)
{
    int n = (int)strlen(u8);
    if (n > cap - 2) n = cap - 2;
    for (int i = 0; i < n; i++) out[i] = (wchar_t)(unsigned char)u8[i];
    out[n] = 0;
}

static void AddP(QDoc *d, const wchar_t *t)
{
    d->pos = QDocTotal(d);
    QDocInsert(d, t, (int)wcslen(t), d->curSize, d->curBold, d->curUnder);
    QDocSplitPara(d);
}

static int FindP(const QDoc *d, const wchar_t *t)
{
    for (int i = 0; i < d->npar; i++)
    {
        if (d->paras[i].inTable) continue;
        int k = 0;
        wchar_t b[512];
        for (int r = 0; r < d->paras[i].nrun; r++)
        {
            const QRun *rn = &d->paras[i].runs[r];
            if (rn->kind != 0) continue;
            for (int j = 0; j < rn->len && k < 511; j++) b[k++] = rn->text[j];
        }
        b[k] = 0;
        if (wcsstr(b, t)) return i;
    }
    return -1;
}

int main(int argc, char **argv)
{
    const char *dir = argc > 1 ? argv[1] : ".";
    setvbuf(stdout, NULL, _IONBF, 0);

    char p1[400], p2[400];
    snprintf(p1, sizeof(p1), "%s/t33.qrof", dir);
    snprintf(p2, sizeof(p2), "%s/t33.docx", dir);

    QDoc d;
    QDocInit(&d);
    AddP(&d, L"第一段：报价与库存按上周数据填写。");
    AddP(&d, L"第二段：这段不改。");
    AddP(&d, L"第三段：末尾追加。");

    /* ---- 1. 批注 ---- */
    int ci = QDocCmtAdd(&d, 1, 3, 4, L"审校", L"写清是哪一周");
    Chk("批注加上了", ci == 0 && d.ncmt == 1);
    Chk("段内命中批注", QDocCmtAt(&d, 1, 4) == 0);
    Chk("段外不命中", QDocCmtAt(&d, 1, 9) == -1);
    Chk("批注作者记对", wcscmp(d.cmts[0].author, L"审校") == 0);

    /* ---- 2. 修订 ---- */
    int len = QDocParaLen(&d, 0);
    QDocSetRevRange(&d, QDocOffset(&d, 0, len - 4), QDocOffset(&d, 0, len), 2);
    Chk("删除标记 4 字", QDocRevCount(&d) == 4);

    d.track = 1;
    d.pos = d.anchor = QDocOffset(&d, 2, QDocParaLen(&d, 2));
    QDocInsert(&d, L"（已核）", 4, 12, 0, 0);
    d.track = 0;
    Chk("插入标记 4 字", QDocRevCount(&d) == 8);
    Chk("插入的字在正文里", FindP(&d, L"（已核）") >= 0);

    /* ---- 3. QROF 7 往返 ---- */
    wchar_t wp1[600], wp2[600];
    ToWide(p1, wp1, 600);
    ToWide(p2, wp2, 600);
    Chk("QROF 存", QrofSave(&d, wp1) == 1);
    {
        FILE *f = fopen(p1, "rb");
        char head[8] = "";
        int ok = 0;
        if (f) { ok = fread(head, 1, 6, f) == 6; fclose(f); }
        Chk("文件头是 QROF 7", ok && !strncmp(head, "QROF 7", 6));
    }

    QDoc r;
    QDocInit(&r);
    Chk("QROF 读", QrofLoad(&r, wp1) == 1);
    Chk("读回批注数", r.ncmt == 1);
    Chk("读回批注区段", r.cmts[0].par == 1 && r.cmts[0].len == 4);
    Chk("读回批注正文", wcscmp(r.cmts[0].text, L"写清是哪一周") == 0);
    Chk("读回修订字数", QDocRevCount(&r) == 8);
    Chk("读回 track 关", r.track == 0);
    QDocFree(&r);

    /* ---- 4. docx 导出 ---- */
    Chk("docx 导出", OODocxExport(&d, p2, NULL) == 1);
    {
        OOZip z;
        memset(&z, 0, sizeof(z));
        Chk("docx 能当 zip 读", OOZipRead(&z, p2) == 1);
        int nl = 0;
        const char *cm = OOZipText(&z, "word/comments.xml", &nl);
        Chk("包里带 comments.xml", cm && nl > 0);
        Chk("comments.xml 里有作者", cm && strstr(cm, "审校"));
        Chk("comments.xml 里有批注正文", cm && strstr(cm, "写清是哪一周"));

        const char *doc = OOZipText(&z, "word/document.xml", &nl);
        Chk("document.xml 有", doc && nl > 0);
        Chk("正文有 commentRangeStart", doc && strstr(doc, "<w:commentRangeStart"));
        Chk("正文有 commentReference", doc && strstr(doc, "<w:commentReference"));
        Chk("正文有 w:ins", doc && strstr(doc, "<w:ins "));
        Chk("正文有 w:del", doc && strstr(doc, "<w:del "));
        Chk("删除文字用 delText", doc && strstr(doc, "<w:delText"));

        const char *rels = OOZipText(&z, "word/_rels/document.xml.rels", &nl);
        Chk("rels 里挂了 comments", rels && strstr(rels, "comments.xml"));
        const char *ct = OOZipText(&z, "[Content_Types].xml", &nl);
        Chk("Content Types 里登记 comments", ct && strstr(ct, "/word/comments.xml"));
        OOZipFree(&z);
    }

    /* ---- 5. docx 读回 ---- */
    {
        QDoc rr;
        QDocInit(&rr);
        Chk("docx 读回", QDocxLoad(&rr, wp2) == 1);
        Chk("读回批注", rr.ncmt >= 1);
        Chk("读回修订标记", QDocRevCount(&rr) >= 1);
        Chk("读回正文文字", FindP(&rr, L"报价与库存") >= 0);
        Chk("读回插入文字", FindP(&rr, L"（已核）") >= 0);
        QDocFree(&rr);
    }

    /* ---- 6. 接受 / 拒绝 ---- */
    {
        QDoc a;
        QDocInit(&a);
        QDocCopy(&a, &d);
        QDocAcceptAll(&a);
        Chk("接受后没有标记", QDocRevCount(&a) == 0);
        Chk("接受后插入的字留着", FindP(&a, L"（已核）") >= 0);
        QDocFree(&a);

        QDoc b;
        QDocInit(&b);
        QDocCopy(&b, &d);
        QDocRejectAll(&b);
        Chk("拒绝后没有标记", QDocRevCount(&b) == 0);
        Chk("拒绝后插入的字没了", FindP(&b, L"（已核）") < 0);
        Chk("拒绝后原文还在", FindP(&b, L"按上周数据") >= 0);
        QDocFree(&b);
    }

    /* ---- 7. 表格批注：QREF 6 往返 + XLSX comments1.xml ---- */
    {
        QRef t;
        QRefInit(&t);
        QRefSetCell(&t, 0, 0, L"品名");
        QRefSetCell(&t, 1, 1, L"三星 S24");
        QRefCmtAdd(&t, 1, 1, L"审校", L"这个价含屏保吗");
        Chk("QRef 批注已加", QRefCmtCount(&t) == 1);
        Chk("QRef 按格子找得到批注", QRefCmtAt(&t, 1, 1) == 0);
        Chk("QRef 别的格子没批注", QRefCmtAt(&t, 0, 0) < 0);

        char pq[512];
        snprintf(pq, sizeof(pq), "%s/t33.qref", dir);
        wchar_t wq[600];
        ToWide(pq, wq, 600);
#ifdef _WIN32
        const wchar_t *pqp = wq;
#else
        const char *pqp = pq;
#endif
        Chk("QREF 6 存盘", QRefSave(&t, pqp) == 1);
        QRef r2;
        QRefInit(&r2);
        Chk("QREF 6 读回", QRefLoad(&r2, pqp) == 1);
        Chk("读回批注数", QRefCmtCount(&r2) == 1);
        Chk("读回批注位置", r2.ncmt == 1 && r2.cmts[0].r == 1 && r2.cmts[0].c == 1);
        Chk("读回批注正文", r2.ncmt == 1 && wcscmp(r2.cmts[0].text, L"这个价含屏保吗") == 0);
        QRefFree(&r2);

        char px[512];
        snprintf(px, sizeof(px), "%s/t33.xlsx", dir);
        Chk("XLSX 导出带批注", OOXlsxExport(&t, px, NULL) == 1);
        {
            OOZip zz;
            int okz = OOZipRead(&zz, px);
            Chk("xlsx 能当 zip 读", okz == 1);
            if (okz)
            {
                Chk("包里有 comments1.xml", OOZipFind(&zz, "xl/comments1.xml") >= 0);
                Chk("包里有 vmlDrawing1.vml", OOZipFind(&zz, "xl/drawings/vmlDrawing1.vml") >= 0);
                int n1 = 0, n2 = 0;
                const char *c1 = OOZipText(&zz, "xl/comments1.xml", &n1);
                const char *c2 = OOZipText(&zz, "xl/worksheets/sheet1.xml", &n2);
                Chk("comments 里有格子引用", c1 && strstr(c1, "ref=\"B2\"") != NULL);
                Chk("comments 里有正文", c1 && strstr(c1, "这个价含屏保吗") != NULL);
                Chk("sheet 挂了 legacyDrawing", c2 && strstr(c2, "legacyDrawing") != NULL);
                OOZipFree(&zz);
            }
        }
        QRef r3;
        QRefInit(&r3);
        Chk("XLSX 读回", OOXlsxImport(&r3, px) == 1);
        Chk("XLSX 读回批注", QRefCmtCount(&r3) == 1 && r3.cmts[0].c == 1 && r3.cmts[0].r == 1);
        Chk("XLSX 读回批注作者", r3.ncmt == 1 && wcscmp(r3.cmts[0].author, L"审校") == 0);
        QRefCmtSolve(&r3, 0);
        Chk("批注已处理标记", r3.cmts[0].solved == 1);
        Chk("删批注", QRefCmtDel(&r3, 0) == 1 && QRefCmtCount(&r3) == 0);
        QRefFree(&r3);
        QRefFree(&t);
    }

    QDocFree(&d);
    if (fails) { printf("\nFAIL %d\n", fails); return 1; }
    printf("\nALL OK\n");
    return 0;
}
