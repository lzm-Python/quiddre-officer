/*
 * test30.c - 3.0 公式引擎自检（Windows / Linux 共用）
 *
 * 跑法：test30 <工作目录>
 * 断言：求和类、条件统计、查表、文本函数、错误传播、循环引用、缓存数值。
 */
#include "../src/qref.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

static int fails = 0;

static void Chk(const char *name, int ok, const char *detail)
{
    if (ok) printf("  ok   %s\n", name);
    else { printf("  FAIL %s  %s\n", name, detail ? detail : ""); fails++; }
}

static const wchar_t *Disp(QRef *s, int r, int c)
{
    static wchar_t buf[256];
    return QRefDisp(s, r, c, buf, 256);
}

static void SetF(QRef *s, int r, int c, const wchar_t *f)
{
    QRefSetCell(s, r, c, f);
}

int main(int argc, char **argv)
{
    (void)argc;
    if (argv[1]) { /* 不需要落盘，只是保持和其它自检程序一致的参数 */ }

    QRef s;
    QRefInit(&s);
    QRefReset(&s, 8, 5);

    /* A1:A3 = 1,2,3  C1=10 C2=20  B1=苹果 B2=香蕉 */
    QRefSetCell(&s, 0, 0, L"1");
    QRefSetCell(&s, 1, 0, L"2");
    QRefSetCell(&s, 2, 0, L"3");
    QRefSetCell(&s, 0, 1, L"苹果");
    QRefSetCell(&s, 1, 1, L"香蕉");
    QRefSetCell(&s, 0, 2, L"10");
    QRefSetCell(&s, 1, 2, L"20");

    /* 求和 / 平均 / 加减乘除 / 幂 */
    SetF(&s, 0, 3, L"=SUM(A1:A3)");
    SetF(&s, 1, 3, L"=AVERAGE(A1:A3)");
    SetF(&s, 2, 3, L"=SUM(A1:A3)*2+1");
    SetF(&s, 3, 3, L"=2^3^2");
    QRefRecalc(&s);
    Chk("SUM(A1:A3)=6", !wcscmp(Disp(&s, 0, 3), L"6"), (const char *)Disp(&s, 0, 3));
    Chk("AVERAGE=2", !wcscmp(Disp(&s, 1, 3), L"2"), NULL);
    Chk("SUM*2+1=13", !wcscmp(Disp(&s, 2, 3), L"13"), NULL);
    Chk("2^3^2=64（同 Excel 左结合）", !wcscmp(Disp(&s, 3, 3), L"64"), NULL);

    /* 条件统计 */
    SetF(&s, 0, 4, L"=COUNTIF(C1:C2,\">15\")");
    SetF(&s, 1, 4, L"=SUMIF(C1:C2,\">15\")");
    SetF(&s, 2, 4, L"=COUNTIF(B1:B2,\"香蕉\")");
    QRefRecalc(&s);
    Chk("COUNTIF>15 = 1", !wcscmp(Disp(&s, 0, 4), L"1"), NULL);
    Chk("SUMIF>15 = 20", !wcscmp(Disp(&s, 1, 4), L"20"), NULL);
    Chk("COUNTIF 香蕉 = 1", !wcscmp(Disp(&s, 2, 4), L"1"), NULL);

    /* 查表 */
    QRefReset(&s, 12, 6);
    QRefSetCell(&s, 0, 1, L"苹果"); QRefSetCell(&s, 0, 2, L"10");
    QRefSetCell(&s, 1, 1, L"香蕉"); QRefSetCell(&s, 1, 2, L"20");
    QRefSetCell(&s, 2, 1, L"梨");   QRefSetCell(&s, 2, 2, L"30");
    SetF(&s, 0, 4, L"=VLOOKUP(\"香蕉\",B1:C3,2,0)");
    SetF(&s, 1, 4, L"=INDEX(B1:C3,3,2)");
    SetF(&s, 2, 4, L"=MATCH(\"梨\",B1:B3,0)");
    QRefRecalc(&s);
    Chk("VLOOKUP 香蕉=20", !wcscmp(Disp(&s, 0, 4), L"20"), NULL);
    Chk("INDEX(3,2)=30", !wcscmp(Disp(&s, 1, 4), L"30"), NULL);
    Chk("MATCH 梨=3", !wcscmp(Disp(&s, 2, 4), L"3"), NULL);

    /* 文本函数 */
    QRefReset(&s, 10, 6);
    SetF(&s, 0, 0, L"=MID(\"你好世界\",2,2)");
    SetF(&s, 1, 0, L"=LEN(\"abc\")");
    SetF(&s, 2, 0, L"=LEFT(\"abcdef\",3)");
    SetF(&s, 3, 0, L"=UPPER(\"abc\")&RIGHT(\"xyz\",2)");
    SetF(&s, 4, 0, L"=TRIM(\"  a   b  \")");
    QRefRecalc(&s);
    Chk("MID=好世", !wcscmp(Disp(&s, 0, 0), L"好世"), NULL);
    Chk("LEN(abc)=3", !wcscmp(Disp(&s, 1, 0), L"3"), NULL);
    Chk("LEFT=abc", !wcscmp(Disp(&s, 2, 0), L"abc"), NULL);
    Chk("UPPER&RIGHT=ABCyz", !wcscmp(Disp(&s, 3, 0), L"ABCyz"), NULL);
    Chk("TRIM=a b", !wcscmp(Disp(&s, 4, 0), L"a b"), NULL);

    /* 错误传播 */
    QRefReset(&s, 10, 6);
    SetF(&s, 0, 0, L"=1/0");
    SetF(&s, 1, 0, L"=A1+1");
    SetF(&s, 2, 0, L"=IFERROR(A1,\"兜住\")");
    SetF(&s, 3, 0, L"=NOSUCHFN(1)");
    SetF(&s, 4, 0, L"=SQRT(-1)");
    QRefRecalc(&s);
    Chk("1/0 = #DIV/0!", !wcscmp(Disp(&s, 0, 0), L"#DIV/0!"), NULL);
    Chk("错误传播 #DIV/0!", !wcscmp(Disp(&s, 1, 0), L"#DIV/0!"), NULL);
    Chk("IFERROR 兜住", !wcscmp(Disp(&s, 2, 0), L"兜住"), NULL);
    Chk("未知名 = #NAME?", !wcscmp(Disp(&s, 3, 0), L"#NAME?"), NULL);
    Chk("SQRT(-1) = #NUM!", !wcscmp(Disp(&s, 4, 0), L"#NUM!"), NULL);

    /* 循环引用：整环都标 */
    QRefReset(&s, 6, 3);
    SetF(&s, 0, 0, L"=B1");
    SetF(&s, 0, 1, L"=A1");
    QRefRecalc(&s);
    Chk("循环 A1=#CIRC!", !wcscmp(Disp(&s, 0, 0), L"#CIRC!"), NULL);
    Chk("循环 B1=#CIRC!", !wcscmp(Disp(&s, 0, 1), L"#CIRC!"), NULL);

    /* 缓存数值给写入器用 */
    QRefReset(&s, 6, 4);
    QRefSetCell(&s, 0, 0, L"5");
    QRefSetCell(&s, 1, 0, L"7");
    SetF(&s, 0, 2, L"=SUM(A1:A2)");
    QRefRecalc(&s);
    int kind = -1;
    double num = QRefCellResult(&s, 0, 2, &kind);
    Chk("缓存数值 12", kind == 0 && num == 12.0, NULL);
    QRefSetCell(&s, 1, 2, L"=1/0");
    QRefRecalc(&s);
    QRefCellResult(&s, 1, 2, &kind);
    Chk("错误格 kind=3", kind == 3, NULL);

    QRefFree(&s);
    if (fails) { printf("\nFAIL %d\n", fails); return 1; }
    printf("\nALL OK\n");
    return 0;
}
