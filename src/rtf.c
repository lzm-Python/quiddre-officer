/*
 * rtf.c - RTF 读写（Quiddre Officer 0.9.8）
 *
 * 写：段落属性（对齐/行距/首行缩进/段前段后/列表）、字符属性（字号/加粗/下划线）、
 *     表格（列宽 + 四边框）、图片（pngblip / jpegblip）、页眉页脚、分页符。
 * 读：自家写的 RTF，以及 Word / WPS 导出的常见 RTF 子集。组作用域按 RTF 规范处理，
 *     中文字体走 \'xx（ansi 代码页 936 双字节）与 \uN 两条路。
 */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <ctype.h>
#include "qdoc.h"
#include "rtf.h"

#ifndef _WIN32
#define _vsnprintf vsnprintf   /* glibc 下没有 _vsnprintf 的稳定声明 */
#endif
#define _RTF_VSN 1

/* ================= 写 ================= */

typedef struct { char *p; int n, cap; } Buf;

static void BInit(Buf *b) { b->p = NULL; b->n = 0; b->cap = 0; }
static void BFree(Buf *b) { free(b->p); b->p = NULL; b->n = 0; b->cap = 0; }

static void BNeed(Buf *b, int extra)
{
    if (b->n + extra + 1 > b->cap)
    {
        int nc = b->cap ? b->cap * 2 : 8192;
        while (nc < b->n + extra + 1) nc *= 2;
        b->p = (char *)realloc(b->p, (size_t)nc);
        b->cap = nc;
    }
}

static void BCh(Buf *b, char c) { BNeed(b, 1); b->p[b->n++] = c; }

static void BStr(Buf *b, const char *s)
{
    int l = (int)strlen(s);
    BNeed(b, l);
    memcpy(b->p + b->n, s, (size_t)l);
    b->n += l;
}

static void BFmt(Buf *b, const char *fmt, ...)
{
    char tmp[256];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf(tmp, sizeof(tmp) - 1, fmt, ap);
    tmp[sizeof(tmp) - 1] = 0;
    va_end(ap);
    BStr(b, tmp);
}

static void PutChar(Buf *b, wchar_t c)
{
    if (c == L'\\' || c == L'{' || c == L'}') { BCh(b, '\\'); BCh(b, (char)c); return; }
    if (c == L'\t') { BStr(b, "\\tab "); return; }
    if (c == L'\r') return;
    if (c == L'\n') { BStr(b, "\\line "); return; }
    if (c >= 32 && c < 127) { BCh(b, (char)c); return; }
    if (c == L' ') { BCh(b, ' '); return; }
    int v = (int)c;
    if (v > 32767) v -= 65536;
    BFmt(b, "\\u%d?", v);
}

static void PutPicture(Buf *b, const QRun *r)
{
    int jpg = (r->imglen > 2 && r->img[0] == 0xFF && r->img[1] == 0xD8);
    BFmt(b, "{\\pict\\%s\\picw%d\\pich%d\\picwgoal%d\\pichgoal%d ",
         jpg ? "jpegblip" : "pngblip",
         r->imgW > 0 ? r->imgW : 100, r->imgH > 0 ? r->imgH : 100,
         (r->imgW > 0 ? r->imgW : 100) * 15, (r->imgH > 0 ? r->imgH : 100) * 15);
    for (int i = 0; i < r->imglen; i++)
    {
        BFmt(b, "%02x", r->img[i]);
        if ((i & 63) == 63) BCh(b, '\n');
    }
    BCh(b, '}');
}

/* isTable=1 时遇到 QCELL_CH 要收格并重新起段 */
/* 1.2 写侧颜色表：0 号固定黑，其余按出现顺序 */
static unsigned int g_colors[32];
static int g_ncolor;

static int ColorIdx(unsigned int c)
{
    if (!c) return 0;
    for (int i = 1; i < g_ncolor; i++) if (g_colors[i] == c) return i;
    if (g_ncolor >= 31) return 0;
    g_colors[g_ncolor] = c;
    return g_ncolor++;
}

static void PutRuns(Buf *b, const QPara *p, int isTable)
{
    for (int i = 0; i < p->nrun; i++)
    {
        const QRun *r = &p->runs[i];
        if (r->kind == 1) { PutPicture(b, r); continue; }

        int c = 0;
        while (c < r->len)
        {
            int d = c;
            while (d < r->len && r->text[d] != QCELL_CH) d++;
            if (d > c)
            {
                {
                    char extra[64];
                    extra[0] = 0;
                    if (r->italic) strcat(extra, "\\i");
                    if (r->under) strcat(extra, "\\ul");
                    if (r->vert == 1) strcat(extra, "\\super");
                    else if (r->vert == -1) strcat(extra, "\\sub");
                    if (r->color) { int ci = ColorIdx(r->color); if (ci) sprintf(extra + strlen(extra), "\\cf%d", ci); }
                    BFmt(b, "{\\fs%d%s%s ", r->size * 2, r->bold ? "\\b" : "", extra);
                }
                for (int k = c; k < d; k++) PutChar(b, r->text[k]);
                BCh(b, '}');
            }
            if (d < r->len && r->text[d] == QCELL_CH)
            {
                BStr(b, "\\cell ");
                if (isTable) BStr(b, "\\pard\\intbl\\plain\\f0 ");
            }
            c = d + 1;
        }
    }
}

