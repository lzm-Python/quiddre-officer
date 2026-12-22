/*
 * more.c - Office 同族的冷门格式（2.0）
 *
 * 四种来源：
 *   .xml   Word 2003 WordprocessingML / Excel 2003 SpreadsheetML（靠根元素分辨）
 *   .mht   .mhtml 单文件网页（MIME 多部分里挑 text/html，还原成 HTML 再走 HtmlLoad）
 *   .fodt  .fods  .fodp  flat ODF：整份 XML 一个文件，直接喂 ODF 的 body 解析
 *
 * 只做读，不做写：这些格式的写侧各有各的怪癖，宁可不支持，也不产出坏文件。
 */
#include "more.h"
#include "odf.h"
#include "html.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

/* ================= 小工具 ================= */

static char *ReadAll(const wchar_t *path, int *outLen)
{
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    DWORD sz = GetFileSize(h, NULL);
    if (sz == INVALID_FILE_SIZE || sz == 0 || sz > 200u * 1024u * 1024u) { CloseHandle(h); return NULL; }
    char *b = (char *)malloc((size_t)sz + 4);
    if (!b) { CloseHandle(h); return NULL; }
    DWORD rd = 0;
    BOOL ok = ReadFile(h, b, sz, &rd, NULL);
    CloseHandle(h);
    if (!ok || rd == 0) { free(b); return NULL; }
    b[rd] = 0; b[rd + 1] = 0; b[rd + 2] = 0; b[rd + 3] = 0;
    *outLen = (int)rd;
    return b;
}

static int WriteAll(const wchar_t *path, const char *b, int n)
{
    HANDLE h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    DWORD wr = 0;
    BOOL ok = WriteFile(h, b, (DWORD)n, &wr, NULL);
    CloseHandle(h);
    return ok && (int)wr == n;
}

/* 标签名匹配：lt 指向 '<'，gt 指向 '>'；closing 返回是否 </x> */
static int IsTag(const char *lt, const char *gt, const char *name, int *closing)
{
    const char *q = lt + 1;
    if (closing) *closing = 0;
    if (q < gt && *q == '/') { if (closing) *closing = 1; q++; }
    if (!closing) { /* 向后兼容：不需要区分时也判掉闭合标签 */ }
    int nl = (int)strlen(name);
    if (gt - q < nl) return 0;
    if (memcmp(q, name, (size_t)nl) != 0) return 0;
    if (q + nl == gt) return 1;
    {
        char c = q[nl];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '/' || c == '>') return 1;
    }
    return 0;
}

/* 取属性值：name 不含 = 与引号，如 "w:val" */
static int AttrOf(const char *lt, const char *gt, const char *name, char *out, int cap)
{
    int nl = (int)strlen(name);
    const char *q = lt;
    if (cap <= 0) return 0;
    out[0] = 0;
    while (q + nl + 1 < gt)
    {
        const char *h = (const char *)memchr(q, name[0], (size_t)(gt - q));
        if (!h) return 0;
        if ((h == lt || h[-1] == ' ' || h[-1] == '\t' || h[-1] == '\r' || h[-1] == '\n') &&
            memcmp(h, name, (size_t)nl) == 0 && h[nl] == '=')
        {
            const char *v = h + nl + 1;
            char qc = ' ';
            if (v < gt && (*v == '"' || *v == '\'')) { qc = *v; v++; }
            const char *e = v;
            while (e < gt)
            {
                if (qc == ' ') { if (*e == ' ' || *e == '/' || *e == '>') break; }
                else if (*e == qc) break;
                e++;
            }
            int len = (int)(e - v);
            if (len < 0) len = 0;
            if (len >= cap) len = cap - 1;
            memcpy(out, v, (size_t)len);
            out[len] = 0;
            return 1;
        }
        q = h + 1;
    }
    return 0;
}

