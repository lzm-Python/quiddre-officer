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
#include "../src/odf.h"
#include "../src/xls.h"
#include "../src/xlsw.h"
#include "../src/xlsb.h"
#include "../src/xlsbw.h"
#include "../src/oldbin.h"
#include "../src/cfb.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#ifdef _WIN32
typedef wchar_t WPATH;
#else
typedef char WPATH;
#endif

/* 4.6：数 styles.bin 里 cellXfs 那一组的 XF 条数（BIFF12 记录头是变长的） */
static int XfInCellXfs46(const unsigned char *b, int n)
{
    int i = 0, in = 0, cnt = 0;
    while (i < n)
    {
        int t = b[i++];
        if (t & 0x80)
        {
            if (i >= n) break;
            t = (t & 0x7F) | ((b[i] & 0x7F) << 7);
            i++;
        }
        int len = 0, sh = 0;
        while (i < n)
        {
            unsigned x = b[i++];
            len |= (int)((x & 0x7F) << sh);
            sh += 7;
            if (!(x & 0x80)) break;
        }
        if (len < 0 || i + len > n) break;
        if (t == 617) in = 1;
        else if (t == 618) in = 0;
        else if (t == 47 && in) cnt++;
        i += len;
    }
    return cnt;
}

/* 4.8：从 sheet1.bin 取前两条 BrtColInfo（记录号 60，18 字节）的列号与 coldx */
static int ColInfo48(const unsigned char *b, int n, int *c0, int *d0, int *c1, int *d1)
{
    int i = 0, cnt = 0;
    *c0 = *c1 = *d0 = *d1 = -1;
    while (i < n)
    {
        int t = b[i++];
        if (t & 0x80)
        {
            if (i >= n) break;
            t = (t & 0x7F) | ((b[i] & 0x7F) << 7);
            i++;
        }
        int len = 0, sh = 0;
        while (i < n)
        {
            unsigned x = b[i++];
            len |= (int)((x & 0x7F) << sh);
            sh += 7;
            if (!(x & 0x80)) break;
        }
        if (len < 0 || i + len > n) break;
        if (t == 60 && len >= 18)
        {
            unsigned cc = (unsigned)b[i] | ((unsigned)b[i + 1] << 8) | ((unsigned)b[i + 2] << 16) | ((unsigned)b[i + 3] << 24);
            unsigned dd = (unsigned)b[i + 8] | ((unsigned)b[i + 9] << 8) | ((unsigned)b[i + 10] << 16) | ((unsigned)b[i + 11] << 24);
            if (cnt == 0) { *c0 = (int)cc; *d0 = (int)dd; }
            else if (cnt == 1) { *c1 = (int)cc; *d1 = (int)dd; }
            cnt++;
        }
        i += len;
    }
    return cnt;
}

static int fails = 0;

/* 4.6：UTF-8 路径 → XLSB_PATH 要的类型（Windows 宽字符 / Linux 窄字符） */
static int PathOf(const char *p8, WPATH *out, int cap)
{
#ifdef _WIN32
    return MultiByteToWideChar(CP_UTF8, 0, p8, -1, out, cap) > 0;
#else
    if (!p8 || (int)strlen(p8) >= cap) return 0;
    strcpy(out, p8);
    return 1;
#endif
}

static void Chk(const char *name, int ok)
{
    if (ok) printf("  ok   %s\n", name);
    else { printf("  FAIL %s\n", name); fails++; }
}