static void PutTableRow(Buf *b, const QDoc *d, int parIdx)
{
    const QPara *p = &d->paras[parIdx];
    const QTable *tb = &d->tbls[p->tbl];
    int cols = tb->cols;

    BStr(b, "\\trowd\\trgaph108\\trleft0");
    int cum = 0;
    for (int c = 0; c < cols; c++)
    {
        cum += tb->colw[c];
        unsigned char bd = (c < QTBL_MAXCOL) ? p->cborder[c] : 0;
        if (bd & 1) BStr(b, "\\clbrdrt\\brdrs\\brdrw10");
        if (bd & 8) BStr(b, "\\clbrdrl\\brdrs\\brdrw10");
        if (bd & 4) BStr(b, "\\clbrdrb\\brdrs\\brdrw10");
        if (bd & 2) BStr(b, "\\clbrdrr\\brdrs\\brdrw10");
        BFmt(b, "\\cellx%d", cum * 15);
    }
    BStr(b, "\\pard\\intbl\\plain\\f0");
    PutRuns(b, p, 1);
    BStr(b, "\\cell\\row\n");
}

int RtfSave(const QDoc *d, const wchar_t *path)
{
    Buf b;
    BInit(&b);

    g_ncolor = 1; g_colors[0] = 0;

    /* 1.2：先把全文档用到的颜色收齐，再写 colortbl */
    for (int pi = 0; pi < d->npar; pi++)
        for (int ri = 0; ri < d->paras[pi].nrun; ri++)
            if (d->paras[pi].runs[ri].kind == 0 && d->paras[pi].runs[ri].color)
                ColorIdx(d->paras[pi].runs[ri].color);

    BStr(&b, "{\\rtf1\\ansi\\ansicpg936\\deff0\\uc1\n");
    BStr(&b, "{\\fonttbl{\\f0\\fnil\\fcharset134 \\'cb\\'ce\\'cc\\'e5;}}\n");
    BStr(&b, "{\\colortbl;");
    for (int ci = 1; ci < g_ncolor; ci++)
        BFmt(&b, "\\red%d\\green%d\\blue%d;", (g_colors[ci] >> 16) & 0xFF,
             (g_colors[ci] >> 8) & 0xFF, g_colors[ci] & 0xFF);
    BStr(&b, "}\n");

    if (d->header[0])
    {
        BStr(&b, "{\\header\\pard\\qc\\plain\\f0\\fs21 ");
        for (int i = 0; d->header[i]; i++) PutChar(&b, d->header[i]);
        BStr(&b, "\\par}\n");
    }
    if (d->footer[0])
    {
        BStr(&b, "{\\footer\\pard\\qc\\plain\\f0\\fs21 ");
        for (int i = 0; d->footer[i]; i++) PutChar(&b, d->footer[i]);
        BStr(&b, "\\par}\n");
    }

    int i = 0;
    while (i < d->npar)
    {
        if (d->paras[i].inTable)
        {
            int t = d->paras[i].tbl;
            int j = i;
            while (j < d->npar && d->paras[j].inTable && d->paras[j].tbl == t) j++;
            for (int k = i; k < j; k++) PutTableRow(&b, d, k);
            i = j;
            continue;
        }

        const QPara *p = &d->paras[i];
        BStr(&b, "\\pard\\plain\\f0\\fs24");
        if (p->align == 1) BStr(&b, "\\qc");
        else if (p->align == 2) BStr(&b, "\\qr");
        else BStr(&b, "\\ql");
        if (p->line == 1) BStr(&b, "\\sl360\\slmult1");
        else if (p->line == 2) BStr(&b, "\\sl480\\slmult1");
        else BStr(&b, "\\sl240\\slmult1");
        if (p->indent) BStr(&b, "\\fi420");
        if (p->sb) BFmt(&b, "\\sb%d", p->sb * 20);
        if (p->sa) BFmt(&b, "\\sa%d", p->sa * 20);
        if (p->list == 1) BStr(&b, "\\li420\\fi-420{\\pntext\\f0 \\'B7\\tab}");
        else if (p->list == 2) BStr(&b, "\\li420\\fi-420");
        BCh(&b, ' ');
        PutRuns(&b, p, 0);
        BStr(&b, "\\par\n");
        i++;
    }

    BStr(&b, "}\n");

    HANDLE h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) { BFree(&b); return 0; }
    DWORD wr = 0;
    BOOL ok = WriteFile(h, b.p, (DWORD)b.n, &wr, NULL);
    DWORD need = (DWORD)b.n;
    CloseHandle(h);
    BFree(&b);
    return (ok && wr == need) ? 1 : 0;
}