/* XML 实体反转义，UTF-8 → wchar_t，返回字数 */
static int Unesc(const char *s, int n, wchar_t *out, int cap)
{
    int i = 0, o = 0;
    while (i < n && o < cap - 1)
    {
        if (s[i] != '&')
        {
            /* 普通字节：攒一段再转 */
            int st = i;
            while (i < n && s[i] != '&') i++;
            int k = MultiByteToWideChar(CP_UTF8, 0, s + st, i - st, out + o, cap - 1 - o);
            if (k > 0) o += k;
            continue;
        }
        {
            const char *semi = (const char *)memchr(s + i, ';', (size_t)(n - i < 12 ? n - i : 12));
            if (!semi)
            {
                if (o < cap - 1) out[o++] = L'&';
                i++;
                continue;
            }
            int el = (int)(semi - (s + i + 1));
            const char *e = s + i + 1;
            wchar_t ch = 0;
            int have = 1;
            if (el == 3 && !memcmp(e, "amp", 3)) ch = L'&';
            else if (el == 2 && !memcmp(e, "lt", 2)) ch = L'<';
            else if (el == 2 && !memcmp(e, "gt", 2)) ch = L'>';
            else if (el == 4 && !memcmp(e, "quot", 4)) ch = L'"';
            else if (el == 4 && !memcmp(e, "apos", 4)) ch = L'\'';
            else if (el == 4 && !memcmp(e, "nbsp", 4)) ch = L' ';
            else if (el > 1 && e[0] == '#')
            {
                long v = 0;
                int j = 1, hex = 0;
                if (e[1] == 'x' || e[1] == 'X') { hex = 1; j = 2; }
                for (; j < el; j++)
                {
                    char c = e[j];
                    int d;
                    if (c >= '0' && c <= '9') d = c - '0';
                    else if (hex && c >= 'a' && c <= 'f') d = c - 'a' + 10;
                    else if (hex && c >= 'A' && c <= 'F') d = c - 'A' + 10;
                    else { have = 0; break; }
                    v = v * (hex ? 16 : 10) + d;
                    if (v > 0x10FFFF) { have = 0; break; }
                }
                if (have) ch = (wchar_t)v;
            }
            else have = 0;
            if (have && ch) out[o++] = ch;
            i = (int)(semi - s) + 1;
        }
    }
    out[o] = 0;
    return o;
}

/* 收尾上一段、开一段新的（与 md.c 同一套走法） */
static void NextPara(QDoc *d, int *first)
{
    if (*first) { *first = 0; return; }
    int last = d->npar - 1;
    if (last < 0) return;
    d->pos = d->anchor = QDocOffset(d, last, d->paras[last].len);
    QDocSplitPara(d);
}

static int HeadingSize(int lvl)
{
    static const int t[6] = { 22, 18, 16, 14, 13, 12 };
    if (lvl < 0) lvl = 0;
    if (lvl > 5) lvl = 5;
    return t[lvl];
}

/* ================= .xml 探测 ================= */

int XmlProbe(const wchar_t *path)
{
    int n = 0;
    char *x = ReadAll(path, &n);
    int k = 0;
    if (!x) return 0;
    if (strstr(x, "word/2003/wordml") || strstr(x, "w:wordDocument")) k = 1;
    else if (strstr(x, "office:spreadsheet") || strstr(x, "ss:Workbook")) k = 2;
    free(x);
    return k;
}

/* ================= Word 2003 XML ================= */

