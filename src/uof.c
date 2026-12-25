/*
 * uof.c - 国产 UOF 流式文档读写（2.8）
 *
 *   标文通（UOF）的文字处理词汇是中文元素名：段落是 <字:段落>，一段文字是
 *   <字:文本串>，表格是 <字:文字表>/<字:行>/<字:单元格>，制表符、换行各有元素。
 *   UOF 1.x 是单个 XML，UOF 2.0 / 3.0 是 zip 里装 content.xml —— 两种都认：
 *   先看头一个非空字节是不是 '<'，是就当单文件 XML，否则按 zip 解。
 *
 *   读：按标签扫描（不做完整 XML 解析），遇到 段落 / 文本串 / 换行 / 制表符 /
 *       文字表 就落到 QDoc 上；一行表格 = 一个带 QCELL_CH 的段落。
 *   写：出 UOF 3.0 的 zip（uof.xml + content.xml + _meta/meta.xml），store 打包。
 *
 *   已知不做：样式继承、字符属性（字体/字号/颜色）、页眉页脚、脚注、图片、
 *   电子表格与演示的单元格结构（.uos / .uop 只取文字）。
 *
 * © 2026 Quiddre (LZM). All Rights Reserved.
 */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <ctype.h>

#include "uof.h"
#include "oozip.h"
#include "ooxml.h"

/* ---------------- 小工具 ---------------- */

typedef struct { wchar_t *p; int n, cap; } WBuf;

static void WBInit(WBuf *b) { b->p = NULL; b->n = b->cap = 0; }
static void WBFree(WBuf *b) { free(b->p); b->p = NULL; b->n = b->cap = 0; }

static void WBPut(WBuf *b, const wchar_t *s, int n)
{
    if (!s || n <= 0) return;
    if (b->n + n + 1 > b->cap)
    {
        int nc = b->cap ? b->cap : 256;
        while (nc < b->n + n + 1) nc *= 2;
        wchar_t *np = (wchar_t *)realloc(b->p, (size_t)nc * sizeof(wchar_t));
        if (!np) return;
        b->p = np; b->cap = nc;
    }
    memcpy(b->p + b->n, s, (size_t)n * sizeof(wchar_t));
    b->n += n;
    b->p[b->n] = 0;
}

static void WBCh(WBuf *b, wchar_t c) { WBPut(b, &c, 1); }

static void WBU8n(WBuf *b, const char *s, int n)
{
    if (!s || n <= 0) return;
    int need = MultiByteToWideChar(CP_UTF8, 0, s, n, NULL, 0);
    if (need <= 0) return;
    wchar_t *t = (wchar_t *)malloc((size_t)need * sizeof(wchar_t));
    if (!t) return;
    MultiByteToWideChar(CP_UTF8, 0, s, n, t, need);
    WBPut(b, t, need);
    free(t);
}

/* 元素名去掉命名空间前缀；大小写不敏感比较用 CI 版 */
static void LocalName(const char *s, int n, char *out, int cap)
{
    int last = 0, k = 0;
    for (int i = 0; i < n; i++) if (s[i] == ':') { last = i + 1; break; }
    for (int i = last; i < n && k < cap - 1; i++)
    {
        char c = s[i];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '/' || c == '>') break;
        out[k++] = (char)((c >= 'A' && c <= 'Z') ? c + 32 : c);
    }
    out[k] = 0;
}