static int CountSub(const char *s, const char *pat)
{
    int n = 0;
    const char *p = s;
    while ((p = strstr(p, pat)) != NULL) { n++; p += strlen(pat); }
    return n;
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

    /* ---- 7. 表格批注：QREF / XLSX 往返 ---- */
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
        Chk("QREF 存盘", QRefSave(&t, pqp) == 1);
        QRef r2;
        QRefInit(&r2);
        Chk("QREF 读回", QRefLoad(&r2, pqp) == 1);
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

    /* ---- 8. 3.3：一格多条批注 / 长正文 / 表格修订 / 多表 xlsx ---- */
    {
        QRef t;
        QRefInit(&t);
        QRefSetCell(&t, 0, 0, L"品名");
        QRefCmtAdd(&t, 0, 1, L"我", L"第一条");
        QRefCmtAdd(&t, 0, 1, L"店长", L"第二条");
        Chk("一格挂两条批注", QRefCmtCount(&t) == 2);
        Chk("这一格计数两条", QRefCmtCountAt(&t, 0, 1) == 2);
        Chk("按序号取下标", QRefCmtIdxAt(&t, 0, 1, 0) == 0 && QRefCmtIdxAt(&t, 0, 1, 1) == 1);
        Chk("越界取第三条给 -1", QRefCmtIdxAt(&t, 0, 1, 2) == -1);
        {
            QRef td;
            QRefInit(&td);
            QRefCmtAdd(&td, 0, 1, L"我", L"甲");
            QRefCmtAdd(&td, 0, 1, L"店长", L"乙");
            Chk("删这一格最后一条", QRefCmtDelLast(&td, 0, 1) == 1 && QRefCmtCount(&td) == 1);
            Chk("再删到空", QRefCmtDelLast(&td, 0, 1) == 1 && QRefCmtCount(&td) == 0);
            Chk("空后再删返回 0", QRefCmtDelLast(&td, 0, 1) == 0);
            QRefFree(&td);
        }

        wchar_t longT[400];
        for (int k = 0; k < 300; k++) longT[k] = (wchar_t)(L'甲' + (k % 5));
        longT[300] = 0;
        QRefCmtAdd(&t, 1, 2, L"店长", longT);
        Chk("300 字批注存进来了", QRefCmtCount(&t) == 3 && QRefCmtRef(&t, 2) &&
            wcslen(QRefCmtRef(&t, 2)->text) == 300);

        QRefSetTrack(&t, 1);
        QRefRevMark(&t, 1, 1, 1);
        QRefSetCell(&t, 1, 1, L"新增格");
        QRefRevMark(&t, 2, 1, 2);
        QRefSetCell(&t, 2, 1, L"待删格");
        Chk("修订开关记到", QRefTrack(&t) == 1);
        Chk("两个格子带标记", QRefRevCount(&t) == 2);
        Chk("标记类型读得对", QRefCellRev(&t, 1, 1) == 1 && QRefCellRev(&t, 2, 1) == 2);

        char pq2[512];
        snprintf(pq2, sizeof(pq2), "%s/t33b.qref", dir);
        wchar_t wq2[600];
        ToWide(pq2, wq2, 600);
#ifdef _WIN32
        const wchar_t *pqp2 = wq2;
#else
        const char *pqp2 = pq2;
#endif
        Chk("QREF 7 存", QRefSave(&t, pqp2) == 1);
        {
            FILE *f = fopen(pq2, "rb");
            char hd[8] = "";
            int ok2 = 0;
            if (f) { ok2 = fread(hd, 1, 6, f) == 6; fclose(f); }
            Chk("文件头是 QREF 7", ok2 && !strncmp(hd, "QREF 7", 6));
        }
        QRef l1;
        QRefInit(&l1);
        Chk("QREF 7 读", QRefLoad(&l1, pqp2) == 1);
        Chk("读回多条批注", QRefCmtCount(&l1) == 3 && QRefCmtCountAt(&l1, 0, 1) == 2);
        Chk("读回 300 字长批注", l1.ncmt == 3 && QRefCmtRef(&l1, 2) &&
            wcslen(QRefCmtRef(&l1, 2)->text) == 300);
        Chk("读回修订开关", QRefTrack(&l1) == 1);
        Chk("读回两个修订标记", QRefRevCount(&l1) == 2 &&
            QRefCellRev(&l1, 1, 1) == 1 && QRefCellRev(&l1, 2, 1) == 2);
        Chk("接受全部处理两格", QRefRevAcceptAll(&l1) == 2);
        Chk("接受后删除格清空、新增格保留", QRefCellLen(&l1, 2, 1) == 0 &&
            QRefCellLen(&l1, 1, 1) > 0 && QRefRevCount(&l1) == 0);
        QRefFree(&l1);

        QRef l2;
        QRefInit(&l2);
        Chk("再读一遍给拒绝", QRefLoad(&l2, pqp2) == 1);
        Chk("拒绝全部处理两格", QRefRevRejectAll(&l2) == 2);
        Chk("拒绝后新增格清空、删除格复原", QRefCellLen(&l2, 1, 1) == 0 &&
            wcscmp(QRefCell(&l2, 2, 1), L"待删格") == 0 && QRefRevCount(&l2) == 0);
        QRefFree(&l2);

        /* 多工作表：每张表各带批注，导出后各有 commentsN.xml */
        QRefCmtAdd(&t, 0, 1, L"店长", L"另一条并列批注");
        QRefSheetAdd(&t, L"第二表");
        QRefSetCell(&t, 0, 0, L"分店");
        QRefCmtAdd(&t, 0, 0, L"店长", L"第二表的批注");
        char px2[512];
        snprintf(px2, sizeof(px2), "%s/t33b.xlsx", dir);
        Chk("多表 XLSX 导出", OOXlsxExport(&t, px2, NULL) == 1);
        {
            OOZip zz;
            int okz = OOZipRead(&zz, px2);
            Chk("xlsx 能当 zip 读", okz == 1);
            if (okz)
            {
                int n = 0;
                const char *wbx = OOZipText(&zz, "xl/workbook.xml", &n);
                Chk("workbook 列了两张表", wbx && strstr(wbx, "第二表") && strstr(wbx, "r:id=\"rId2\""));
                Chk("包里有 sheet2.xml", OOZipFind(&zz, "xl/worksheets/sheet2.xml") >= 0);
                Chk("包里有 comments2.xml", OOZipFind(&zz, "xl/comments2.xml") >= 0);
                const char *c1 = OOZipText(&zz, "xl/comments1.xml", &n);
                const char *c2 = OOZipText(&zz, "xl/comments2.xml", &n);
                Chk("第一表批注合并在同一格", c1 && CountSub(c1, "ref=\"B1\"") == 1 &&
                    strstr(c1, "第一条") && strstr(c1, "另一条并列批注"));
                Chk("第二表批注在自己那份里", c2 && strstr(c2, "第二表的批注") != NULL);
                OOZipFree(&zz);
            }
        }

        /* 3.4：同一包读回 —— 两张表、第二表内容与批注、第一表的修订与开关都要回来 */
        {
            QRef rd;
            Chk("xlsx 多表读回", OOXlsxImport(&rd, px2) == 1);
            Chk("读回两张表", QRefSheetCount(&rd) == 2);
            Chk("第二张表名带回来", wcscmp(QRefSheetName(&rd, 1), L"第二表") == 0);
            Chk("第一张表是当前表", QRefSheetCur(&rd) == 0);
            Chk("修订开关带回来", QRefTrack(&rd) == 1);
            Chk("修订格数带回来", QRefRevCount(&rd) == 2);
            Chk("新增格还原", QRefCellRev(&rd, 1, 1) == 1);
            Chk("删除格还原", QRefCellRev(&rd, 2, 1) == 2 && QRefCellLen(&rd, 2, 1) > 0);
            Chk("切到第二表内容还在", QRefSheetSelect(&rd, 1) == 1 &&
                wcscmp(QRefCell(&rd, 0, 0), L"分店") == 0);
            Chk("第二表批注带回来", QRefCmtCountAt(&rd, 0, 0) == 1);
            QRefFree(&rd);
        }
        /* 3.5：隐藏账本表 _qrev —— 一格两条批注 + 修订，Excel 抠掉私有 extLst 也能活 */
        {
            QRef g;
            QRefInit(&g);
            QRefSheetRename(&g, 0, L"主表");
            for (int r = 0; r < 5; r++)
                for (int c = 0; c < 3; c++) { wchar_t bb[24]; swprintf(bb, 24, L"%d-%d", r, c); QRefSetCell(&g, r, c, bb); }
            QRefCmtAdd(&g, 1, 2, L"李工", L"第一名");
            QRefCmtAdd(&g, 1, 2, L"王工", L"第二名同一格");
            QRefSetTrack(&g, 1);
            QRefRevMark(&g, 2, 2, 1);

            char px3[512];
            snprintf(px3, sizeof(px3), "%s/t35.xlsx", dir);
            Chk("账本 XLSX 导出", OOXlsxExport(&g, px3, NULL) == 1);
            OOZip zg;
            int okz = OOZipRead(&zg, px3);
            Chk("账本包能读", okz == 1);
            if (okz)
            {
                int n = 0;
                const char *wbx = OOZipText(&zg, "xl/workbook.xml", &n);
                Chk("workbook 带 _qrev", wbx && strstr(wbx, "_qrev") != NULL);
                Chk("_qrev 是 veryHidden", wbx && strstr(wbx, "veryHidden") != NULL);
                Chk("账本部件存在", OOZipFind(&zg, "xl/worksheets/sheet2.xml") >= 0);
                const char *lg = OOZipText(&zg, "xl/worksheets/sheet2.xml", &n);
                Chk("账本记了批注明细", lg && CountSub(lg, ">C</t>") == 2);
                Chk("账本记了修订行", lg && CountSub(lg, ">R</t>") == 1);
                Chk("账本记了开关行", lg && CountSub(lg, ">T</t>") == 1);

                /* 抠掉私有 extLst，模拟 Excel/WPS 另存 */
                for (int i = 0; i < zg.n; i++)
                {
                    if (!strstr(zg.e[i].name, "worksheets/sheet1.xml")) continue;
                    char *b = (char *)zg.e[i].data;
                    int len = zg.e[i].len, cut = 0;
                    for (int k = 0; k + 8 <= len; k++)
                        if (!memcmp(b + k, "<extLst>", 8)) { cut = k; break; }
                    if (cut > 0)
                    {
                        char *nb = malloc((size_t)cut + 16);
                        memcpy(nb, b, (size_t)cut);
                        memcpy(nb + cut, "</worksheet>", 12);
                        OOZipSet(&zg, zg.e[i].name, (unsigned char *)nb, cut + 12);
                        free(nb);
                        Chk("私有 extLst 已抠掉", 1);
                    }
                }
                char px4[512];
                snprintf(px4, sizeof(px4), "%s/t35b.xlsx", dir);
                Chk("另存写盘", OOZipWrite(&zg, px4) == 1);
                OOZipFree(&zg);

                QRef rg;
                Chk("另存后读回", OOXlsxImport(&rg, px4) == 1);
                Chk("账本不占表位", QRefSheetCount(&rg) == 1);
                Chk("表名照旧", wcscmp(QRefSheetName(&rg, 0), L"主表") == 0);
                Chk("修订开关靠账本活下来", QRefTrack(&rg) == 1);
                Chk("新增标记靠账本活下来", QRefCellRev(&rg, 2, 2) == 1);
                Chk("一格两条批注靠账本活下来", QRefCmtCountAt(&rg, 1, 2) == 2);
                Chk("第二条作者与正文分开还原",
                    QRefCmtCountAt(&rg, 1, 2) == 2 &&
                    wcscmp(QRefCmtRef(&rg, QRefCmtIdxAt(&rg, 1, 2, 1))->author, L"王工") == 0 &&
                    wcscmp(QRefCmtRef(&rg, QRefCmtIdxAt(&rg, 1, 2, 1))->text, L"第二名同一格") == 0);
                QRefFree(&rg);
            }
            QRefFree(&g);
        }
        QRefFree(&t);
    }


        /* 3.6：ODS 也得能带多表 / 批注 / 修订 —— 以前 .ods 是一次性全丢 */
        {
            QRef g;
            QRefInit(&g);
            QRefSheetRename(&g, 0, L"主表");
            for (int r = 0; r < 5; r++)
                for (int c = 0; c < 3; c++) { wchar_t bb[24]; swprintf(bb, 24, L"%d-%d", r, c); QRefSetCell(&g, r, c, bb); }
            QRefSetCell(&g, 1, 0, L"1-3");
            QRefCmtAdd(&g, 1, 2, L"李工", L"第一名");
            QRefCmtAdd(&g, 1, 2, L"王工", L"第二名同一格");
            QRefSetTrack(&g, 1);
            QRefRevMark(&g, 2, 2, 1);
            QRefRevMark(&g, 3, 1, 2);
            QRefSheetAdd(&g, L"第二表");
            QRefSetCell(&g, 0, 0, L"分店");
            QRefSetCell(&g, 1, 0, L"南山");
            QRefCmtAdd(&g, 0, 0, L"店长", L"第二表的批注");
            QRefSheetSelect(&g, 0);

            char px6[512];
            snprintf(px6, sizeof(px6), "%s/t36.ods", dir);
            wchar_t wp6[512];
            mbstowcs(wp6, px6, 512);
            Chk("3.6 ODS 导出", OdsSave(&g, wp6) == 1);

            OOZip z6;
            int ok6 = OOZipRead(&z6, px6);
            Chk("3.6 ODS 包能读", ok6 == 1);
            if (ok6)
            {
                int n = 0;
                const char *cx = OOZipText(&z6, "content.xml", &n);
                Chk("3.6 两张用户表都写出去了", cx && strstr(cx, "table:name=\"主表\"") && strstr(cx, "table:name=\"第二表\""));
                Chk("3.6 账本表 _qrev 存在", cx && strstr(cx, "table:name=\"_qrev\""));
                Chk("3.6 账本是折叠+不打印的", cx && strstr(cx, "table:visibility=\"collapse\"") && strstr(cx, "table:print=\"false\""));
                Chk("3.6 账本表走 table:display=false（LibreOffice 认这个）",
                    cx && strstr(cx, "style:name=\"qrLed\"") && strstr(cx, "table:display=\"false\""));
                Chk("3.6 批注写成 office:annotation",
                    cx && strstr(cx, "<office:annotation>") && strstr(cx, "第二名同一格"));
                Chk("3.6 批注作者取这一格的第一条", cx && strstr(cx, "<dc:creator>李工</dc:creator>"));
                Chk("3.6 第二格的作者单独落在账本里", cx && strstr(cx, ">王工</text:p>"));
                Chk("3.6 修订底色样式在", cx && strstr(cx, "style:name=\"qrNew\"") && strstr(cx, "style:name=\"qrDel\""));
                Chk("3.6 数字样子的文本没被当数写坏", cx && strstr(cx, "<text:p>1-3</text:p>"));
                Chk("3.6 账本记了批注明细", cx && CountSub(cx, ">C</text:p>") >= 3);
                Chk("3.6 账本记了修订行", cx && CountSub(cx, ">R</text:p>") >= 2);
                Chk("3.6 只写有内容的范围（没有 24 行空白）", cx && CountSub(cx, "<table:table-row>") < 40);
                OOZipFree(&z6);
            }

            QRef r6;
            QRefInit(&r6);
            Chk("3.6 ODS 读回", OdsLoad(&r6, wp6) == 1);
            Chk("3.6 读回两张表", QRefSheetCount(&r6) == 2);
            Chk("3.6 第一张表名带回来", wcscmp(QRefSheetName(&r6, 0), L"主表") == 0);
            Chk("3.6 第二张表名带回来", wcscmp(QRefSheetName(&r6, 1), L"第二表") == 0);
            Chk("3.6 一格两条批注带回来", QRefCmtCountAt(&r6, 1, 2) == 2);
            Chk("3.6 第二条作者正文分开还原",
                QRefCmtCountAt(&r6, 1, 2) == 2 &&
                wcscmp(QRefCmtRef(&r6, QRefCmtIdxAt(&r6, 1, 2, 1))->author, L"王工") == 0 &&
                wcscmp(QRefCmtRef(&r6, QRefCmtIdxAt(&r6, 1, 2, 1))->text, L"第二名同一格") == 0);
            Chk("3.6 修订开关带回来", QRefTrack(&r6) == 1);
            Chk("3.6 新增格还原", QRefCellRev(&r6, 2, 2) == 1);
            Chk("3.6 删除格还原", QRefCellRev(&r6, 3, 1) == 2);
            Chk("3.6 切到第二表内容还在", QRefSheetSelect(&r6, 1) == 1 &&
                wcscmp(QRefCell(&r6, 0, 0), L"分店") == 0);
            Chk("3.6 第二表批注带回来", QRefCmtCountAt(&r6, 0, 0) == 1);
            QRefFree(&r6);
            QRefFree(&g);
        }

        /* 3.7：.fods（flat ODS，整份 XML 一个文件）也要有同一套多表 / 批注 / 账本 */
        {
            QRef g;
            QRefInit(&g);
            QRefSheetRename(&g, 0, L"主表");
            for (int r = 0; r < 4; r++)
                for (int c = 0; c < 3; c++) { wchar_t bb[24]; swprintf(bb, 24, L"%d-%d", r, c); QRefSetCell(&g, r, c, bb); }
            QRefCmtAdd(&g, 1, 2, L"李工", L"第一条");
            QRefCmtAdd(&g, 1, 2, L"王工", L"第二条同一格");
            QRefSetTrack(&g, 1);
            QRefRevMark(&g, 2, 2, 1);
            QRefRevMark(&g, 3, 1, 2);
            QRefSheetAdd(&g, L"第二表");
            QRefSetCell(&g, 0, 0, L"分店");
            QRefCmtAdd(&g, 0, 0, L"店长", L"第二表批注");
            QRefSheetSelect(&g, 0);

            char pf[512];
            snprintf(pf, sizeof(pf), "%s/t37.fods", dir);
            wchar_t wpf[512];
            mbstowcs(wpf, pf, 512);
            Chk("3.7 fods 导出", OdsSaveFlat(&g, wpf) == 1);

            long fn = 0;
            char *fx = NULL;
            {
                FILE *fp = fopen(pf, "rb");
                Chk("3.7 fods 文件能打开", fp != NULL);
                if (fp) { fseek(fp, 0, SEEK_END); fn = ftell(fp); fseek(fp, 0, SEEK_SET); fx = (char *)malloc((size_t)fn + 1); fread(fx, 1, (size_t)fn, fp); fx[fn] = 0; fclose(fp); }
            }
            Chk("3.7 fods 是一个纯 XML（不是 zip）", fx && !strncmp(fx, "<?xml", 5));
            Chk("3.7 fods 两根表都在", fx && strstr(fx, "table:name=\"主表\"") && strstr(fx, "table:name=\"第二表\""));
            Chk("3.7 fods 带账本表", fx && strstr(fx, "table:name=\"_qrev\""));
            Chk("3.7 fods 账本仍是隐藏表", fx && strstr(fx, "table:display=\"false\""));
            Chk("3.7 fods 批注写成 annotation", fx && strstr(fx, "<office:annotation>") && strstr(fx, "第二条同一格"));
            Chk("3.7 fods 修订底色在", fx && strstr(fx, "qrNew") && strstr(fx, "qrDel"));

            QRef r7;
            QRefInit(&r7);
            Chk("3.7 fods 读回", fx && OdsLoadBody(&r7, fx, (int)fn) == 1);
            Chk("3.7 fods 读回两张表", QRefSheetCount(&r7) == 2);
            Chk("3.7 fods 读回主表名", wcscmp(QRefSheetName(&r7, 0), L"主表") == 0);
            Chk("3.7 fods 读回一格两条批注", QRefCmtCountAt(&r7, 1, 2) == 2);
            Chk("3.7 fods 读回开关", QRefTrack(&r7) == 1);
            Chk("3.7 fods 读回新增 / 删除", QRefCellRev(&r7, 2, 2) == 1 && QRefCellRev(&r7, 3, 1) == 2);
            Chk("3.7 fods 读回第二表", QRefSheetSelect(&r7, 1) == 1 && wcscmp(QRefCell(&r7, 0, 0), L"分店") == 0);
            Chk("3.7 读入后不再是「未保存」", r7.dirty == 0);
            QRefFree(&r7);
            free(fx);
            QRefFree(&g);
        }

        /* 3.7：打开 ods / xlsx 之后不该顶着「未保存」 */
        {
            QRef g;
            QRefInit(&g);
            QRefSetCell(&g, 0, 0, L"x");
            char pd[512];
            snprintf(pd, sizeof(pd), "%s/t37d.ods", dir);
            wchar_t wpd[512];
            mbstowcs(wpd, pd, 512);
            OdsSave(&g, wpd);
            QRef r;
            QRefInit(&r);
            Chk("3.7 ods 读入成功", OdsLoad(&r, wpd) == 1);
            Chk("3.7 ods 读入后 dirty 归零", r.dirty == 0);
            QRefFree(&r);
            QRefFree(&g);
        }

        /* 3.6 回归：LibreOffice / Excel 会把连续同样的空格写成 number-columns-repeated，
           以前只认开标签里的重复数，关标签路径读成 1，后面所有列整体左移 */
        {
            const char *xml =
                "<office:body><office:spreadsheet>"
                "<table:table table:name=\"A\"><table:table-column table:number-columns-repeated=\"4\"/>"
                "<table:table-row>"
                "<table:table-cell office:value-type=\"string\"><text:p>甲</text:p></table:table-cell>"
                "<table:table-cell table:number-columns-repeated=\"2\" office:value-type=\"float\" office:value=\"4\">"
                "<text:p>4</text:p></table:table-cell>"
                "<table:table-cell office:value-type=\"string\"><text:p>丁</text:p></table:table-cell>"
                "</table:table-row>"
                "<table:table-row table:number-rows-repeated=\"3\">"
                "<table:table-cell office:value-type=\"string\"><text:p>空行</text:p></table:table-cell>"
                "</table:table-row>"
                "<table:table-row>"
                "<table:table-cell office:value-type=\"string\"><text:p>尾</text:p></table:table-cell>"
                "</table:table-row>"
                "</table:table>"
                "</office:spreadsheet></office:body>";
            QRef rp;
            QRefInit(&rp);
            Chk("3.6 重复列 / 重复行样例能读", OdsLoadBody(&rp, xml, (int)strlen(xml)) == 1);
            Chk("3.6 重复列占位正确（丁落在第 4 列）", wcscmp(QRefCell(&rp, 0, 3), L"丁") == 0);
            Chk("3.6 重复行占位正确（尾行落在第 5 行）", wcscmp(QRefCell(&rp, 4, 0), L"尾") == 0);
            QRefFree(&rp);
        }

        /* 3.8：批注作者空着要有兜底；也不能把 Excel 共享工作簿的痕迹带回来 */
        {
            QRef g;
            QRefInit(&g);
            QRefSetCell(&g, 0, 0, L"货");
            QRefCmtAdd(&g, 0, 0, L"", L"没写作者的一条");

            char pf[512];
            snprintf(pf, sizeof(pf), "%s/t38noau.ods", dir);
            wchar_t wpf[512];
            mbstowcs(wpf, pf, 512);
            Chk("3.8 空作者 ods 导出", OdsSave(&g, wpf) == 1);

            OOZip zo;
            memset(&zo, 0, sizeof(zo));
            Chk("3.8 ods 包能读回", OOZipRead(&zo, pf) == 1);
            int cl2 = 0;
            const char *fx = OOZipText(&zo, "content.xml", &cl2);
            Chk("3.8 空作者写成「未署名」", fx && strstr(fx, "未署名") != NULL);
            Chk("3.8 不写空 creator", fx && strstr(fx, "<dc:creator></dc:creator>") == NULL);

            QRef r;
            QRefInit(&r);
            Chk("3.8 ods 带着空作者也能读回", fx && OdsLoadBody(&r, fx, cl2) == 1);
            Chk("3.8 读回作者还是「未署名」",
                QRefCmtCountAt(&r, 0, 0) == 1 &&
                wcscmp(QRefCmtRef(&r, QRefCmtIdxAt(&r, 0, 0, 0))->author, L"未署名") == 0);
            QRefFree(&r);
            OOZipFree(&zo);

            char px[512];
            snprintf(px, sizeof(px), "%s/t38noau.xlsx", dir);
            Chk("3.8 空作者 xlsx 导出", OOXlsxExport(&g, px, NULL) == 1);
            OOZip z;
            memset(&z, 0, sizeof(z));
            if (OOZipRead(&z, px))
            {
                int cl = 0, wl = 0, hasrev = 0;
                const char *cx = OOZipText(&z, "xl/comments1.xml", &cl);
                const char *wx = OOZipText(&z, "xl/workbook.xml", &wl);
                for (int i = 0; i < z.n; i++)
                    if (z.e[i].name && !strncmp(z.e[i].name, "xl/revisions/", 13)) hasrev = 1;
                Chk("3.8 xlsx 空作者也写「未署名」", cx && strstr(cx, "<author>未署名</author>") != NULL);
                Chk("3.8 写出的 xlsx 不带 fileSharing", wx && !OOXlsxSharedIn(wx, wl));
                Chk("3.8 写出的 xlsx 不带 xl/revisions", hasrev == 0);
                OOZipFree(&z);
            }
            else Chk("3.8 xlsx 能读回", 0);

            const char *yes = "<workbook><fileSharing readOnlyRecommended=\"1\"/></workbook>";
            const char *no = "<workbook><sheets><sheet name=\"a\" sheetId=\"1\"/></sheets></workbook>";
            Chk("3.8 认得出 fileSharing", OOXlsxSharedIn(yes, (int)strlen(yes)) == 1);
            Chk("3.8 普通工作簿不算共享", OOXlsxSharedIn(no, (int)strlen(no)) == 0);
            Chk("3.8 空正文不算共享", OOXlsxSharedIn("", 0) == 0);
            QRefFree(&g);
        }

    /* ---- 3.9：.xls（BIFF8）里的批注读得出来 ---- */
    {
        /* 三段字节是从真 .xls 里 dump 出来的：TXO 头 / 正文 CONTINUE / NOTE */
        static const unsigned char txo[18] =
            { 0x12,0x00, 0x00,0x00, 0,0,0,0,0,0, 0x07,0x00, 0x10,0x00, 0,0,0,0 };
        static const unsigned char cont[15] =
            { 0x01, 0xa1,0x6c, 0x99,0x51, 0x5c,0x4f, 0x05,0x80, 0x84,0x76, 0x00,0x4e, 0x61,0x67 };
        static const unsigned char note[18] =
            { 0x00,0x00, 0x00,0x00, 0x00,0x00, 0x01,0x00, 0x03,0x00, 0x01, 0x2a,0x67, 0x72,0x7f, 0x0d,0x54, 0x00 };
        wchar_t au[40], tx[32];
        int r = -1, c = -1, got = 0;

        Chk("3.9 TXO 读得出字符数 7", XlsTxoCch(txo, 18) == 7);
        got = XlsTxoChunk(cont, 15, tx, 31);
        tx[got > 0 ? got : 0] = 0;
        Chk("3.9 CONTINUE 正文读得出「没写作者的一条」",
            got == 7 && wcscmp(tx, L"没写作者的一条") == 0);
        got = XlsNoteInfo(note, 18, &r, &c, au, 40);
        Chk("3.9 NOTE 给得出格子 (0,0)", got == 3 && r == 0 && c == 0);
        Chk("3.9 NOTE 给得出作者「未署名」", wcscmp(au, L"未署名") == 0);
        Chk("3.9 空记录不崩", XlsTxoCch(NULL, 0) == 0 && XlsTxoChunk(cont, 0, tx, 31) == 0);
        Chk("3.9 短记录当没批注", XlsNoteInfo(note, 6, &r, &c, au, 40) == -1);

        /* 端到端：造一份最小 BIFF8 工作簿，两个批注落在同一格 */
        unsigned char wb[512];
        int len = 0, offBs = 0, sheetOff = 0, p = 0;
        #define PUT16(v) do { wb[len++] = (unsigned char)((v) & 0xFF); wb[len++] = (unsigned char)(((v) >> 8) & 0xFF); } while (0)
        #define REC(tag, n) do { PUT16(tag); PUT16(n); } while (0)
        memset(wb, 0, sizeof(wb));
        REC(0x0809, 16); { unsigned char *d = wb + len; d[0] = 0x00; d[1] = 0x06; len += 16; }
        offBs = len;
        REC(0x0085, 8 + 2);      /* 名字「S1」压缩串 */
        { unsigned char *d = wb + len; d[4] = 0; d[5] = 0; d[6] = 1; d[7] = 0; d[8] = 'S'; d[9] = '1'; len += 10; }
        REC(0x000A, 0);
        sheetOff = len;
        wb[offBs + 4] = (unsigned char)(sheetOff & 0xFF);
        wb[offBs + 5] = (unsigned char)((sheetOff >> 8) & 0xFF);
        wb[offBs + 6] = (unsigned char)((sheetOff >> 16) & 0xFF);
        wb[offBs + 7] = (unsigned char)((sheetOff >> 24) & 0xFF);

        REC(0x0809, 16); { unsigned char *d = wb + len; d[0] = 0x00; d[1] = 0x06; len += 16; }
        /* 格子里放个数，占住 (0,1) */
        REC(0x0203, 14);
        { unsigned char *d = wb + len; d[0] = 0; d[1] = 0; d[2] = 1; d[3] = 0; len += 14; }
        /* 第一条批注：(1,2)「没写作者的一条」，NOTE 里 cch=0（没写人） */
        static const unsigned char note12[12] = { 1,0, 2,0, 0,0, 1,0, 0,0, 0x01, 0x00 };
        static const unsigned char txo3[18] =
            { 0x12,0x00, 0,0, 0,0,0,0,0,0, 0x03,0x00, 0x00,0x00, 0,0,0,0 };
        static const unsigned char cont3[7] = { 0x01, 0x2c,0x7b, 0x8c,0x4e, 0x61,0x67 };  /* 第二条 */
        static const unsigned char noteAu[18] =
            { 1,0, 2,0, 0,0, 1,0, 0x03,0x00, 0x01, 0x2a,0x67, 0x72,0x7f, 0x0d,0x54, 0x00 };

        REC(0x005D, 4); len += 4;
        REC(0x01B6, 18); memcpy(wb + len, txo, 18); len += 18;
        REC(0x003C, 15); memcpy(wb + len, cont, 15); len += 15;
        REC(0x003C, 2); len += 2;                    /* 这条 CONTINUE 是 run 数据，解码时不用 */
        REC(0x001C, 12); memcpy(wb + len, note12, 12); len += 12;
        /* 第二条批注：同一格 (1,2)，正文「第二条」，人写「未署名」 */
        REC(0x005D, 4); len += 4;
        REC(0x01B6, 18); memcpy(wb + len, txo3, 18); len += 18;
        REC(0x003C, 7); memcpy(wb + len, cont3, 7); len += 7;
        REC(0x003C, 2); len += 2;
        REC(0x001C, 18); memcpy(wb + len, noteAu, 18); len += 18;
        REC(0x000A, 0);
        #undef PUT16

        QRef xr;
        QRefInit(&xr);
        Chk("3.9 造出来的 BIFF8 能读", XlsLoad(&xr, wb, len) == 1);
        Chk("3.9 批注落到了 (1,2)", QRefCmtCountAt(&xr, 1, 2) == 2);
        Chk("3.9 一格两条批注也留得住", QRefCmtCountAt(&xr, 1, 2) == 2);
        Chk("3.9 读回的正文是「没写作者的一条」",
            QRefCmtCountAt(&xr, 1, 2) == 2 &&
            wcscmp(QRefCmtRef(&xr, QRefCmtIdxAt(&xr, 1, 2, 0))->text, L"没写作者的一条") == 0);
        Chk("3.9 读回空作者兜成「未署名」",
            QRefCmtCountAt(&xr, 1, 2) == 2 &&
            wcscmp(QRefCmtRef(&xr, QRefCmtIdxAt(&xr, 1, 2, 0))->author, L"未署名") == 0);
        Chk("3.9 第二条正文是「第二条」",
            QRefCmtCountAt(&xr, 1, 2) == 2 &&
            wcscmp(QRefCmtRef(&xr, QRefCmtIdxAt(&xr, 1, 2, 1))->text, L"第二条") == 0);
        Chk("3.9 打开 .xls 后不再顶着未保存", xr.dirty == 0);
        QRefFree(&xr);
    }

    /* ---- 4.0：Excel 365 线程批注（threadedComments + persons） ---- */
    {
        char p0[512], p1[512], p2[512];
        snprintf(p0, sizeof(p0), "%s/t40a.xlsx", dir);
        snprintf(p1, sizeof(p1), "%s/t40b.xlsx", dir);
        snprintf(p2, sizeof(p2), "%s/t40c.xlsx", dir);

        QRef base;
        QRefInit(&base);
        QRefCmtAdd(&base, 0, 0, L"某人", L"普通批注");
        Chk("4.0 先导出一份带普通批注的 xlsx", OOXlsxExport(&base, p0, NULL) == 1);
        QRefFree(&base);

        static const char *THX =
            "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
            "<ThreadedComments xmlns=\"http://schemas.microsoft.com/office/spreadsheetml/2018/threadedcomments\">"
            "<threadedComment ref=\"A1\" dT=\"2026-12-31T10:00:00\" personId=\"{11111111-1111-1111-1111-111111111111}\" "
            "id=\"{a0000000-0000-0000-0000-000000000001}\"><text>线程批注正文</text></threadedComment>"
            "<threadedComment ref=\"A1\" dT=\"2026-12-31T10:05:00\" personId=\"{22222222-2222-2222-2222-222222222222}\" "
            "id=\"{a0000000-0000-0000-0000-000000000002}\" parentId=\"{a0000000-0000-0000-0000-000000000001}\">"
            "<text>回复正文</text></threadedComment>"
            "<threadedComment ref=\"B2\" dT=\"2026-12-31T10:07:00\" personId=\"{33333333-3333-3333-3333-333333333333}\" "
            "id=\"{a0000000-0000-0000-0000-000000000003}\"><text><r><t>带片段的</t></r><r><t>正文</t></r></text></threadedComment>"
            "</ThreadedComments>";
        static const char *PRS =
            "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
            "<persons xmlns=\"http://schemas.microsoft.com/office/spreadsheetml/2018/threadedcomments\">"
            "<person displayName=\"张三\" id=\"{11111111-1111-1111-1111-111111111111}\" userId=\"zs@example.com\" providerId=\"None\"/>"
            "<person displayName=\"李四\" id=\"{22222222-2222-2222-2222-222222222222}\" userId=\"ls@example.com\" providerId=\"None\"/>"
            "</persons>";

        OOZip pz;
        memset(&pz, 0, sizeof(pz));
        int patched = 0;
        if (OOZipRead(&pz, p0))
        {
            const char *rpath = "xl/worksheets/_rels/sheet1.xml.rels";
            int rl = 0;
            const char *old = OOZipText(&pz, rpath, &rl);
            char nb[2048];
            nb[0] = 0;
            if (old && rl > 0 && rl < 1400)
            {
                int cut = rl;
                const char *tail = strstr(old, "</Relationships>");
                if (tail) cut = (int)(tail - old);
                if (cut > 1500) cut = 1500;
                memcpy(nb, old, (size_t)cut);
                nb[cut] = 0;
            }
            else
            {
                const char *pre =
                    "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
                    "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">";
                snprintf(nb, sizeof(nb), "%s", pre);
            }
            const char *rel =
                "<Relationship Id=\"rId90\" "
                "Type=\"http://schemas.microsoft.com/office/2017/10/relationships/threadedComment\" "
                "Target=\"../threadedComments/threadedComment1.xml\"/></Relationships>";
            strncat(nb, rel, sizeof(nb) - strlen(nb) - 1);
            patched = OOZipSet(&pz, rpath, nb, (int)strlen(nb)) == 1;
            patched = OOZipSet(&pz, "xl/threadedComments/threadedComment1.xml", THX, (int)strlen(THX)) == 1 && patched;
            patched = OOZipSet(&pz, "xl/persons/person.xml", PRS, (int)strlen(PRS)) == 1 && patched;
            if (patched) patched = OOZipWrite(&pz, p1) == 1;
            OOZipFree(&pz);
        }
        Chk("4.0 造出带线程批注的包", patched);

        QRef r2;
        QRefInit(&r2);
        Chk("4.0 线程批注包能读", OOXlsxImport(&r2, p1) == 1);
        Chk("4.0 认得出这份用了线程批注", OOXlsxWasThreaded() == 1);
        Chk("4.0 一条线程摊成两条批注", QRefCmtCountAt(&r2, 0, 0) == 2);
        Chk("4.0 提问的作者取 persons 的「张三」",
            QRefCmtCountAt(&r2, 0, 0) == 2 &&
            wcscmp(QRefCmtRef(&r2, QRefCmtIdxAt(&r2, 0, 0, 0))->author, L"张三") == 0);
        Chk("4.0 提问正文读得对",
            QRefCmtCountAt(&r2, 0, 0) == 2 &&
            wcscmp(QRefCmtRef(&r2, QRefCmtIdxAt(&r2, 0, 0, 0))->text, L"线程批注正文") == 0);
        Chk("4.0 回复也按一条批注留得住",
            QRefCmtCountAt(&r2, 0, 0) == 2 &&
            wcscmp(QRefCmtRef(&r2, QRefCmtIdxAt(&r2, 0, 0, 1))->author, L"李四") == 0 &&
            wcscmp(QRefCmtRef(&r2, QRefCmtIdxAt(&r2, 0, 0, 1))->text, L"回复正文") == 0);
        Chk("4.0 同格既有旧式批注也不重复",
            QRefCmtCountAt(&r2, 0, 0) == 2 &&
            wcscmp(QRefCmtRef(&r2, QRefCmtIdxAt(&r2, 0, 0, 0))->text, L"线程批注正文") == 0);
        Chk("4.0 正文分片段能拼起来",
            QRefCmtCountAt(&r2, 1, 1) == 1 &&
            wcscmp(QRefCmtRef(&r2, QRefCmtIdxAt(&r2, 1, 1, 0))->text, L"带片段的正文") == 0);
        Chk("4.0 人名表里没有的作者兜「未署名」",
            QRefCmtCountAt(&r2, 1, 1) == 1 &&
            wcscmp(QRefCmtRef(&r2, QRefCmtIdxAt(&r2, 1, 1, 0))->author, L"未署名") == 0);
        Chk("4.0 读进来不顶着未保存", r2.dirty == 0);

        /* 4.0 顺带修掉的：旧式批注的正文写在 <r><t> 里，以前读出来是空的 */
        {
            QRef r3;
            QRefInit(&r3);
            Chk("4.0 旧式批注包能读", OOXlsxImport(&r3, p0) == 1);
            Chk("4.0 旧式批注的正文现在读得出来",
                QRefCmtCountAt(&r3, 0, 0) == 1 &&
                wcscmp(QRefCmtRef(&r3, QRefCmtIdxAt(&r3, 0, 0, 0))->text, L"普通批注") == 0);
            Chk("4.0 旧式批注的作者也在",
                QRefCmtCountAt(&r3, 0, 0) == 1 &&
                wcscmp(QRefCmtRef(&r3, QRefCmtIdxAt(&r3, 0, 0, 0))->author, L"某人") == 0);
            Chk("4.0 普通包不算线程批注", OOXlsxWasThreaded() == 0);
            QRefFree(&r3);
        }

        Chk("4.0 重存 xlsx", OOXlsxExport(&r2, p2, NULL) == 1);
        OOZip oz;
        memset(&oz, 0, sizeof(oz));
        if (OOZipRead(&oz, p2))
        {
            int hasTh = 0, hasPr = 0;
            for (int i = 0; i < oz.n; i++)
            {
                if (oz.e[i].name && !strncmp(oz.e[i].name, "xl/threadedComments/", 20)) hasTh = 1;
                if (oz.e[i].name && !strncmp(oz.e[i].name, "xl/persons/", 11)) hasPr = 1;
            }
            Chk("4.0 重存后不带 threadedComments", hasTh == 0);
            Chk("4.0 重存后不带 persons", hasPr == 0);
            int cl = 0;
            const char *cx = OOZipText(&oz, "xl/comments1.xml", &cl);
            Chk("4.0 摊平后写回普通批注", cx && strstr(cx, "线程批注正文") != NULL);
            OOZipFree(&oz);
        }
        else Chk("4.0 重存的包能读回", 0);
        QRefFree(&r2);
    }

    /* ---- 4.1：.xls（BIFF8）的批注写得出、读得回 ---- */
    {
        char p41[600];
        snprintf(p41, sizeof(p41), "%s/t41.xls", dir);

        QRef w41;
        QRefInit(&w41);
        WPATH wpath41[600];
        wpath41[0] = 0;
        QRefSetCell(&w41, 0, 0, L"S24");
        QRefSetCell(&w41, 1, 1, L"123");
        QRefCmtAdd(&w41, 0, 0, L"店长", L"第一批到货");
        QRefCmtAdd(&w41, 0, 0, L"我", L"同格再补一条");
        QRefCmtAdd(&w41, 2, 3, L"", L"没写作者的一条");
        Chk("4.1 写得出带批注的 .xls",
            (ToPath(p41, wpath41, (int)(sizeof(wpath41) / sizeof(wpath41[0]))), XlsWrite(&w41, wpath41) == 1));
        Chk("4.1 写出去的 .xls 有文件", (fopen(p41, "rb") != NULL));

        QRef r41;
        QRefInit(&r41);
        {
            /* 跨端读法：先用裸文件字节进 CFB，再按流名取 Workbook 交给 XlsLoad */
            FILE *fp41 = fopen(p41, "rb");
            long fl41 = 0;
            unsigned char *fb41 = NULL;
            int wre = 0;
            if (fp41)
            {
                fseek(fp41, 0, SEEK_END);
                fl41 = ftell(fp41);
                fseek(fp41, 0, SEEK_SET);
                if (fl41 > 0)
                {
                    fb41 = (unsigned char *)malloc((size_t)fl41);
                    if (fb41 && fread(fb41, 1, (size_t)fl41, fp41) == (size_t)fl41)
                    {
                        Cfb *cf41 = CfbOpenMem(fb41, (int)fl41);
                        if (cf41)
                        {
                            int sl41 = 0;
                            unsigned char *st41 = CfbStreamByName(cf41, L"Workbook", &sl41);
                            if (st41)
                            {
                                wre = XlsLoad(&r41, st41, sl41);
                                free(st41);
                            }
                            CfbClose(cf41);
                        }
                    }
                }
                fclose(fp41);
            }
            free(fb41);
            Chk("4.1 写出来的 .xls 读得回来", wre == 1);
        }
        Chk("4.1 单元格内容没被批注顶掉",
            wcscmp(QRefDisp(&r41, 0, 0, (wchar_t[64]){0}, 64), L"S24") == 0);
        Chk("4.1 一格挂的两条都读得回", QRefCmtCountAt(&r41, 0, 0) == 2);
        Chk("4.1 第一条作者对",
            QRefCmtCountAt(&r41, 0, 0) == 2 &&
            wcscmp(QRefCmtRef(&r41, QRefCmtIdxAt(&r41, 0, 0, 0))->author, L"店长") == 0);
        Chk("4.1 第一条正文对",
            QRefCmtCountAt(&r41, 0, 0) == 2 &&
            wcscmp(QRefCmtRef(&r41, QRefCmtIdxAt(&r41, 0, 0, 0))->text, L"第一批到货") == 0);
        Chk("4.1 第二条正文对",
            QRefCmtCountAt(&r41, 0, 0) == 2 &&
            wcscmp(QRefCmtRef(&r41, QRefCmtIdxAt(&r41, 0, 0, 1))->text, L"同格再补一条") == 0);
        Chk("4.1 空作者写出去、读回来兜「未署名」",
            QRefCmtCountAt(&r41, 2, 3) == 1 &&
            wcscmp(QRefCmtRef(&r41, QRefCmtIdxAt(&r41, 2, 3, 0))->author, L"未署名") == 0);
        Chk("4.1 空白格不会被批注弄脏", QRefCmtCountAt(&r41, 0, 2) == 0);
        Chk("4.1 读进来不顶着未保存", r41.dirty == 0);
        QRefFree(&r41);

        /* 4.1 记录级核对：三条批注就该有三组 OBJ / TXO / NOTE */
        {
            FILE *fp42 = fopen(p41, "rb");
            unsigned char *fb42 = NULL;
            long fl42 = 0;
            int nObj = 0, nTxo = 0, nNote = 0;
            if (fp42)
            {
                fseek(fp42, 0, SEEK_END);
                fl42 = ftell(fp42);
                fseek(fp42, 0, SEEK_SET);
                if (fl42 > 0)
                {
                    fb42 = (unsigned char *)malloc((size_t)fl42);
                    if (fb42 && fread(fb42, 1, (size_t)fl42, fp42) == (size_t)fl42)
                    {
                        Cfb *cf42 = CfbOpenMem(fb42, (int)fl42);
                        if (cf42)
                        {
                            int sl42 = 0;
                            unsigned char *st42 = CfbStreamByName(cf42, L"Workbook", &sl42);
                            if (st42)
                            {
                                int q = 0;
                                while (q + 4 <= sl42)
                                {
                                    unsigned t42 = (unsigned)st42[q] | ((unsigned)st42[q + 1] << 8);
                                    int l42 = (int)st42[q + 2] | ((int)st42[q + 3] << 8);
                                    if (t42 == 0x005D) nObj++;
                                    else if (t42 == 0x01B6) nTxo++;
                                    else if (t42 == 0x001C) nNote++;
                                    q += 4 + l42;
                                }
                                free(st42);
                            }
                            CfbClose(cf42);
                        }
                    }
                }
                fclose(fp42);
            }
            free(fb42);
            Chk("4.1 三条批注 = 三组 OBJ/TXO/NOTE", nObj == 3 && nTxo == 3 && nNote == 3);
        }
        QRefFree(&w41);
    }

    /* ---- 4.2：.xls（BIFF8）的冻结窗格写得出、读得回 ---- */
    {
        char p42[600];
        snprintf(p42, sizeof(p42), "%s/t42.xls", dir);

        QRef w42;
        QRefInit(&w42);
        WPATH wpath42[600];
        wpath42[0] = 0;
        QRefSetCell(&w42, 0, 0, L"头");
        QRefSetCell(&w42, 1, 0, L"甲");
        w42.frzR = 1;
        w42.frzC = 2;
        Chk("4.2 写得出带冻结窗格的 .xls",
            (ToPath(p42, wpath42, (int)(sizeof(wpath42) / sizeof(wpath42[0]))), XlsWrite(&w42, wpath42) == 1));

        QRef r42;
        QRefInit(&r42);
        WPATH wsrc42[600];
        wsrc42[0] = 0;
        ToPath(p42, wsrc42, (int)(sizeof(wsrc42) / sizeof(wsrc42[0])));
        {
            FILE *fp42b = fopen(p42, "rb");
            unsigned char *fb42b = NULL;
            long fl42b = 0;
            int nPane = 0, nWin2 = 0, paneX = -1, paneY = -1, frozenBit = 0, wre42 = 0;
            if (fp42b)
            {
                fseek(fp42b, 0, SEEK_END);
                fl42b = ftell(fp42b);
                fseek(fp42b, 0, SEEK_SET);
                if (fl42b > 0)
                {
                    fb42b = (unsigned char *)malloc((size_t)fl42b);
                    if (fb42b && fread(fb42b, 1, (size_t)fl42b, fp42b) == (size_t)fl42b)
                    {
                        Cfb *cf42b = CfbOpenMem(fb42b, (int)fl42b);
                        if (cf42b)
                        {
                            int sl42b = 0;
                            unsigned char *st42b = CfbStreamByName(cf42b, L"Workbook", &sl42b);
                            if (st42b)
                            {
                                wre42 = XlsLoad(&r42, st42b, sl42b);
                                int q2 = 0;
                                while (q2 + 4 <= sl42b)
                                {
                                    unsigned t2 = (unsigned)st42b[q2] | ((unsigned)st42b[q2 + 1] << 8);
                                    int l2 = (int)st42b[q2 + 2] | ((int)st42b[q2 + 3] << 8);
                                    if (t2 == 0x0041 && l2 >= 6)
                                    {
                                        nPane++;
                                        paneX = (int)st42b[q2 + 4] | ((int)st42b[q2 + 5] << 8);
                                        paneY = (int)st42b[q2 + 6] | ((int)st42b[q2 + 7] << 8);
                                    }
                                    else if (t2 == 0x023E && l2 >= 2)
                                    {
                                        nWin2++;
                                        frozenBit = ((int)st42b[q2 + 4] | ((int)st42b[q2 + 5] << 8)) & 0x0008;
                                    }
                                    q2 += 4 + l2;
                                }
                                free(st42b);
                            }
                            CfbClose(cf42b);
                        }
                    }
                }
                fclose(fp42b);
            }
            free(fb42b);
            Chk("4.2 冻结窗格写出 PANE 一条、x/y 对得上", nPane == 1 && paneX == 2 && paneY == 1);
            Chk("4.2 WINDOW2 带 fFrozen 位", nWin2 == 1 && frozenBit != 0);
            Chk("4.2 读得回冻结行数/列数", wre42 == 1 && r42.frzR == 1 && r42.frzC == 2);
        }
        QRefFree(&r42);
        QRefFree(&w42);

        /* 不冻结的表不该写 PANE */
        char p42b[600];
        snprintf(p42b, sizeof(p42b), "%s/t42b.xls", dir);
        QRef w42b;
        QRefInit(&w42b);
        QRefSetCell(&w42b, 0, 0, L"无冻");
        WPATH wpath42b[600];
        wpath42b[0] = 0;
        ToPath(p42b, wpath42b, (int)(sizeof(wpath42b) / sizeof(wpath42b[0])));
        int ok42b = XlsWrite(&w42b, wpath42b);
        int nPane42b = 0;
        FILE *fp42c = fopen(p42b, "rb");
        if (ok42b == 1 && fp42c)
        {
            fseek(fp42c, 0, SEEK_END);
            long fl42c = ftell(fp42c);
            fseek(fp42c, 0, SEEK_SET);
            unsigned char *fb42c = (unsigned char *)malloc((size_t)fl42c);
            if (fb42c && fl42c > 0 && fread(fb42c, 1, (size_t)fl42c, fp42c) == (size_t)fl42c)
            {
                Cfb *cf42c = CfbOpenMem(fb42c, (int)fl42c);
                if (cf42c)
                {
                    int sl42c = 0;
                    unsigned char *st42c = CfbStreamByName(cf42c, L"Workbook", &sl42c);
                    if (st42c)
                    {
                        int q3 = 0;
                        while (q3 + 4 <= sl42c)
                        {
                            unsigned t3 = (unsigned)st42c[q3] | ((unsigned)st42c[q3 + 1] << 8);
                            int l3 = (int)st42c[q3 + 2] | ((int)st42c[q3 + 3] << 8);
                            if (t3 == 0x0041) nPane42b++;
                            q3 += 4 + l3;
                        }
                        free(st42c);
                    }
                    CfbClose(cf42c);
                }
            }
            free(fb42c);
            fclose(fp42c);
        }
        Chk("4.2 没冻结的表不写 PANE", ok42b == 1 && nPane42b == 0);
        QRefFree(&w42b);
    }

    /* ---- 4.3：.xls（BIFF8）的行高写得出、读得回 ---- */
    {
        char p43[600];
        snprintf(p43, sizeof(p43), "%s/t43.xls", dir);

        QRef w43;
        QRefInit(&w43);
        WPATH wpath43[600];
        wpath43[0] = 0;
        QRefSetCell(&w43, 0, 0, L"头");
        QRefSetCell(&w43, 1, 0, L"甲");
        QRefSetCell(&w43, 2, 0, L"乙");
        QRefSetRowH(&w43, 1, 40);
        QRefSetRowH(&w43, 2, 60);
        Chk("4.3 写得出带行高的 .xls",
            (ToPath(p43, wpath43, (int)(sizeof(wpath43) / sizeof(wpath43[0]))), XlsWrite(&w43, wpath43) == 1));

        QRef r43;
        QRefInit(&r43);
        int nRow43 = 0, rwA = -1, rwB = -1, miyA = -1, miyB = -1;
        FILE *fp43 = fopen(p43, "rb");
        unsigned char *fb43 = NULL;
        long fl43 = 0;
        int wre43 = 0;
        if (fp43)
        {
            fseek(fp43, 0, SEEK_END);
            fl43 = ftell(fp43);
            fseek(fp43, 0, SEEK_SET);
            if (fl43 > 0)
            {
                fb43 = (unsigned char *)malloc((size_t)fl43);
                if (fb43 && fread(fb43, 1, (size_t)fl43, fp43) == (size_t)fl43)
                {
                    Cfb *cf43 = CfbOpenMem(fb43, (int)fl43);
                    if (cf43)
                    {
                        int sl43 = 0;
                        unsigned char *st43 = CfbStreamByName(cf43, L"Workbook", &sl43);
                        if (st43)
                        {
                            wre43 = XlsLoad(&r43, st43, sl43);
                            int q4 = 0;
                            while (q4 + 4 <= sl43)
                            {
                                unsigned t4 = (unsigned)st43[q4] | ((unsigned)st43[q4 + 1] << 8);
                                int l4 = (int)st43[q4 + 2] | ((int)st43[q4 + 3] << 8);
                                if (t4 == 0x0208 && l4 >= 16)
                                {
                                    nRow43++;
                                    int rw4 = (int)st43[q4 + 4] | ((int)st43[q4 + 5] << 8);
                                    int m4 = (int)st43[q4 + 10] | ((int)st43[q4 + 11] << 8);
                                    if (rw4 == 1) { rwA = rw4; miyA = m4; }
                                    else if (rw4 == 2) { rwB = rw4; miyB = m4; }
                                }
                                q4 += 4 + l4;
                            }
                            free(st43);
                        }
                        CfbClose(cf43);
                    }
                }
            }
            fclose(fp43);
        }
        free(fb43);
        Chk("4.3 两条 ROW 记录、行号对得上", nRow43 == 2 && rwA == 1 && rwB == 2);
        Chk("4.3 miyRw 按 1/20 点写（40px=600 / 60px=900）", miyA == 600 && miyB == 900);
        Chk("4.3 读得回行高 40 / 60", wre43 == 1 && QRefRowH(&r43, 1) == 40 && QRefRowH(&r43, 2) == 60);
        Chk("4.3 默认行高的那一行读回还是 24", QRefRowH(&r43, 0) == 24);
        QRefFree(&r43);
        QRefFree(&w43);
    }

    /* ---- 4.4：.xlsx 的数字格式（千分位 / 百分比 / 整数 / 货币 / 两位小数）导出与读回 ---- */
    {
        char p44[512];
        snprintf(p44, sizeof p44, "%s/t44.xlsx", dir);
        QRef w44; QRefInit(&w44);
        QRefSetCell(&w44, 0, 0, L"1234.5"); QRefSetFmt(&w44, 0, 0, 2);
        QRefSetCell(&w44, 1, 0, L"0.375"); QRefSetFmt(&w44, 1, 0, 3);
        QRefSetCell(&w44, 2, 0, L"88");       QRefSetFmt(&w44, 2, 0, 5);
        QRefSetCell(&w44, 3, 0, L"12.30");    QRefSetFmt(&w44, 3, 0, 1);
        QRefSetCell(&w44, 4, 0, L"3.0000");   QRefSetFmt(&w44, 4, 0, 4);
        QRefSetCell(&w44, 5, 0, L"普通");
        Chk("4.4 导出带格式的 .xlsx", OOXlsxExport(&w44, p44, NULL) == 1);

        int hasXfs6 = 0, hasS2 = 0;
        OOZip z44;
        if (OOZipRead(&z44, p44))
        {
            int sn44 = 0, tn44 = 0;
            const char *sty = OOZipText(&z44, "xl/styles.xml", &sn44);
            const char *sh1 = OOZipText(&z44, "xl/worksheets/sheet1.xml", &tn44);
            if (sty)
            {
                hasXfs6 = (strstr(sty, "<cellXfs count=\"6\">") != NULL
                           && strstr(sty, "numFmtId=\"4\"") != NULL
                           && strstr(sty, "numFmtId=\"10\"") != NULL
                           && strstr(sty, "numFmtId=\"7\"") != NULL);
            }
            if (sh1) hasS2 = (strstr(sh1, "s=\"2\"") != NULL && strstr(sh1, "s=\"5\"") != NULL);
            OOZipFree(&z44);
        }
        Chk("4.4 styles.xml 的 cellXfs 六条、内建格式号写得对", hasXfs6);
        Chk("4.4 单元格带上 s= 指向格式", hasS2);

        QRef r44; QRefInit(&r44);
        Chk("4.4 读得回带格式的 .xlsx", OOXlsxImport(&r44, p44) == 1);
        Chk("4.4 读回千分位 = 2", QRefCellFmt(&r44, 0, 0) == 2);
        Chk("4.4 读回百分比 = 3", QRefCellFmt(&r44, 1, 0) == 3);
        Chk("4.4 读回整数 = 5", QRefCellFmt(&r44, 2, 0) == 5);
        Chk("4.4 读回两位小数 = 1", QRefCellFmt(&r44, 3, 0) == 1);
        Chk("4.4 读回货币 = 4", QRefCellFmt(&r44, 4, 0) == 4);
        Chk("4.4 常规的格子仍是不带格式", QRefCellFmt(&r44, 5, 0) == 0);
        QRefFree(&r44);
        QRefFree(&w44);
    }

    /* ---- 4.5：.ods 的数字格式导出与读回 ---- */
    {
        char p45[512];
        snprintf(p45, sizeof p45, "%s/t45.ods", dir);
        QRef w45; QRefInit(&w45);
        QRefSetCell(&w45, 0, 0, L"千分位"); QRefSetCell(&w45, 0, 1, L"1234.5"); QRefSetFmt(&w45, 0, 1, 2);
        QRefSetCell(&w45, 1, 0, L"百分比"); QRefSetCell(&w45, 1, 1, L"0.375");  QRefSetFmt(&w45, 1, 1, 3);
        QRefSetCell(&w45, 2, 0, L"整数");   QRefSetCell(&w45, 2, 1, L"88");     QRefSetFmt(&w45, 2, 1, 5);
        QRefSetCell(&w45, 3, 0, L"两位小数"); QRefSetCell(&w45, 3, 1, L"12.3"); QRefSetFmt(&w45, 3, 1, 1);
        QRefSetCell(&w45, 4, 0, L"货币");   QRefSetCell(&w45, 4, 1, L"3");      QRefSetFmt(&w45, 4, 1, 4);
        QRefSetCell(&w45, 5, 0, L"常规");   QRefSetCell(&w45, 5, 1, L"1234.5");

        wchar_t wp45[600];
        int wl45 = MultiByteToWideChar(CP_UTF8, 0, p45, -1, wp45, 599);
        if (wl45 > 0)
        {
            Chk("4.5 写出 .ods 成功", OdsSave(&w45, wp45) == 1);
            int hasNum = 0, hasCell = 0;
            OOZip z45;
            if (OOZipRead(&z45, p45))
            {
                int cn45 = 0;
                const char *ct45 = OOZipText(&z45, "content.xml", &cn45);
                if (ct45)
                {
                    hasNum = (strstr(ct45, "number:percentage-style") != NULL
                              && strstr(ct45, "number:currency-style") != NULL
                              && strstr(ct45, "number:grouping=\"true\"") != NULL);
                    hasCell = (strstr(ct45, "style:name=\"ce2_0\"") != NULL
                               && strstr(ct45, "table:style-name=\"ce2_0\"") != NULL);
                }
                OOZipFree(&z45);
            }
            Chk("4.5 数字样式与百分比/货币定义都在", hasNum);
            Chk("4.5 单元格指到格式样式上", hasCell);

            QRef r45; QRefInit(&r45);
            Chk("4.5 读得回带格式的 .ods", OdsLoad(&r45, wp45) == 1);
            Chk("4.5 ods 读回千分位 = 2", QRefCellFmt(&r45, 0, 1) == 2);
            Chk("4.5 ods 读回百分比 = 3", QRefCellFmt(&r45, 1, 1) == 3);
            Chk("4.5 ods 读回整数 = 5", QRefCellFmt(&r45, 2, 1) == 5);
            Chk("4.5 ods 读回两位小数 = 1", QRefCellFmt(&r45, 3, 1) == 1);
            Chk("4.5 ods 读回货币 = 4", QRefCellFmt(&r45, 4, 1) == 4);
            Chk("4.5 ods 常规格仍是不带格式", QRefCellFmt(&r45, 5, 1) == 0);
            QRefFree(&r45);
        }
        QRefFree(&w45);
    }

    /* ---- 4.6：.xlsb 的数字格式导出与读回 ---- */
    {
        char p46[512];
        snprintf(p46, sizeof p46, "%s/t46.xlsb", dir);
        QRef w46; QRefInit(&w46);
        QRefSetCell(&w46, 0, 0, L"千分位"); QRefSetCell(&w46, 0, 1, L"1234.5"); QRefSetFmt(&w46, 0, 1, 2);
        QRefSetCell(&w46, 1, 0, L"百分比"); QRefSetCell(&w46, 1, 1, L"0.375");  QRefSetFmt(&w46, 1, 1, 3);
        QRefSetCell(&w46, 2, 0, L"整数");   QRefSetCell(&w46, 2, 1, L"88");     QRefSetFmt(&w46, 2, 1, 5);
        QRefSetCell(&w46, 3, 0, L"两位小数"); QRefSetCell(&w46, 3, 1, L"12.3"); QRefSetFmt(&w46, 3, 1, 1);
        QRefSetCell(&w46, 4, 0, L"货币");   QRefSetCell(&w46, 4, 1, L"3");      QRefSetFmt(&w46, 4, 1, 4);
        QRefSetCell(&w46, 5, 0, L"常规");   QRefSetCell(&w46, 5, 1, L"1234.5");

        WPATH wp46[600];
        if (PathOf(p46, wp46, 600))
        {
            Chk("4.6 写出 .xlsb 成功", XlsbWrite(&w46, wp46) == 1);
            int nxf46 = -1;
            OOZip z46;
            if (OOZipRead(&z46, p46))
            {
                int sn46 = 0;
                const char *sb46 = OOZipText(&z46, "xl/styles.bin", &sn46);
                if (sb46 && sn46 > 0) nxf46 = XfInCellXfs46((const unsigned char *)sb46, sn46);
                OOZipFree(&z46);
            }
            Chk("4.6 cellXfs 里有六条 XF", nxf46 == 6);

            QRef r46; QRefInit(&r46);
            Chk("4.6 读得回带格式的 .xlsb", XlsbLoadPath(&r46, wp46) == 1);
            Chk("4.6 xlsb 读回千分位 = 2", QRefCellFmt(&r46, 0, 1) == 2);
            Chk("4.6 xlsb 读回百分比 = 3", QRefCellFmt(&r46, 1, 1) == 3);
            Chk("4.6 xlsb 读回整数 = 5", QRefCellFmt(&r46, 2, 1) == 5);
            Chk("4.6 xlsb 读回两位小数 = 1", QRefCellFmt(&r46, 3, 1) == 1);
            Chk("4.6 xlsb 读回货币 = 4", QRefCellFmt(&r46, 4, 1) == 4);
            Chk("4.6 xlsb 常规格仍是不带格式", QRefCellFmt(&r46, 5, 1) == 0);
            QRefFree(&r46);

            /* 一张全不带格式的表不该顺手写出六条样式 */
            QRef n46; QRefInit(&n46);
            QRefSetCell(&n46, 0, 0, L"只有文字");
            char p46b[512];
            snprintf(p46b, sizeof p46b, "%s/t46b.xlsb", dir);
            WPATH wp46b[600];
            int ok46b = 0, nxf46b = -1;
            if (PathOf(p46b, wp46b, 600))
            {
                ok46b = XlsbWrite(&n46, wp46b) == 1;
                OOZip zb;
                if (OOZipRead(&zb, p46b))
                {
                    int snb = 0;
                    const char *sb = OOZipText(&zb, "xl/styles.bin", &snb);
                    if (sb && snb > 0) nxf46b = XfInCellXfs46((const unsigned char *)sb, snb);
                    OOZipFree(&zb);
                }
            }
            Chk("4.6 无格式的表只写一条 XF", ok46b && nxf46b == 1);
            QRefFree(&n46);
        }
        QRefFree(&w46);
    }

    /* ---- 4.8：.xlsb 列宽写出与读回 + 百分比两位小数 ---- */
    {
        QRef w48; QRefInit(&w48);
        QRefSetCell(&w48, 0, 0, L"品名");
        QRefSetCell(&w48, 0, 1, L"0.375");
        QRefSetFmt(&w48, 0, 1, 3);
        w48.cw[0] = 200;
        w48.cw[1] = 60;
        char p48[512];
        snprintf(p48, sizeof p48, "%s/t48.xlsb", dir);
        WPATH wp48[600];
        if (PathOf(p48, wp48, 600))
        {
            Chk("4.8 写出带列宽的 .xlsb", XlsbWrite(&w48, wp48) == 1);
            int c0 = -1, d0 = -1, c1 = -1, d1 = -1, nc = -1;
            OOZip z48;
            if (OOZipRead(&z48, p48))
            {
                int sn48 = 0;
                const char *sb48 = OOZipText(&z48, "xl/worksheets/sheet1.bin", &sn48);
                if (sb48 && sn48 > 0) nc = ColInfo48((const unsigned char *)sb48, sn48, &c0, &d0, &c1, &d1);
                OOZipFree(&z48);
            }
            Chk("4.8 sheet1.bin 里列宽记录齐全", nc > 0);
            Chk("4.8 前两条列宽记录列号 0 和 1", c0 == 0 && c1 == 1);
            Chk("4.8 第一列 coldx 对得上 200px", d0 == (195 * 256 + 3) / 7);
            Chk("4.8 第二列 coldx 对得上 60px", d1 == (55 * 256 + 3) / 7);

            QRef r48; QRefInit(&r48);
            Chk("4.8 读得回 .xlsb", XlsbLoadPath(&r48, wp48) == 1);
            Chk("4.8 列宽回读 200px", r48.cw[0] == 200);
            Chk("4.8 列宽回读 60px", r48.cw[1] == 60);
            Chk("4.8 没动过的列仍是默认宽", r48.cw[2] == QREF_DEFCOLW);
            wchar_t b48[64];
            QRefFormatNum(&r48, 0, 1, 0.375, b48, 64);
            Chk("4.8 百分比显示两位小数 37.50%", wcscmp(b48, L"37.50%") == 0);
            QRefFree(&r48);
        }
        QRefFree(&w48);
    }

    QDocFree(&d);
    if (fails) { printf("\nFAIL %d\n", fails); return 1; }
    printf("\nALL OK\n");
    return 0;
}