/* ================= 读 ================= */

static int ReadAllW(const wchar_t *path, unsigned char **out, int *outn)
{
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    DWORD sz = GetFileSize(h, NULL);
    if (sz == INVALID_FILE_SIZE || sz == 0) { CloseHandle(h); return 0; }
    unsigned char *b = (unsigned char *)malloc(sz + 4);
    if (!b) { CloseHandle(h); return 0; }
    DWORD rd = 0;
    BOOL ok = ReadFile(h, b, sz, &rd, NULL);
    CloseHandle(h);
    if (!ok) { free(b); return 0; }
    b[rd] = 0; b[rd + 1] = 0;
    *out = b;
    *outn = (int)rd;
    return 1;
}

#define TR_MAXROW 64

typedef struct {
    const unsigned char *s;
    int n, i;
    QDoc *d;

    /* 字符状态 */
    int bold, under, size;
    int italic, vert;              /* 1.2 */
    unsigned int color;            /* 1.2，0 = 默认 */
    unsigned int palette[32];      /* 1.2：\colortbl 解析结果 */
    int npal;
    int uc, skipChars;

    /* 段落状态 */
    int align, line, indent, sb, sa, list;
    int parStart;

    int skip;              /* 整组跳过（\* 、\fonttbl 等） */
    int inTbl;
    int inPict;
    int pictJpg, pictW, pictH;

    wchar_t *run; int runn, runcap;
    wchar_t *cell; int celln, cellcap;

    unsigned char bybuf[4];
    int byn;

    unsigned char *pict; int pictn, pictcap;

    /* 表格累积 */
    int nrow, ncol;
    int colx[QTBL_MAXCOL];
    wchar_t *tcells[TR_MAXROW][QTBL_MAXCOL];
    int tlen[TR_MAXROW][QTBL_MAXCOL];
    unsigned char tborder[TR_MAXROW][QTBL_MAXCOL];
    int trowcells[TR_MAXROW];
    int curBorder;
    int inTblKept;         /* \pard 之后等待判定 */
} Rd;

static void Attach(Rd *r, wchar_t **arr, int *len, int *cap, wchar_t ch)
{
    if (*len + 1 >= *cap)
    {
        *cap = *cap ? *cap * 2 : 256;
        *arr = (wchar_t *)realloc(*arr, (size_t)(*cap) * sizeof(wchar_t));
    }
    (*arr)[(*len)++] = ch;
}

static void FlushBytes(Rd *r)
{
    if (!r->byn) return;
    wchar_t wb[8];
    int k = MultiByteToWideChar(936, 0, (const char *)r->bybuf, r->byn, wb, 8);
    r->byn = 0;
    for (int i = 0; i < k; i++)
    {
        if (r->skip) continue;
        if (r->inTbl) Attach(r, &r->cell, &r->celln, &r->cellcap, wb[i]);
        else Attach(r, &r->run, &r->runn, &r->runcap, wb[i]);
    }
}

static void FlushRun(Rd *r)
{
    if (r->runn > 0)
    {
        r->d->curItalic = r->italic;
        r->d->curVert = r->vert;
        r->d->curColor = r->color;
        QDocInsert(r->d, r->run, r->runn, r->size, r->bold, r->under);
        r->runn = 0;
    }
}

static void PutChRaw(Rd *r, wchar_t ch)
{
    if (r->skip) return;
    if (r->inTbl) Attach(r, &r->cell, &r->celln, &r->cellcap, ch);
    else Attach(r, &r->run, &r->runn, &r->runcap, ch);
}

static void PutCh(Rd *r, wchar_t ch)
{
    if (r->skip) return;
    if (r->skipChars > 0) { r->skipChars--; return; }
    FlushRun(r);
    PutChRaw(r, ch);
}

/* ---- 表格 ---- */

static void FreeTable(Rd *r)
{
    for (int i = 0; i < TR_MAXROW; i++)
    {
        for (int j = 0; j < QTBL_MAXCOL; j++)
        {
            free(r->tcells[i][j]);
            r->tcells[i][j] = NULL;
            r->tlen[i][j] = 0;
            r->tborder[i][j] = 0;
        }
        r->trowcells[i] = 0;
    }
    r->nrow = 0;
    r->ncol = 0;
}