/* XML 实体与数字引用 */
static void XmlToBuf(WBuf *b, const char *s, int n)
{
    for (int i = 0; i < n; i++)
    {
        if (s[i] == '&')
        {
            int e = -1;
            for (int j = i + 1; j < n && j < i + 12; j++) if (s[j] == ';') { e = j; break; }
            if (e > i)
            {
                char ent[12];
                int k = 0;
                for (int j = i + 1; j < e && k < 11; j++) ent[k++] = s[j];
                ent[k] = 0;
                if (!strcmp(ent, "amp")) { WBCh(b, L'&'); i = e; continue; }
                if (!strcmp(ent, "lt")) { WBCh(b, L'<'); i = e; continue; }
                if (!strcmp(ent, "gt")) { WBCh(b, L'>'); i = e; continue; }
                if (!strcmp(ent, "quot")) { WBCh(b, L'"'); i = e; continue; }
                if (!strcmp(ent, "apos")) { WBCh(b, L'\''); i = e; continue; }
                if (ent[0] == '#')
                {
                    int code = 0, j = 1, hex = 0;
                    if (ent[1] == 'x' || ent[1] == 'X') { hex = 1; j = 2; }
                    for (; ent[j]; j++)
                    {
                        int c = (unsigned char)ent[j];
                        int dv = (c >= '0' && c <= '9') ? c - '0'
                               : (c >= 'a' && c <= 'f') ? c - 'a' + 10
                               : (c >= 'A' && c <= 'F') ? c - 'A' + 10 : -1;
                        if (dv < 0) { code = -1; break; }
                        code = hex ? code * 16 + dv : code * 10 + dv;
                    }
                    if (code > 0) { WBCh(b, (wchar_t)code); i = e; continue; }
                }
            }
        }
        int k = 1;
        unsigned char u = (unsigned char)s[i];
        if ((u & 0xE0) == 0xC0) k = 2;
        else if ((u & 0xF0) == 0xE0) k = 3;
        else if ((u & 0xF8) == 0xF0) k = 4;
        if (i + k > n) k = 1;
        WBU8n(b, s + i, k);
        i += k - 1;
    }
}

/* ---------------- 读 ---------------- */

typedef struct {
    QDoc *d;
    WBuf para;      /* 当前段落（含 QCELL_CH） */
    int have, inPara, capture, inCell, skip;
    /* 表格先在内存里攒：UOF 的 文字表 是 行/单元格 两层，模型要一次建表 */
    wchar_t **rowp;
    int      *rown;
    int       nrow, caprow;
    int       inTable;
} UofCtx;

static void FlushPara(UofCtx *c);

static void RowsFree(UofCtx *c)
{
    for (int i = 0; i < c->nrow; i++) free(c->rowp[i]);
    free(c->rowp); free(c->rown);
    c->rowp = NULL; c->rown = NULL; c->nrow = c->caprow = 0;
}

/* 当前缓冲收成一行（去掉行尾空单元格） */
static void RowFlush(UofCtx *c)
{
    while (c->para.n > 0 && c->para.p[c->para.n - 1] == QCELL_CH) c->para.n--;
    if (!c->have && c->para.n == 0) { c->inPara = 0; c->inCell = 0; return; }
    if (c->nrow >= 64) { c->para.n = 0; c->have = 0; c->inPara = 0; c->inCell = 0; return; }
    if (c->nrow + 1 > c->caprow)
    {
        int nc = c->caprow ? c->caprow * 2 : 16;
        wchar_t **np = (wchar_t **)realloc(c->rowp, (size_t)nc * sizeof(wchar_t *));
        int *nn = (int *)realloc(c->rown, (size_t)nc * sizeof(int));
        if (!np || !nn) { free(np); free(nn); return; }
        c->rowp = np; c->rown = nn; c->caprow = nc;
    }
    int len = c->para.n;
    wchar_t *t = (wchar_t *)malloc(sizeof(wchar_t) * (size_t)(len ? len : 1));
    if (!t) return;
    if (len) memcpy(t, c->para.p, sizeof(wchar_t) * (size_t)len);
    c->rowp[c->nrow] = t;
    c->rown[c->nrow] = len;
    c->nrow++;
    c->para.n = 0;
    c->have = 0;
    c->inPara = 0;
    c->inCell = 0;
}

static int CellCount(const UofCtx *c, int row)
{
    int n = 1;
    for (int i = 0; i < c->rown[row]; i++) if (c->rowp[row][i] == QCELL_CH) n++;
    return n;
}

