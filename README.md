# Quiddre Officer

纯 C 实现的 Windows 文档工作台。目标不是替代 WPS，而是把「按规范排版 + 批量产出」这件事做准。

## 当前状态

- 0.2.0：Win32 + RichEdit 编辑器。A4 画布上可直接输入中文正文，支持字号（小五/小四/四号/三号/小二）、行距（单倍/1.5/双倍）、首行缩进、左/中/右对齐、加粗与下划线；可存为 .rtf 并重新打开，可导出 UTF-8 .txt；状态栏实时显示字数。
- 单文件 exe 约 184 KB，仅依赖系统 DLL（RichEdit 由系统 Msftedit.dll 提供）。
- 尚未实现 docx / xlsx / pptx / PDF 读写。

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

## 许可

本项目采用 MIT 许可，全文见 [LICENSE](LICENSE)。可自由使用、修改、商用与闭源分发，只需保留版权与许可声明；作者不对使用后果承担责任。

当前版本除系统自带的 Msftedit.dll 与 Win32 API 外不链接第三方库；路线里的 minizip（zlib 许可）与 libxml2（MIT 许可）在引入时会另行注明。