static void FlushTable(Rd *r)
{
    if (r->nrow <= 0 || r->ncol <= 0) { FreeTable(r); return; }

    int rows = r->nrow, cols = r->ncol;
    int p, o;
    QDocLocate(r->d, r->d->pos, &p, &o);

    int tid = QDocInsertTable(r->d, rows, cols);
    if (tid < 0) { FreeTable(r); return; }

    int first = p + 1;
    wchar_t line[8192];
    for (int rr = 0; rr < rows; rr++)
    {
        int ln = 0;
        int cnt = r->trowcells[rr];
        for (int cc = 0; cc < cnt; cc++)
        {
            if (cc) line[ln++] = QCELL_CH;
            for (int t = 0; t < r->tlen[rr][cc] && ln < 8000; t++) line[ln++] = r->tcells[rr][cc][t];
        }
        QDocRowSetText(r->d, first + rr, line, ln);
    }

    QTable *tb = &r->d->tbls[tid];
    int prev = 0;
    for (int c = 0; c < cols; c++)
    {
        int px = (r->colx[c] - prev) * 96 / 1440;
        if (px < 24) px = 24;
        tb->colw[c] = px;
        prev = r->colx[c];
    }

    for (int rr = 0; rr < rows; rr++)
        for (int cc = 0; cc < r->trowcells[rr]; cc++)
            if (r->tborder[rr][cc]) QDocTableBorder(r->d, first + rr, cc, r->tborder[rr][cc], 1);

    int after = first + rows;
    if (after < r->d->npar) r->d->pos = r->d->anchor = QDocOffset(r->d, after, 0);

    FreeTable(r);
}

static void StartRow(Rd *r)
{
    if (r->nrow >= TR_MAXROW) return;
    r->trowcells[r->nrow] = 0;
    r->ncol = 0;
    r->celln = 0;
    r->curBorder = 0;
}

static void EndCell(Rd *r)
{
    if (r->nrow >= TR_MAXROW) { r->celln = 0; return; }
    int rr = r->nrow, cc = r->trowcells[rr];
    if (cc < QTBL_MAXCOL)
    {
        int len = r->celln;
        wchar_t *copy = (wchar_t *)malloc((size_t)(len + 1) * sizeof(wchar_t));
        if (copy)
        {
            for (int i = 0; i < len; i++) copy[i] = r->cell[i];
            copy[len] = 0;
        }
        free(r->tcells[rr][cc]);
        r->tcells[rr][cc] = copy;
        r->tlen[rr][cc] = len;
        r->tborder[rr][cc] = (unsigned char)r->curBorder;
        r->trowcells[rr] = cc + 1;
    }
    r->celln = 0;
    r->curBorder = 0;
}

static void EndRow(Rd *r)
{
    if (r->nrow < TR_MAXROW) r->nrow++;
    r->curBorder = 0;
    r->celln = 0;
    if (r->nrow < TR_MAXROW) r->trowcells[r->nrow] = 0;
}

/* ---- 段落属性 ---- */

static void ApplyPara(Rd *r)
{
    int from = r->parStart, to = r->d->pos;
    QDocSetParaAttr(r->d, from, to, 0, r->align);
    QDocSetParaAttr(r->d, from, to, 1, r->line);
    QDocSetParaAttr(r->d, from, to, 2, r->indent);
    QDocSetSpacing(r->d, from, to, r->sb, r->sa);
    if (r->list) QDocSetList(r->d, from, to, r->list);
}

static void EndPara(Rd *r)
{
    if (r->inTbl) { PutChRaw(r, L' '); return; }
    if (r->nrow > 0) FlushTable(r);
    FlushRun(r);
    ApplyPara(r);
    QDocSplitPara(r->d);
    r->parStart = r->d->pos;
}

/* ---- 图片 ---- */

static void AddPictByte(Rd *r, unsigned char v)
{
    if (r->pictn + 1 >= r->pictcap)
    {
        r->pictcap = r->pictcap ? r->pictcap * 2 : 4096;
        r->pict = (unsigned char *)realloc(r->pict, (size_t)r->pictcap);
    }
    r->pict[r->pictn++] = v;
}

static void FinishPict(Rd *r)
{
    if (r->pictn > 8)
    {
        wchar_t tmp[MAX_PATH];
        GetTempPathW(MAX_PATH - 32, tmp);
        lstrcatW(tmp, L"qo-rtf-img.tmp");
        HANDLE h = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
        if (h != INVALID_HANDLE_VALUE)
        {
            DWORD wr = 0;
            WriteFile(h, r->pict, (DWORD)r->pictn, &wr, NULL);
            CloseHandle(h);
            int w = r->pictW > 0 ? r->pictW : 200;
            int hh = r->pictH > 0 ? r->pictH : 200;
            FlushRun(r);
            QDocInsertImage(r->d, tmp, w, hh);
            DeleteFileW(tmp);
        }
    }
    r->pictn = 0;
    r->inPict = 0;
    r->pictJpg = 0;
    r->pictW = r->pictH = 0;
}