/* 把攒好的行一次建成真表格；建不成（行/列超限）就退回普通段落 */
static void TableEmit(UofCtx *c)
{
    if (c->nrow <= 0) { RowsFree(c); c->inTable = 0; return; }
    int cols = 1;
    for (int i = 0; i < c->nrow; i++) if (CellCount(c, i) > cols) cols = CellCount(c, i);

    if (c->nrow <= 64 && cols <= QTBL_MAXCOL)
    {
        QDoc *d = c->d;
        d->pos = d->anchor = QDocTotal(d);
        int tid = QDocInsertTable(d, c->nrow, cols);
        if (tid >= 0)
        {
            int first = -1;
            for (int i = 0; i < d->npar; i++)
                if (d->paras[i].inTable && d->paras[i].tbl == tid && d->paras[i].row == 0) { first = i; break; }
            if (first >= 0)
            {
                for (int r = 0; r < c->nrow; r++)
                {
                    int idx = first + r;
                    if (idx >= d->npar || d->paras[idx].tbl != tid) break;
                    QDocRowSetText(d, idx, c->rowp[r], c->rown[r]);
                }
            }
            RowsFree(c);
            c->inTable = 0;
            return;
        }
    }
    /* 退路：一行一段落，格用 QCELL_CH 隔开（至少文字不丢） */
    for (int i = 0; i < c->nrow; i++)
    {
        WBuf b; WBInit(&b);
        WBPut(&b, c->rowp[i], c->rown[i]);
        c->para = b;
        c->have = 1;
        FlushPara(c);
        WBFree(&b);
        c->para.p = NULL; c->para.n = c->para.cap = 0;
    }
    RowsFree(c);
    c->inTable = 0;
}

static void FlushPara(UofCtx *c)
{
    while (c->para.n > 0 && c->para.p[c->para.n - 1] == QCELL_CH) c->para.n--;
    if (!c->have && c->para.n == 0) { c->inPara = 0; return; }
    QDoc *d = c->d;
    d->pos = d->anchor = QDocTotal(d);
    if (c->para.n > 0)
    {
        QDocInsert(d, c->para.p, c->para.n, 12, 0, 0);
    }
    d->pos = d->anchor = QDocTotal(d);
    QDocSplitPara(d);
    c->para.n = 0;
    c->have = 0;
    c->inPara = 0;
}