int WmlLoad(QDoc *d, const wchar_t *path)
{
    int n = 0;
    char *x = ReadAll(path, &n);
    if (!x) return 0;
    if (!strstr(x, "word/2003/wordml") && !strstr(x, "w:wordDocument")) { free(x); return 0; }

    QDocClear(d);
    const char *p = x, *end = x + n;
    int first = 1, par = -1, inT = 0, inRpr = 0;
    int b = 0, it = 0, sz = 12, align = 0, lvl = -1;
    int inTbl = 0, tcFirst = 1;
    wchar_t tmp[8192];

    while (p < end)
    {
        const char *lt = (const char *)memchr(p, '<', (size_t)(end - p));
        if (!lt) break;

        /* <w:t> 与下一个标签之间的就是正文 */
        if (inT && lt > p)
        {
            int k = Unesc(p, (int)(lt - p), tmp, 8192);
            if (k > 0)
            {
                if (par < 0) { NextPara(d, &first); par = d->npar - 1; }
                d->curSize = sz;
                d->curBold = b;
                d->curItalic = it;
                d->curUnder = 0;
                QDocInsert(d, tmp, k, sz, b, 0);
            }
        }

        const char *gt = (const char *)memchr(lt, '>', (size_t)(end - lt));
        if (!gt) break;

        int cl = 0;
        if (IsTag(lt, gt, "w:t", &cl)) { inT = !cl; p = gt + 1; continue; }

        if (IsTag(lt, gt, "w:p", &cl))
        {
            if (!cl)
            {
                NextPara(d, &first);
                par = d->npar - 1;
                b = 0; it = 0; sz = 12; align = 0; lvl = -1;
            }
            else if (par >= 0 && par < d->npar)
            {
                QPara *q = &d->paras[par];
                q->align = align;
                if (lvl >= 0) { q->sb = 8; q->sa = 4; }
                if (q->len == 0)
                {
                    d->curSize = sz;
                    d->curBold = b;
                    d->curItalic = it;
                    QDocInsert(d, L" ", 1, sz, b, 0);
                }
                par = -1;
            }
            p = gt + 1;
            continue;
        }

        if (IsTag(lt, gt, "w:rPr", &cl)) { inRpr = !cl; p = gt + 1; continue; }

        if (IsTag(lt, gt, "w:b", NULL))
        {
            char v[16];
            b = 1;
            if (AttrOf(lt, gt, "w:val", v, sizeof(v)) && (v[0] == '0' || v[0] == 'f')) b = 0;
            p = gt + 1;
            continue;
        }
        if (IsTag(lt, gt, "w:i", NULL))
        {
            char v[16];
            it = 1;
            if (AttrOf(lt, gt, "w:val", v, sizeof(v)) && (v[0] == '0' || v[0] == 'f')) it = 0;
            p = gt + 1;
            continue;
        }
        if (IsTag(lt, gt, "w:sz", NULL))
        {
            char v[16];
            if (AttrOf(lt, gt, "w:val", v, sizeof(v)))
            {
                int h = atoi(v);
                if (h > 0) sz = h / 2;
            }
            p = gt + 1;
            continue;
        }
        if (IsTag(lt, gt, "w:jc", NULL))
        {
            char v[24];
            if (AttrOf(lt, gt, "w:val", v, sizeof(v)))
            {
                if (!strcmp(v, "center")) align = 1;
                else if (!strcmp(v, "right") || !strcmp(v, "end")) align = 2;
                else align = 0;
            }
            p = gt + 1;
            continue;
        }
        if (IsTag(lt, gt, "w:pStyle", NULL))
        {
            char v[48];
            if (AttrOf(lt, gt, "w:val", v, sizeof(v)))
            {
                int L = 0;
                if (!strncmp(v, "Heading", 7) || !strncmp(v, "heading", 7)) L = atoi(v + 7);
                if (L >= 1) { lvl = L - 1; sz = HeadingSize(lvl); b = 1; }
                else if (!strcmp(v, "Title")) { lvl = 0; sz = 26; b = 1; }
            }
            p = gt + 1;
            continue;
        }
        if (IsTag(lt, gt, "w:outlineLvl", NULL))
        {
            char v[16];
            if (AttrOf(lt, gt, "w:val", v, sizeof(v)))
            {
                int L = atoi(v);
                if (L >= 0 && L <= 8) { lvl = L; sz = HeadingSize(L); b = 1; }
            }
            p = gt + 1;
            continue;
        }
        if (IsTag(lt, gt, "w:tbl", &cl)) { inTbl = !cl ? inTbl + 1 : inTbl - 1; if (inTbl < 0) inTbl = 0; p = gt + 1; continue; }
        if (IsTag(lt, gt, "w:tr", NULL)) { tcFirst = 1; p = gt + 1; continue; }
        if (IsTag(lt, gt, "w:tc", &cl))
        {
            if (!cl)
            {
                if (inTbl && !tcFirst)
                {
                    if (par < 0) { NextPara(d, &first); par = d->npar - 1; }
                    d->curSize = sz;
                    d->curBold = 0;
                    d->curItalic = 0;
                    QDocInsert(d, L"  |  ", 5, sz, 0, 0);
                }
                tcFirst = 0;
            }
            p = gt + 1;
            continue;
        }

        p = gt + 1;
    }

    free(x);
    if (d->npar > 0)
    {
        d->pos = d->anchor = 0;
        d->curSize = 12;
        d->curBold = 0;
        d->curItalic = 0;
    }
    return 1;
}

/* ================= Excel 2003 XML ================= */