/* ---- 组内文本（页眉页脚用简化提取） ---- */

static int ReadGroupText(Rd *r, wchar_t *out, int cap)
{
    int depth = 1, n = 0;
    unsigned char bb[4];
    int bn = 0;

    while (r->i < r->n && depth > 0)
    {
        unsigned char c = r->s[r->i];
        if (c == '{') { depth++; r->i++; continue; }
        if (c == '}') { if (depth == 1) break; depth--; r->i++; continue; }
        if (c == '\\')
        {
            r->i++;
            if (r->i >= r->n) break;
            c = r->s[r->i];
            if (c == '\'')
            {
                r->i++;
                int v = 0;
                for (int k = 0; k < 2 && r->i < r->n; k++)
                {
                    unsigned char d = r->s[r->i];
                    v <<= 4;
                    if (d >= '0' && d <= '9') v |= d - '0';
                    else if (d >= 'a' && d <= 'f') v |= d - 'a' + 10;
                    else if (d >= 'A' && d <= 'F') v |= d - 'A' + 10;
                    r->i++;
                }
                if (bn < 4) bb[bn++] = (unsigned char)v;
                if (bn >= 2)
                {
                    wchar_t wb[4];
                    int k2 = MultiByteToWideChar(936, 0, (const char *)bb, bn, wb, 4);
                    for (int q = 0; q < k2 && n < cap - 1; q++) out[n++] = wb[q];
                    bn = 0;
                }
                continue;
            }
            if (c == '\\' || c == '{' || c == '}')
            {
                if (n < cap - 1) out[n++] = (wchar_t)c;
                r->i++;
                continue;
            }
            char name[32];
            int nl = 0;
            while (r->i < r->n && isalpha(r->s[r->i]) && nl < 31) name[nl++] = (char)r->s[r->i++];
            name[nl] = 0;
            int param = 0, neg = 0, hp = 0;
            if (r->i < r->n && r->s[r->i] == '-') { neg = 1; r->i++; }
            while (r->i < r->n && r->s[r->i] >= '0' && r->s[r->i] <= '9')
            {
                hp = 1;
                param = param * 10 + (r->s[r->i] - '0');
                r->i++;
            }
            if (neg) param = -param;
            if (r->i < r->n && r->s[r->i] == ' ') r->i++;
            if (!strcmp(name, "u") && hp)
            {
                int v = param;
                if (v > 32767) v -= 65536;
                if (n < cap - 1) out[n++] = (wchar_t)(v & 0xFFFF);
            }
            else if (!strcmp(name, "tab"))
            {
                if (n < cap - 1) out[n++] = L'\t';
            }
            (void)hp;
            continue;
        }
        bn = 0;
        if (n < cap - 1) out[n++] = (wchar_t)c;
        r->i++;
    }
    out[n] = 0;
    return n;
}

/* 1.2：解析 {\colortbl;\redR\greenG\blueB;...}，最多 32 色。
   r->i 指向组内第一个字符，一直读到配对的 '}'。 */
static void ParseColorTbl(Rd *r)
{
    int depth = 1;
    int cr = 0, cg = 0, cb = 0;
    r->npal = 0;
    while (r->i < r->n && depth > 0)
    {
        unsigned char c = r->s[r->i];
        if (c == '{') { depth++; r->i++; continue; }
        if (c == '}') { if (depth == 1) break; depth--; r->i++; continue; }
        if (c == '\\')
        {
            char w[32];
            int k = 0;
            r->i++;
            while (r->i < r->n && k < 31 &&
                   ((r->s[r->i] >= 'a' && r->s[r->i] <= 'z') ||
                    (r->s[r->i] >= 'A' && r->s[r->i] <= 'Z')))
                w[k++] = (char)r->s[r->i++];
            w[k] = 0;
            int neg = 0, v = 0, has = 0;
            if (r->i < r->n && r->s[r->i] == '-') { neg = 1; r->i++; }
            while (r->i < r->n && r->s[r->i] >= '0' && r->s[r->i] <= '9')
            { v = v * 10 + (r->s[r->i] - '0'); r->i++; has = 1; }
            if (r->i < r->n && r->s[r->i] == ' ') r->i++;
            if (!strcmp(w, "red") && has) cr = neg ? 0 : v;
            else if (!strcmp(w, "green") && has) cg = neg ? 0 : v;
            else if (!strcmp(w, "blue") && has) cb = neg ? 0 : v;
            continue;
        }
        if (c == ';')
        {
            if (r->npal < 32)
                r->palette[r->npal++] = ((unsigned)cr << 16) | ((unsigned)cg << 8) | (unsigned)cb;
            cr = cg = cb = 0;
            r->i++;
            continue;
        }
        r->i++;
    }
}