static void ScanXml(const char *x, int n, UofCtx *c)
{
    int i = 0;
    while (i < n)
    {
        int lt = i;
        while (lt < n && x[lt] != '<') lt++;
        /* 标签间的文字 */
        if (lt > i)
        {
            int hasReal = 0;
            for (int j = i; j < lt; j++)
            {
                char ch = x[j];
                if (ch != ' ' && ch != '\t' && ch != '\r' && ch != '\n') { hasReal = 1; break; }
            }
            if (hasReal && !c->skip && (c->capture || c->inPara))
            {
                int s = i, e = lt;
                while (s < e && (x[s] == ' ' || x[s] == '\t' || x[s] == '\r' || x[s] == '\n')) s++;
                while (e > s && (x[e - 1] == ' ' || x[e - 1] == '\t' || x[e - 1] == '\r' || x[e - 1] == '\n')) e--;
                if (e > s)
                {
                    if (!c->inPara && !c->have) { c->inPara = 1; }
                    XmlToBuf(&c->para, x + s, e - s);
                    c->have = 1;
                }
            }
        }
        if (lt >= n) break;

        if (x[lt + 1] == '!')
        {
            if (lt + 3 < n && x[lt + 2] == '-' && x[lt + 3] == '-')
            {
                int e = lt + 4;
                while (e + 2 < n && !(x[e] == '-' && x[e + 1] == '-' && x[e + 2] == '>')) e++;
                i = (e + 3 <= n) ? e + 3 : n;
                continue;
            }
            if (lt + 8 < n && !strncmp(x + lt, "<![CDATA[", 9))
            {
                int e = lt + 9;
                while (e + 2 < n && !(x[e] == ']' && x[e + 1] == ']' && x[e + 2] == '>')) e++;
                if (c->inPara || c->capture) { XmlToBuf(&c->para, x + lt + 9, e - (lt + 9)); c->have = 1; }
                i = (e + 3 <= n) ? e + 3 : n;
                continue;
            }
            int e = lt + 2;
            while (e < n && x[e] != '>') e++;
            i = (e < n) ? e + 1 : n;
            continue;
        }

        int closing = (x[lt + 1] == '/') ? 1 : 0;
        int nameStart = lt + 1 + closing;
        int e = nameStart;
        while (e < n && x[e] != '>' && x[e] != ' ' && x[e] != '\t' && x[e] != '\r' && x[e] != '\n') e++;
        char nm[64];
        LocalName(x + nameStart, e - nameStart, nm, (int)sizeof(nm));

        int selfClose = 0;
        {
            int q = e;
            int gt = -1;
            char quote = 0;
            for (; q < n; q++)
            {
                char ch = x[q];
                if (quote) { if (ch == quote) quote = 0; continue; }
                if (ch == '"' || ch == '\'') { quote = ch; continue; }
                if (ch == '>') { gt = q; break; }
            }
            if (gt > 0 && x[gt - 1] == '/') selfClose = 1;
            if (gt < 0) break;
            i = gt + 1;
        }

        /* <…属性> / <…式样> 里也有文字（比如 大纲级别 的值），一律不吃 */
        int isProp = 0;
        {
            int l = (int)strlen(nm);
            if (l >= 6 && !strcmp(nm + l - 6, "属性")) isProp = 1;
            if (!strcmp(nm, "式样") || !strcmp(nm, "样式") || !strcmp(nm, "编号信息") ||
                !strcmp(nm, "编号") || !strcmp(nm, "级别")) isProp = 1;
        }
        if (c->skip > 0)
        {
            if (closing) c->skip--;
            else if (!selfClose) c->skip++;
            continue;
        }
        if (isProp && !closing && !selfClose) { c->skip = 1; continue; }

        if (!strcmp(nm, "段落"))
        {
            if (c->inCell) continue;                    /* 格内段落边界不算换行 */
            if (closing) { FlushPara(c); }
            else { FlushPara(c); c->inPara = 1; if (selfClose) FlushPara(c); }
            continue;
        }
        if (!strcmp(nm, "文本串") || !strcmp(nm, "数据") || !strcmp(nm, "文本"))
        {
            c->capture = closing ? 0 : 1;
            if (!closing) { c->inPara = 1; c->have = 1; }
            continue;
        }
        if (!strcmp(nm, "文字表") || !strcmp(nm, "表") || !strcmp(nm, "工作表") ||
            !strcmp(nm, "表格"))
        {
            if (closing) TableEmit(c);
            else c->inTable = 1;
            continue;
        }
        if (!strcmp(nm, "行"))
        {
            if (closing) RowFlush(c);
            continue;
        }
        if (!strcmp(nm, "单元格"))
        {
            if (closing)
            {
                /* 单元格结束后补分隔符，行尾的那个在 flush 时剪掉 */
                WBCh(&c->para, QCELL_CH);
                c->have = 1;
                c->inCell = 0;
            }
            else { c->inCell = 1; c->inPara = 1; }
            continue;
        }
        if (!strcmp(nm, "换行符") || !strcmp(nm, "换行") || !strcmp(nm, "linebreak") || !strcmp(nm, "br"))
        {
            /* 模型没有"段内软换行"，段外就断开成新段落，格内退化成空格（别把行拆坏） */
            if (c->inPara)
            {
                if (c->inCell) WBCh(&c->para, L' ');
                else FlushPara(c);
                c->inPara = 1;
                c->have = 1;
            }
            continue;
        }
        if (!strcmp(nm, "制表符") || !strcmp(nm, "tab"))
        {
            if (c->inPara) { WBCh(&c->para, L'\t'); c->have = 1; }
            continue;
        }
    }
    if (c->inTable) TableEmit(c);
    FlushPara(c);
    RowsFree(c);
}