int SpmlLoad(QRef *s, const wchar_t *path)
{
    int n = 0;
    char *x = ReadAll(path, &n);
    if (!x) return 0;
    if (!strstr(x, "office:spreadsheet") && !strstr(x, "ss:Workbook")) { free(x); return 0; }

    /* 第一遍：数行与最长列（只认第一张 Worksheet） */
    int maxRow = 1, maxCol = 1, row = -1, col = -1, seenSheet = 0;
    {
        const char *p = x, *end = x + n;
        while (p < end)
        {
            const char *lt = (const char *)memchr(p, '<', (size_t)(end - p));
            if (!lt) break;
            const char *gt = (const char *)memchr(lt, '>', (size_t)(end - lt));
            if (!gt) break;
            int cl = 0;
            if (IsTag(lt, gt, "Worksheet", &cl))
            {
                if (cl) break;
                if (seenSheet) break;
                seenSheet = 1;
                p = gt + 1;
                continue;
            }
            if (!seenSheet) { p = gt + 1; continue; }
            if (IsTag(lt, gt, "Row", &cl) && !cl) { row++; col = -1; if (row + 1 > maxRow) maxRow = row + 1; }
            else if (IsTag(lt, gt, "Cell", &cl) && !cl)
            {
                char v[24];
                if (AttrOf(lt, gt, "ss:Index", v, sizeof(v))) col = atoi(v) - 1;
                else col++;
                if (col + 1 > maxCol) maxCol = col + 1;
            }
            p = gt + 1;
        }
    }
    if (maxRow < 1) maxRow = 1;
    if (maxCol < 1) maxCol = 1;
    if (maxRow > 20000) maxRow = 20000;
    if (maxCol > QREF_MAXCOL) maxCol = QREF_MAXCOL;

    QRefReset(s, maxRow, maxCol);

    /* 第二遍：真填 */
    const char *p = x, *end = x + n;
    row = -1; col = -1;
    int inData = 0, done = 0;
    int mSpanC = 1, mSpanR = 1;
    wchar_t tmp[8192];
    char cellBuf[16384];
    int cellLen = 0;

    seenSheet = 0;
    while (p < end && !done)
    {
        const char *lt = (const char *)memchr(p, '<', (size_t)(end - p));
        if (!lt) break;

        if (inData && lt > p && cellLen < (int)sizeof(cellBuf) - 8)
        {
            int k = (int)(lt - p);
            if (k > (int)sizeof(cellBuf) - 8 - cellLen) k = (int)sizeof(cellBuf) - 8 - cellLen;
            memcpy(cellBuf + cellLen, p, (size_t)k);
            cellLen += k;
        }

        const char *gt = (const char *)memchr(lt, '>', (size_t)(end - lt));
        if (!gt) break;

        int cl = 0;
        if (IsTag(lt, gt, "Worksheet", &cl))
        {
            if (seenSheet) done = 1;
            else if (!cl) seenSheet = 1;
            p = gt + 1;
            continue;
        }
        if (!seenSheet) { p = gt + 1; continue; }

        if (IsTag(lt, gt, "Row", &cl))
        {
            if (!cl) { row++; col = -1; }
            p = gt + 1;
            continue;
        }
        if (IsTag(lt, gt, "Cell", &cl))
        {
            if (!cl)
            {
                char v[24];
                if (AttrOf(lt, gt, "ss:Index", v, sizeof(v))) col = atoi(v) - 1;
                else col++;
                mSpanC = 1; mSpanR = 1;
                if (AttrOf(lt, gt, "ss:MergeAcross", v, sizeof(v))) { int t = atoi(v); if (t > 0) mSpanC = t + 1; }
                if (AttrOf(lt, gt, "ss:MergeDown", v, sizeof(v))) { int t = atoi(v); if (t > 0) mSpanR = t + 1; }
            }
            else
            {
                if (row >= 0 && col >= 0 && row < s->rows && col < s->cols)
                {
                    int k = Unesc(cellBuf, cellLen, tmp, 8192);
                    while (k > 0 && (tmp[k - 1] == L' ' || tmp[k - 1] == L'\n' || tmp[k - 1] == L'\r' || tmp[k - 1] == L'\t')) tmp[--k] = 0;
                    {
                        int st = 0;
                        while (st < k && (tmp[st] == L' ' || tmp[st] == L'\n' || tmp[st] == L'\r' || tmp[st] == L'\t')) st++;
                        if (st > 0 && k > st) { wmemmove(tmp, tmp + st, (size_t)(k - st)); k -= st; tmp[k] = 0; }
                        else if (st >= k) k = 0;
                    }
                    if (k > 0) QRefSetCell(s, row, col, tmp);
                    if (mSpanC > 1 || mSpanR > 1)
                    {
                        int r2 = row + mSpanR - 1, c2 = col + mSpanC - 1;
                        if (r2 >= s->rows) r2 = s->rows - 1;
                        if (c2 >= s->cols) c2 = s->cols - 1;
                        if (r2 > row || c2 > col) QRefAddMerge(s, row, col, r2, c2);
                    }
                }
                cellLen = 0;
                cellBuf[0] = 0;
            }
            p = gt + 1;
            continue;
        }
        if (IsTag(lt, gt, "Data", &cl))
        {
            inData = !cl;
            if (!cl) { cellLen = 0; cellBuf[0] = 0; }   /* 开标签才清，闭标签留着给 </Cell> 用 */
            p = gt + 1;
            continue;
        }

        p = gt + 1;
    }

    free(x);
    if (s->rows > 0 && s->cols > 0)
    {
        s->cr = 0;
        s->cc = 0;
        s->ce = 0;
    }
    return 1;
}