/* ---- 控制字 ---- */

static void HandleWord(Rd *r, const char *w, int hp, int v)
{
    if (!strcmp(w, "fonttbl") || !strcmp(w, "colortbl") || !strcmp(w, "stylesheet") ||
        !strcmp(w, "info") || !strcmp(w, "pict") == 0)
    {
        /* 占位，具体在下面逐条处理 */
    }

    if (!strcmp(w, "colortbl")) { ParseColorTbl(r); r->skip = 1; return; }

    if (!strcmp(w, "fonttbl") || !strcmp(w, "stylesheet") ||
        !strcmp(w, "info") || !strcmp(w, "listtable") || !strcmp(w, "listoverridetable") ||
        !strcmp(w, "xmlnstbl") || !strcmp(w, "generator") || !strcmp(w, "fldinst") ||
        !strcmp(w, "datastore") || !strcmp(w, "themedata") || !strcmp(w, "colorschememapping")
        || !strcmp(w, "latentstyles") || !strcmp(w, "rsidtbl"))
    {
        r->skip = 1;
        return;
    }

    if (!strcmp(w, "pict")) { r->inPict = 1; r->pictn = 0; return; }
    if (!strcmp(w, "pngblip")) { r->pictJpg = 0; return; }
    if (!strcmp(w, "jpegblip")) { r->pictJpg = 1; return; }
    if (!strcmp(w, "picw") && hp) { r->pictW = v * 96 / 1440; return; }
    if (!strcmp(w, "pich") && hp) { r->pictH = v * 96 / 1440; return; }
    if (!strcmp(w, "picwgoal") && hp) { r->pictW = v * 96 / 1440; return; }
    if (!strcmp(w, "pichgoal") && hp) { r->pictH = v * 96 / 1440; return; }

    if (!strcmp(w, "header") || !strcmp(w, "footer"))
    {
        wchar_t tmp[512];
        int n = ReadGroupText(r, tmp, 512);
        if (n > 0)
        {
            wchar_t *dst = (w[1] == 'e') ? r->d->header : r->d->footer;
            lstrcpynW(dst, tmp, 256);
        }
        return;
    }

    if (!strcmp(w, "par")) { EndPara(r); return; }
    if (!strcmp(w, "pard"))
    {
        r->align = 0; r->line = 0; r->indent = 0; r->sb = 0; r->sa = 0; r->list = 0;
        r->inTbl = 0;
        return;
    }
    if (!strcmp(w, "plain")) {
        FlushRun(r);
        r->bold = 0; r->under = 0; r->italic = 0; r->vert = 0; r->color = 0;
        return;
    }

    if (!strcmp(w, "b")) { FlushRun(r); r->bold = hp ? (v != 0) : 1; return; }
    if (!strcmp(w, "b0")) { FlushRun(r); r->bold = 0; return; }
    if (!strcmp(w, "ul")) { FlushRun(r); r->under = hp ? (v != 0) : 1; return; }
    if (!strcmp(w, "ulnone")) { FlushRun(r); r->under = 0; return; }
    if (!strcmp(w, "i")) { FlushRun(r); r->italic = hp ? (v != 0) : 1; return; }
    if (!strcmp(w, "i0")) { FlushRun(r); r->italic = 0; return; }
    if (!strcmp(w, "super")) { FlushRun(r); r->vert = 1; return; }
    if (!strcmp(w, "sub")) { FlushRun(r); r->vert = -1; return; }
    if (!strcmp(w, "nosupersub")) { FlushRun(r); r->vert = 0; return; }
    if (!strcmp(w, "cf") && hp)
    {
        FlushRun(r);
        if (v >= 0 && v < r->npal) r->color = r->palette[v];
        return;
    }
    if (!strcmp(w, "cf0")) { FlushRun(r); r->color = 0; return; }

    if (!strcmp(w, "fs") && hp) { FlushRun(r); if (v > 0) r->size = v / 2; return; }
    if (!strcmp(w, "f") && hp) return;

    if (!strcmp(w, "ql")) { r->align = 0; return; }
    if (!strcmp(w, "qc")) { r->align = 1; return; }
    if (!strcmp(w, "qr")) { r->align = 2; return; }
    if (!strcmp(w, "qj")) { r->align = 0; return; }

    if (!strcmp(w, "sl") && hp)
    {
        if (v >= 470) r->line = 2;
        else if (v >= 350) r->line = 1;
        else r->line = 0;
        return;
    }
    if (!strcmp(w, "slmult")) return;
    if (!strcmp(w, "fi") && hp) { if (v > 200) r->indent = 1; return; }
    if (!strcmp(w, "li")) return;
    if (!strcmp(w, "ri")) return;
    if (!strcmp(w, "sb") && hp) { r->sb = v / 20; return; }
    if (!strcmp(w, "sa") && hp) { r->sa = v / 20; return; }

    if (!strcmp(w, "intbl")) { r->inTbl = 1; return; }
    if (!strcmp(w, "trowd")) { StartRow(r); return; }
    if (!strcmp(w, "cellx") && hp)
    {
        if (r->ncol < QTBL_MAXCOL) r->colx[r->ncol++] = v;
        return;
    }
    if (!strcmp(w, "cell")) { EndCell(r); return; }
    if (!strcmp(w, "row")) { EndRow(r); return; }

    if (!strcmp(w, "clbrdrt")) { r->curBorder |= 1; return; }
    if (!strcmp(w, "clbrdrr")) { r->curBorder |= 2; return; }
    if (!strcmp(w, "clbrdrb")) { r->curBorder |= 4; return; }
    if (!strcmp(w, "clbrdrl")) { r->curBorder |= 8; return; }
    if (!strcmp(w, "brdrs") || !strcmp(w, "brdrw") || !strcmp(w, "brsp") ||
        !strcmp(w, "clmgf") || !strcmp(w, "clmrg") || !strcmp(w, "trgaph") || !strcmp(w, "trleft"))
        return;

    if (!strcmp(w, "uc") && hp) { r->uc = v; return; }
    if (!strcmp(w, "u") && hp)
    {
        int n = v;
        if (n > 32767) n -= 65536;
        PutChRaw(r, (wchar_t)(n & 0xFFFF));
        r->skipChars = r->uc;
        return;
    }
    if (!strcmp(w, "tab")) { PutCh(r, L'\t'); return; }
    if (!strcmp(w, "line")) { PutCh(r, L'\n'); return; }
    if (!strcmp(w, "page")) { return; }
    if (!strcmp(w, "bullet"))
    {
        if (r->inTbl) return;
        PutChRaw(r, L'\x00B7');
        return;
    }
    if (!strcmp(w, "pntext") || !strcmp(w, "listtext")) { r->skip = 0; return; }
    if (!strcmp(w, "ansi") || !strcmp(w, "ansicpg") || !strcmp(w, "deff") ||
        !strcmp(w, "deftab") || !strcmp(w, "widowctrl") || !strcmp(w, "ftnbj") ||
        !strcmp(w, "aenddoc") || !strcmp(w, "viewkind") || !strcmp(w, "viewscale") ||
        !strcmp(w, "paperw") || !strcmp(w, "paperh") || !strcmp(w, "margl") ||
        !strcmp(w, "margr") || !strcmp(w, "margt") || !strcmp(w, "margb") ||
        !strcmp(w, "fcharset") || !strcmp(w, "fnil") || !strcmp(w, "froman") ||
        !strcmp(w, "fswiss") || !strcmp(w, "red") || !strcmp(w, "green") ||
        !strcmp(w, "blue") || !strcmp(w, "cf") || !strcmp(w, "cb") || !strcmp(w, "highlight"))
        return;
}

