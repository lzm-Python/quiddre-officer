Quiddre Officer Windows 版安装指导（0.9.0）
==========================================
（© 2026 Quiddre (LZM). All Rights Reserved.）

要哪个版本
  安装器版  QuiddreOfficer-0.9.0-Setup.exe   一直下一步，装到当前用户目录，不弹管理员
  绿色版    QuiddreOfficer-0.9.0-windows-portable.zip   解压就一个文件夹，双击跑

一、安装器版（推荐给不折腾的）
  1. 双击 QuiddreOfficer-0.9.0-Setup.exe
  2. 点「安装」，等进度条走完
  3. 桌面会出现 Quiddre Officer，开始菜单里也有；.qrof 双击直接开
  去处： %LOCALAPPDATA%\Programs\QuiddreOfficer
  卸载：开始菜单 → Quiddre Officer → 「卸载 Quiddre Officer」
        （快捷方式、.qrof 关联、目录一起清掉，不留垃圾）

二、绿色版（推荐给要拷着走的）
  1. 解压到任意目录（U 盘也行）
  2. 双击 QuiddreOfficer.exe 直接用，不写系统目录、不装服务
  3. 想让 .qrof 双击能开：双击 register.bat（只写 HKCU，不要管理员）
     想撤掉：双击 unregister.bat

三、0.9.0 能干什么
  写：正文、加粗、下划线、五档字号、左中右对齐、行距、首行缩进、图片（PNG/JPEG/BMP/GIF）
  版面：纸张 A4 / Letter，四边边距各自可调（点「视图 → 页面」，写「A4 72 80 72 80」）
  表格：插入、加行、合并右、合并下、单格四边框开关、表头跨页重复、拖列宽
  段落：项目符号、编号、段前段后距（磅）
  查找：Ctrl+F 找下一处，Ctrl+H 替换
  剪贴板：Ctrl+C / X / V，也能从 Excel 复制一片格子粘进表里
  存：QROF 4（纯文本可读，记事本能开、能 diff、坏了能手改）
  出：导出 TXT、导出 RTF、导出 PDF（走系统「Microsoft Print to PDF」，文字可选可搜）、打印
  读：.qrof、.docx（只读导入，段落/字号/粗体/对齐/表格/合并格都带过来，图片与页眉页脚暂不导入）、.rtf

四、快捷键
  Ctrl+N 新建   Ctrl+O 打开   Ctrl+S 保存
  Ctrl+Z 撤销   Ctrl+Y 重做
  Ctrl+A 全选   Ctrl+C/X/V 复制剪切粘贴
  Ctrl+F 查找   Ctrl+H 替换   Ctrl+P 打印
  Ctrl+加号/减号 缩放，Ctrl+0 回到 100%
  表格里 Tab / Shift+Tab 换格，末格 Tab 自动补一行

五、做不到的（说清楚，别猜）
  · .doc（97-2003 老二进制）不支持，先在 Word/WPS 里另存成 .docx
  · PPT / PPTX 不支持
  · PDF 只出不进（导 PDF 可以，反向解析还没做）
  · DOCX 只读导入，保存时存成 QROF，不改原文件
  · 表格列数上限 16；表与表之间要有一个普通段落

六、装不上怎么办
  · 提示写不进去：先确认没有另一个 Quiddre Officer 在跑（任务管理器结束掉）
  · 导 PDF 没反应：这台机器缺「Microsoft Print to PDF」虚拟打印机，
    到 设置 → 蓝牙和其他设备 → 打印机和扫描仪 → 添加设备 里把它加回来
  · 双击 .qrof 提示没有关联：绿色版请先跑 register.bat