/* ================= flat ODF ================= */

/* flat 文件里 meta / settings / styles 都带同名元素，只把 office:body 之后交给解析器 */
static char *BodyOf(char *x, int n, int *outLen)
{
    char *b = strstr(x, "<office:body");
    if (!b) b = x;
    *outLen = (int)(n - (int)(b - x));
    return b;
}

int FodtLoad(QDoc *d, const wchar_t *path)
{
    int n = 0;
    char *x = ReadAll(path, &n);
    if (!x) return 0;
    if (!strstr(x, "office:document") && !strstr(x, "office/2009")) { free(x); return 0; }
    QDocClear(d);
    int bl = 0;
    char *b = BodyOf(x, n, &bl);
    int ok = OdtLoadBody(d, b, bl);
    free(x);
    return ok;
}

int FodsLoad(QRef *s, const wchar_t *path)
{
    int n = 0;
    char *x = ReadAll(path, &n);
    if (!x) return 0;
    int bl = 0;
    char *b = BodyOf(x, n, &bl);
    int ok = OdsLoadBody(s, b, bl);
    free(x);
    return ok;
}

int FodpLoad(QSl *d, const wchar_t *path)
{
    int n = 0;
    char *x = ReadAll(path, &n);
    if (!x) return 0;
    int bl = 0;
    char *b = BodyOf(x, n, &bl);
    int ok = OdpLoadBody(d, b, bl, NULL);
    free(x);
    return ok;
}

/* ================= .mht / .mhtml ================= */