static void ParseGroup(Rd *r);

static void ParseCtrl(Rd *r)
{
    r->i++;                                  /* 吃掉反斜杠 */
    if (r->i >= r->n) return;

    unsigned char c = r->s[r->i];

    if (c == '\'')
    {
        r->i++;
        int v = 0;
        for (int k = 0; k < 2 && r->i < r->n; k++)
        {
            unsigned char d = r->s[r->i];
            v <<= 4;
            if (d >= '0' && d <= '9') v |= d - '0';
            else if (d >= 'a' && d <= 'f') v |= d - 'a' + 10;
            else if (d >= 'A' && d <= 'F') v |= d - 'A' + 10;
            r->i++;
        }
        if (r->inPict) return;
        if (r->byn < 4) r->bybuf[r->byn++] = (unsigned char)v;
        if (r->byn >= 2 || (r->bybuf[0] > 0 && r->bybuf[0] < 0x81))
        {
            FlushBytes(r);
        }
        return;
    }
    if (c == '*') { r->i++; r->skip = 1; return; }
    if (c == '\\' || c == '{' || c == '}')
    {
        FlushBytes(r);
        PutCh(r, (wchar_t)c);
        r->i++;
        return;
    }
    if (c == '~') { r->i++; PutCh(r, (wchar_t)0xA0); return; }
    if (c == '-') { r->i++; return; }
    if (c == '_') { r->i++; PutCh(r, (wchar_t)0x2011); return; }
    if (c == '\n' || c == '\r') { r->i++; return; }

    char name[32];
    int nl = 0;
    while (r->i < r->n && isalpha(r->s[r->i]) && nl < 31) name[nl++] = (char)r->s[r->i++];
    name[nl] = 0;

    int hp = 0, v = 0, neg = 0;
    if (r->i < r->n && r->s[r->i] == '-') { neg = 1; r->i++; }
    while (r->i < r->n && r->s[r->i] >= '0' && r->s[r->i] <= '9')
    {
        hp = 1;
        v = v * 10 + (r->s[r->i] - '0');
        r->i++;
    }
    if (neg) v = -v;
    if (r->i < r->n && r->s[r->i] == ' ') r->i++;

    FlushBytes(r);
    if (nl > 0) HandleWord(r, name, hp, v);
}