static void TrimTailCells(WBuf *b)
{
    while (b->n > 0 && b->p[b->n - 1] == QCELL_CH) b->n--;
}

int UofLoad(QDoc *d, const wchar_t *path)
{
    char u8[1200];
    if (!path || !d) return 0;
    if (!WideCharToMultiByte(CP_UTF8, 0, path, -1, u8, (int)sizeof(u8), NULL, NULL)) return 0;

    int n = 0;
    char *raw = OOReadAll(u8, &n);
    if (!raw || n <= 0) { free(raw); return 0; }

    int first = 0;
    while (first < n && (raw[first] == ' ' || raw[first] == '\t' || raw[first] == '\r' ||
                         raw[first] == '\n' || (unsigned char)raw[first] == 0xEF)) first++;
    /* UTF-8 BOM 三字节 */
    if (first + 2 < n && (unsigned char)raw[first] == 0xEF && (unsigned char)raw[first + 1] == 0xBB) first += 3;
    while (first < n && (raw[first] == ' ' || raw[first] == '\t' || raw[first] == '\r' || raw[first] == '\n')) first++;

    QDocClear(d);
    UofCtx c;
    memset(&c, 0, sizeof(c));
    c.d = d;
    WBInit(&c.para);

    int ok = 0;
    if (first < n && raw[first] == '<')
    {
        /* 单文件 XML（UOF 1.x，也兼容被人改了后缀的 3.0 单文件） */
        ScanXml(raw + first, n - first, &c);
        ok = QDocTotal(d) > 0;
    }
    else
    {
        OOZip z;
        memset(&z, 0, sizeof(z));
        if (OOZipReadMem(&z, (const unsigned char *)raw, n))
        {
            /* 先看根 content.xml，没有就把各 sheet 的 content.xml 依次吃掉 */
            int idx = OOZipFind(&z, "content.xml");
            if (idx >= 0)
            {
                TrimTailCells(&c.para);
                ScanXml((const char *)z.e[idx].data, z.e[idx].len, &c);
                ok = 1;
            }
            else
            {
                for (int i = 0; i < z.n; i++)
                {
                    const char *nm2 = z.e[i].name;
                    int l = (int)strlen(nm2);
                    if (l < 12 || strcmp(nm2 + l - 12, "/content.xml") != 0) continue;
                    if (!strncmp(nm2, "styles", 6)) continue;
                    ScanXml((const char *)z.e[i].data, z.e[i].len, &c);
                    ok = 1;
                }
            }
            OOZipFree(&z);
        }
    }
    WBFree(&c.para);
    free(raw);
    d->pos = d->anchor = QDocTotal(d);
    return ok;
}

/* ---------------- 写 ---------------- */

/* 一段文字 → <字:段落><字:文本串>…</字:文本串></字:段落>；含单元格分隔符的段落写成表 */
static int EmitPara(SX *b, const QDoc *d, int pi)
{
    const QPara *p = &d->paras[pi];
    /* 先把这一段的纯文字取出来，拣出表格分隔符 */
    WBuf t;
    WBInit(&t);
    for (int j = 0; j < p->nrun; j++)
    {
        const QRun *r = &p->runs[j];
        if (r->kind != 0 || r->len <= 0) continue;
        for (int k = 0; k < r->len; k++)
        {
            wchar_t ch = r->text[k];
            if (ch == QIMG_CH) continue;
            WBCh(&t, ch);
        }
    }

    int hasCell = 0;
    for (int i = 0; i < t.n; i++) if (t.p[i] == QCELL_CH) { hasCell = 1; break; }

    if (!hasCell)
    {
        if (t.n > 0)
        {
            SXs(b, "<字:段落><字:文本串>");
            SXwEscX(b, t.p, t.n);
            SXs(b, "</字:文本串></字:段落>");
        }
        WBFree(&t);
        return 0;
    }
    else
    {
        /* 行 = 段落，单元格以 QCELL_CH 分隔；尾部的分隔符是空单元格，丢掉 */
        int end = t.n;
        while (end > 0 && t.p[end - 1] == QCELL_CH) end--;
        SXs(b, "<字:行>");
        int st = 0;
        for (int i = 0; i <= end; i++)
        {
            if (i < end && t.p[i] != QCELL_CH) continue;
            SXs(b, "<字:单元格><字:段落><字:文本串>");
            if (i > st) SXwEscX(b, t.p + st, i - st);
            SXs(b, "</字:文本串></字:段落></字:单元格>");
            st = i + 1;
        }
        SXs(b, "</字:行>");
        WBFree(&t);
        return 1;      /* 1 = 表格行，调用方把连续几行并进同一个 文字表 */
    }
}