static int HexV(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* quoted-printable：=XX 还原，= 换行是软断行 */
static char *QpDecode(const char *s, int n, int *outLen)
{
    char *o = (char *)malloc((size_t)n + 4);
    int w = 0, i = 0;
    if (!o) return NULL;
    while (i < n)
    {
        if (s[i] == '=')
        {
            if (i + 1 < n && s[i + 1] == '\n') { i += 2; continue; }
            if (i + 2 < n && s[i + 1] == '\r' && s[i + 2] == '\n') { i += 3; continue; }
            if (i + 2 < n)
            {
                int a = HexV(s[i + 1]), b = HexV(s[i + 2]);
                if (a >= 0 && b >= 0) { o[w++] = (char)(a * 16 + b); i += 3; continue; }
            }
        }
        o[w++] = s[i++];
    }
    o[w] = 0;
    *outLen = w;
    return o;
}

static char *B64Decode(const char *s, int n, int *outLen)
{
    char *o = (char *)malloc((size_t)(n / 4 * 3) + 8);
    int w = 0, acc = 0, bits = 0, i = 0;
    if (!o) return NULL;
    for (; i < n; i++)
    {
        char c = s[i];
        int v;
        if (c >= 'A' && c <= 'Z') v = c - 'A';
        else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
        else if (c >= '0' && c <= '9') v = c - '0' + 52;
        else if (c == '+') v = 62;
        else if (c == '/') v = 63;
        else if (c == '=') break;
        else continue;
        acc = (acc << 6) | v;
        bits += 6;
        if (bits >= 8) { bits -= 8; o[w++] = (char)((acc >> bits) & 0xFF); }
    }
    o[w] = 0;
    *outLen = w;
    return o;
}

/* 从 MIME 里挑 text/html 部分，返回已解码的 HTML（malloc） */
static char *MhtBody(const char *x, int n, int *outLen)
{
    const char *bnd = NULL;
    {
        const char *ct = strstr(x, "boundary=");
        if (!ct) return NULL;
        const char *v = ct + 9;
        char qc = 0;
        if (*v == '"' || *v == '\'') { qc = *v; v++; }
        const char *e = v;
        while (e < x + n)
        {
            if (qc) { if (*e == qc) break; }
            else if (*e == '\r' || *e == '\n' || *e == ';' || *e == '"') break;
            e++;
        }
        bnd = v;
        int bl = (int)(e - v);
        if (bl <= 0 || bl > 200) return NULL;

        /* 用 "--boundary" 切分 */
        char mark[208];
        mark[0] = '-'; mark[1] = '-';
        memcpy(mark + 2, bnd, (size_t)bl);
        mark[bl + 2] = 0;
        int ml = bl + 2;

        const char *p = x;
        while (p < x + n)
        {
            const char *h = strstr(p, mark);
            if (!h) break;
            const char *part = h + ml;
            /* 找这一部分结束（下一个 mark） */
            const char *nx = strstr(part, mark);
            const char *pend = nx ? nx : x + n;

            /* 头/体分界 */
            const char *sep = strstr(part, "\r\n\r\n");
            int sepl = 4;
            if (!sep) { sep = strstr(part, "\n\n"); sepl = 2; }
            if (!sep || sep > pend) { p = part; continue; }

            const char *head = part, *hend = sep;
            const char *body = sep + sepl;
            int blen = (int)(pend - body);
            if (blen < 0) blen = 0;

            int isHtml = 0;
            {
                const char *q = head;
                while (q < hend)
                {
                    const char *e = q;
                    while (e < hend && *e != '\n') e++;
                    int ll = (int)(e - q);
                    if (ll > 5 && (q[0] == 'C' || q[0] == 'c') &&
                        !strncmp(q, "Content-Type:", 13))
                    {
                        if (strstr(q, "text/html") && strstr(q, "text/html") < e) isHtml = 1;
                    }
                    q = e + 1;
                }
            }
            if (isHtml)
            {
                int isB64 = 0, isQp = 0;
                const char *q = head;
                while (q < hend)
                {
                    const char *e = q;
                    while (e < hend && *e != '\n') e++;
                    if (e - q > 26 && !strncmp(q, "Content-Transfer-Encoding:", 26))
                    {
                        if (strstr(q, "base64") && strstr(q, "base64") < e) isB64 = 1;
                        if (strstr(q, "quoted-printable") && strstr(q, "quoted-printable") < e) isQp = 1;
                    }
                    q = e + 1;
                }
                if (isB64) return B64Decode(body, blen, outLen);
                if (isQp) return QpDecode(body, blen, outLen);
                {
                    char *o = (char *)malloc((size_t)blen + 4);
                    if (!o) return NULL;
                    memcpy(o, body, (size_t)blen);
                    o[blen] = 0;
                    *outLen = blen;
                    return o;
                }
            }
            p = part;
        }
    }
    return NULL;
}

int MhtLoad(QDoc *d, const wchar_t *path)
{
    int n = 0;
    char *x = ReadAll(path, &n);
    if (!x) return 0;
    if (!strstr(x, "MIME-Version") && !strstr(x, "multipart")) { free(x); return 0; }

    int hl = 0;
    char *html = MhtBody(x, n, &hl);
    free(x);
    if (!html || hl <= 0) { free(html); return 0; }

    /* HtmlLoad 只吃路径，落到同目录的临时文件再删 */
    wchar_t tmp[MAX_PATH];
    if (wcslen(path) + 12 >= MAX_PATH) { free(html); return 0; }
    lstrcpynW(tmp, path, MAX_PATH);
    lstrcatW(tmp, L".~mht.htm");
    if (!WriteAll(tmp, html, hl)) { free(html); return 0; }
    free(html);

    int ok = HtmlLoad(d, tmp);
    DeleteFileW(tmp);
    return ok;
}
