# Quiddre Officer

纯 C 实现的 Windows 文档工作台。目标不是替代 WPS，而是把「按规范排版 + 批量产出」这件事做准。

单文件 exe，只依赖系统 DLL，免安装、不联网。

## 当前状态

**0.7.0 — 内核长出图片与页眉页脚**

排版内核之上补齐三件事：内联图片、页眉页脚、页内字段。

- 图片：Ribbon「插入 → 图片」选 PNG / JPEG / BMP / GIF，等比缩到版心宽度与半页高端以内（小图不放大，保持 1:1）；图片在正文里占一个字符位（`U+FFFC`），光标、选区、偏移模型完全不用改，图就是「一个很宽的字符」。
- 解码：走 WIC（Windows Imaging Component），`32bppPBGRA` + `AlphaBlend` 绘制，带透明通道的 PNG 不出黑底。
- 页眉页脚：「插入 → 页眉 / 页脚」自绘输入框，每页重绘一次，页眉下有细分隔线；支持 `{P}`（当前页）与 `{N}`（总页数）字段，翻页自动变。
- 存储：QROF 升到 **QROF 2**，图片以 base64 分 78 列一行内嵌在文档里（`D` 行 / `E` 结束），仍是单文件可搬；页眉页脚存成 `HDR` / `FTR` 行。0.7 仍能读 0.6 的 QROF 1 文件。

**0.6.0 — 自研排版内核第一层**

正文不再交给 RichEdit，改为自己排版、自己绘制：页面由程序用 GDI 画出来，行盒断行、段落流、A4 分页都在自己的代码里算。

- 页面：A4（794 × 1123 @96dpi），上下左右页边距 2.54 cm，多页纵向排布、页间留白与页面阴影，缩放 20%–100%（默认按窗口宽度铺满，最多 100%）。
- 断行：中文按字断行、西文按词断行、标点避头（行末不落句读），超出内容宽度自动换行。
- 段落：左/中/右对齐、首行缩进、行距档位（单倍 / 1.5 倍 / 2 倍）。
- 字符：加粗、下划线、五档字号（9 / 12 / 14 / 16 / 18 pt，宋体）。
- 编辑：光标（按方向键、Home/End、鼠标点选与拖选）、选区内改格式、撤销/重做（快照栈 64 级）、剪切/复制/粘贴、IME 中文输入（组字串走 `WM_IME_COMPOSITION`）。
- 保存：`.qrof`（自研格式）、导出 RTF、导出 TXT。

已知未做：表格、多栏、脚注、分节符。表格是 0.8 的目标，不是缺漏。

**0.5.0** `.qrof` 挂进系统：exe 内置第二个图标资源（索引 1，纸页压叠 Q），`DefaultIcon` 指向 `QuiddreOfficer.exe,1`；双击 `.qrof` 由命令行把路径带进来直接打开；exe 带版本信息；新增 `register.bat` / `unregister.bat` 写 `HKCU\Software\Classes`，不需要管理员。

**0.4.0** 自研文档格式 **QROF**：默认保存 `.qrof`，可读纯文本结构（`P` 段落 / `R` 字符格式 / `T` 文字），存对齐、行距、首行缩进与每个字符块的字号、加粗、下划线。打开按扩展名分流：`.qrof` 走自研解析器，`.rtf` 走系统组件，其它格式明确提示不支持。

## 内核结构

```
src/
  qdoc.h/.c     文档模型：段落数组 + run 数组（文字 run / 图片 run），页眉页脚，QROF 2 读写，TXT 导出
  layout.h/.c   排版：行盒断行、段落流、页高溢出分页，光标命中与行位置反查
  main.c        外壳：Ribbon、自绘页面、光标与选区、IME、撤销栈、剪贴板、滚动、绘制
```

一条数据流：`QDoc`（纯模型）→ `LayoutBuild`（算出每页每行）→ `Paint`（按行盒画字）→ 光标/选区/命中都查同一份 `QLayout`。模型与排版解耦，后面接表格、图片时只需在行盒类型上扩展，不用动编辑层。

排版的坐标全部是「页内坐标」，绘制时加上页偏移与页边距，缩放只作用在绘制与命中换算上——换缩放不重排，所以拖动缩放条不会跳动。

## QROF 格式

纯文本、UTF-8、行式：