static void ParseGroup(Rd *r)
{
    int sBold = r->bold, sUnder = r->under, sSize = r->size;
    int sItalic = r->italic, sVert = r->vert;
    unsigned int sColor = r->color;
    int sAlign = r->align, sLine = r->line, sIndent = r->indent, sSb = r->sb, sSa = r->sa, sList = r->list;
    int sSkip = r->skip, sInTbl = r->inTbl, sUc = r->uc, sPict = r->inPict;

    while (r->i < r->n)
    {
        unsigned char c = r->s[r->i];

        if (c == '{')
        {
            FlushBytes(r);
            r->i++;
            ParseGroup(r);
            continue;
        }
        if (c == '}')
        {
            FlushBytes(r);
            r->i++;
            break;
        }
        if (c == '\\') { ParseCtrl(r); continue; }

        if (r->inPict)
        {
            if (isxdigit(c))
            {
                int v = 0;
                for (int k = 0; k < 2 && r->i < r->n && isxdigit(r->s[r->i]); k++)
                {
                    unsigned char d = r->s[r->i];
                    v <<= 4;
                    if (d >= '0' && d <= '9') v |= d - '0';
                    else if (d >= 'a' && d <= 'f') v |= d - 'a' + 10;
                    else v |= d - 'A' + 10;
                    r->i++;
                }
                AddPictByte(r, (unsigned char)v);
            }
            else r->i++;
            continue;
        }

        if (c == '\r' || c == '\n') { r->i++; continue; }

        if (c < 128)
        {
            FlushBytes(r);
            /* 表格结束判定：已经在普通段落状态却有行在攒 */
            if (r->nrow > 0 && !r->inTbl) FlushTable(r);
            PutCh(r, (wchar_t)c);
            r->i++;
        }
        else
        {
            /* 裸字节：按 GBK 累积 */
            r->bybuf[r->byn++] = c;
            r->i++;
            if (r->byn >= 2) FlushBytes(r);
        }
    }

    FlushBytes(r);
    FlushRun(r);

    if (r->inPict && !sPict) FinishPict(r);

    r->bold = sBold; r->under = sUnder; r->size = sSize;
    r->italic = sItalic; r->vert = sVert; r->color = sColor;
    r->align = sAlign; r->line = sLine; r->indent = sIndent;
    r->sb = sSb; r->sa = sSa; r->list = sList;
    r->skip = sSkip; r->inTbl = sInTbl; r->uc = sUc;
    if (sPict) r->inPict = 1;
}

int RtfLoad(QDoc *d, const wchar_t *path)
{
    unsigned char *b = NULL;
    int n = 0;
    if (!ReadAllW(path, &b, &n))
    {
        /* 0 字节的 .rtf（新建空文件改后缀）当空白文档，别直接报不支持 */
        HANDLE h0 = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        if (h0 == INVALID_HANDLE_VALUE) return 0;
        DWORD sz0 = GetFileSize(h0, NULL);
        CloseHandle(h0);
        if (sz0 != 0) return 0;
        QDocClear(d);
        return 1;
    }

    Rd r;
    memset(&r, 0, sizeof(r));
    r.s = b;
    r.n = n;
    r.i = 0;
    r.d = d;
    r.size = 12;
    r.uc = 1;

    QDocClear(d);
    d->header[0] = 0;
    d->footer[0] = 0;

    ParseGroup(&r);

    if (r.nrow > 0) { r.inTbl = 0; FlushTable(&r); }
    FlushRun(&r);

    free(r.run);
    free(r.cell);
    free(r.pict);
    free(b);

    /* 去掉文档末尾那段多余的空段 */
    if (d->npar > 1)
    {
        QPara *last = &d->paras[d->npar - 1];
        if (!last->inTable && QDocParaLen(d, d->npar - 1) == 0) d->npar--;
    }

    return d->npar > 0 ? 1 : 0;
}
