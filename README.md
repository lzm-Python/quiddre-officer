# Quiddre Officer

纯 C 实现的 Windows 文档工作台。目标不是替代 WPS，而是把「按规范排版 + 批量产出」这件事做准。

## 当前状态

- 0.3.0：外壳改为功能区（Ribbon）式，参照 WPS 2016 的「标签 + 分组」结构。三个标签：文件（新建/打开/保存/导出 TXT）、开始（字号/B/U、左中右对齐、行距、缩进）、视图（放大/缩小/100%）。
- 正文编辑能力沿用 RichEdit：中文输入、字号（小五/小四/四号/三号/小二）、行距（单倍/1.5/双倍）、首行缩进、对齐、加粗、下划线；可存为 .rtf 重新打开，可导出 UTF-8 .txt。
- 单文件 exe 约 186 KB，仅依赖系统 DLL（RichEdit 由系统 Msftedit.dll 提供）。
- 尚未实现 docx / xlsx / pptx / PDF 读写；表格与演示模块按 WPS 的做法后续独立接入。

## 编译

需要 MinGW-w64 gcc（UCRT 运行时）。仓库自带定位逻辑，把工具链放在 `toolchain/mingw64` 或加入 PATH 均可。

```
build.bat
```

输出 `QuiddreOfficer.exe`。

CMake 用户：

```
cmake -B build -G "MinGW Makefiles"
cmake --build build
```

## 目标能力

| 格式 | 读 | 写 | 说明 |
|---|---|---|---|
| .docx | ✓ | ✓ | 结构级转换，不承诺逐像素一致 |
| .doc | 转换 | 转换 | 借助外部转换器，不做原生写回 |
| .xlsx | ✓ | ✓ | 基础公式，不做透视与图表全量 |
| .pptx | ✓ | ✓ | 形状、文本框、图片，不做母版与动画 |
| .pdf | ✓ | 导出 | 另含页面操作与转 TXT / DOCX / DOC |

## 路线

1. 排版内核：DirectWrite 整形、行距、首行缩进、页边距
2. docx 解包：minizip + libxml2
3. 表格引擎
4. 幻灯片渲染
5. PDF 渲染与转换
6. 体积压缩（目标安装包 12–15 MB）