```
QROF 2
font=宋体

HDR Quiddre Officer 0.7.0 · 第 {P} 页
FTR 第 {P} 页 / 共 {N} 页
P align=1 line=1 indent=0
R b=1 u=0 size=18
T Quiddre Officer
R img=1 w=602 h=253
D iVBORw0KGgoAAAANSUhEUgAA...
E
```

`\\` 转义反斜杠。图片本体是 base64，每行 78 列、行首 `D `，`E` 收尾；`w`/`h` 是显示尺寸（像素），原图尺寸由解码器自己给。人能用记事本看，机器能稳定往返。

## 图标体系（自有规则）

1. 文件图标是「纸页 + 大写 Q 压叠」两层：竖长米白纸页、右上折角、几行淡灰文字线；深蓝 Q 压在纸页下半部并越过纸页边缘，Q 与纸页之间留一圈白色细分离边。
2. 不做外贴小角标。这跟 WPS 的区别就在这一点：WPS 的类型标识是贴在纸面上的一枚小方块，缩小会糊；我们把标记放大压上去，让它成为主体。
3. 配色只有深蓝 `#1B3A6B`、米白 `#FAF7F0`、浅灰 `#C8C4BC` 三色，纯平涂，无渐变、无阴影。
4. 程序图标与文件图标分开：程序图标是米白底上的实心 Q（无纸页），文件图标带纸页。
5. 16px 的取舍：纸页退成浅色块，Q 仍要清楚；不依赖纸面上的文字线在小尺寸可读。
6. 每套 ico 含 16/20/24/32/40/48/64/128/256 九档，系统按 DPI 选。

## 安装与文件关联

绿色版，不写 Program Files。把 `QuiddreOfficer.exe` 放到任意目录，双击 `register.bat` 即完成 `.qrof` 关联：

- `HKCU\Software\Classes\.qrof` → `Quiddre.QrofDoc`
- `Quiddre.QrofDoc\DefaultIcon` → `QuiddreOfficer.exe,1`
- `Quiddre.QrofDoc\shell\open\command` → `"QuiddreOfficer.exe" "%1"`

`unregister.bat` 只删这两处注册表项，不动已存在的 `.qrof` 文件。移动 exe 后需重新跑一次 `register.bat`，因为注册表里记的是绝对路径。

## 编译

需要 MinGW-w64 gcc（UCRT 运行时）。仓库自带定位逻辑：把工具链放在 `toolchain/mingw64` 或加入 PATH 均可。

```
build.bat
```

输出 `QuiddreOfficer.exe`（约 356 KB）。

手动编译：

```
gcc -O2 -municode -mwindows -Wall -DUNICODE -D_UNICODE ^
    src\main.c src\qdoc.c src\layout.c build\app.res ^
    -o QuiddreOfficer.exe -lgdi32 -luser32 -lcomdlg32 -lshell32 -limm32 ^
    -lole32 -loleaut32 -luuid -lwindowscodecs -lmsimg32
```

## 目标能力

| 格式 | 读 | 写 | 说明 |
|---|---|---|---|
| .qrof | ✓ | ✓ | 自有格式；QROF 2 支持内联图片与页眉页脚 |
| .rtf | ✓ | ✓ | 借系统 RichEdit 转换，只做桥 |
| .txt | 导出 | ✓ | 纯文字 |
| .docx | 计划 | 计划 | 结构级转换，不承诺逐像素一致 |
| .doc | 转换 | 转换 | 需要外部转换器，不做原生写回 |
| .xlsx | 计划 | 计划 | 基础公式，不做透视与图表全量 |
| .pptx | 计划 | 计划 | 形状、文本框、图片，不做母版与动画 |
| .pdf | 只读 | 不写正文 | 转 TXT / DOCX / DOC，不做版式编辑 |

## 路线

1. ~~排版内核：行盒、段落流、分页~~（0.6.0 完成）
2. ~~内联图片 + 页眉页脚 + QROF 2~~（0.7.0 完成）
3. 表格引擎（0.8）：块级行列结构 + 单元格内光标
4. docx 解包：minizip + libxml2
5. 幻灯片渲染
6. PDF 判读与转换
7. 体积压缩（目标安装包 12–15 MB）

## 版权

© 2026 Quiddre (LZM). All Rights Reserved.
