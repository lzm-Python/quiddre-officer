# Quiddre Officer

纯 C 实现的 Windows 文档工作台。目标不是替代 WPS，而是把「按规范排版 + 批量产出」这件事做准。

## 当前状态

- 0.1.0 骨架：Win32 + GDI 窗口、A4 画布、DPI 自适应、内置图标
- 单文件 exe 约 174 KB，仅依赖系统 DLL
- 尚未接入排版内核与文件格式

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

图标 `build/icon.ico` 不入库，缺失时编译会自动跳过资源。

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