int UofSave(const QDoc *d, const wchar_t *path)
{
    char u8[1200];
    if (!d || !path) return 0;
    if (!WideCharToMultiByte(CP_UTF8, 0, path, -1, u8, (int)sizeof(u8), NULL, NULL)) return 0;

    SX uofXml, content, meta;
    SXInit(&uofXml); SXInit(&content); SXInit(&meta);

    SXs(&uofXml, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\r\n"
                 "<uof:UOF xmlns:uof=\"http://schemas.uof.org/cn/2009/uof\" "
                 "uof:类型=\"文字处理\" uof:版本=\"3.0\" uof:生成器=\"Quiddre Officer\">\r\n"
                 "<uof:文档集><uof:文档 uof:标识=\"content.xml\" uof:类型=\"文字处理\"/></uof:文档集>\r\n"
                 "</uof:UOF>\r\n");

    SXs(&content, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\r\n"
                  "<字:文字处理文档 xmlns:字=\"http://schemas.uof.org/cn/2009/wordproc\" "
                  "xmlns:uof=\"http://schemas.uof.org/cn/2009/uof\">\r\n<字:正文>\r\n");
    {
        /* 尾部空段落只是模型的收尾空行，写出去会多一段 */
        int last = d->npar - 1;
        for (; last >= 0; last--)
        {
            const QPara *p = &d->paras[last];
            int nch = 0;
            for (int j = 0; j < p->nrun; j++)
                if (p->runs[j].kind == 0) nch += p->runs[j].len;
            if (nch > 0) break;
        }
        int inTable = 0;
        for (int i = 0; i <= last; i++)
        {
            SX one;
            SXInit(&one);
            int row = EmitPara(&one, d, i);
            if (row) SXs(&content, inTable ? "" : "<字:文字表>");
            else if (inTable) { SXs(&content, "</字:文字表>"); inTable = 0; }
            SXs(&content, one.p ? one.p : "");
            if (row) inTable = 1;
            SXFree(&one);
        }
        if (inTable) SXs(&content, "</字:文字表>");
    }
    SXs(&content, "</字:正文>\r\n</字:文字处理文档>\r\n");

    SXs(&meta, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\r\n"
               "<元:元数据 xmlns:元=\"http://schemas.uof.org/cn/2009/meta\" "
               "元:创建应用程序=\"Quiddre Officer\" 元:创建应用程序版本号=\"2.8\"/>\r\n");

    OOZip z;
    memset(&z, 0, sizeof(z));
    OOZipSet(&z, "uof.xml", uofXml.p ? uofXml.p : "", uofXml.n);
    OOZipSet(&z, "content.xml", content.p ? content.p : "", content.n);
    OOZipSet(&z, "_meta/meta.xml", meta.p ? meta.p : "", meta.n);
    int ok = OOZipWrite(&z, u8);
    OOZipFree(&z);

    SXFree(&uofXml); SXFree(&content); SXFree(&meta);
    return ok;
}
