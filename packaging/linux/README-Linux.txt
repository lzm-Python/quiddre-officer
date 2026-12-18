Quiddre Officer Linux 版安装指导
================================
（© 2026 Quiddre (LZM). All Rights Reserved.）

一、绿色版（tar.gz）——不装系统，解压就能用
1. 解压：  tar -xzf QuiddreOfficer-0.8.0-linux-x86_64.tar.gz
2. 直接跑： cd QuiddreOfficer-0.8.0-linux-x86_64 && ./quiddre-officer
3. 想让它进菜单、让 .qrof 双击能打开，执行：
       ./install.sh
   默认装到 ~/.local（不需要 root）；想装到别处：
       PREFIX=/opt/quiddre-officer ./install.sh
4. 卸载： ./uninstall.sh

二、安装包（.deb）——Debian / Ubuntu / 深度 等
   sudo dpkg -i quiddre-officer_0.8.0_amd64.deb
   依赖缺了再补： sudo apt-get -f install
   卸载： sudo apt-get remove quiddre-officer

三、运行要求
   x86_64 架构，X11 桌面（GNOME / KDE / XFCE / 深度桌面都行）
   依赖库：libcairo2、libpango-1.0-0、libpangocairo-1.0-0、libx11-6
   不需要 GTK、不需要 Qt、不需要任何运行时（纯 C，静态逻辑全在自己身上）

四、怎么用
   · 新建/打开/保存/导出TXT：左上角四个按钮，或 Ctrl+N / Ctrl+O / Ctrl+S
   · 打字：直接敲，中文走系统输入法（XIM）
   · 改格式：先框选，再点 B 粗 / U 线 / 字+ 字- / 左 中 右 / 行距 / 缩进
     （不框选就是改光标处，或设置"接着打字用什么格式"）
   · 表格：点"表格"，输入 3x4 这种尺寸；Tab 跳下一格，最后一格 Tab 会加一行
     Backspace 到格首会停住，不会把两格并成一格
   · 页眉页脚：点"页眉"/"页脚"，里面写 {P} 当前页、{N} 总页数
   · 图片：点"插图"，输 PNG 路径（0.8 先支持 PNG，JPEG 下一版）
   · 缩放：缩小/放大/100%，或 Ctrl+加减、Ctrl+0
   · 撤销/重做：撤销/重做按钮，或 Ctrl+Z / Ctrl+Y

五、命令行渲染器 qrender（随包附带）
   ./qrender a.qrof out 1.0
   会把 a.qrof 每页渲染成 out-p1.png、out-p2.png …，用来在没有窗口的环境下
   检查排版、表格、分页是否正确。

六、已知没做（下一版）
   · 合并单元格、拖列宽、边框样式、斜线表头
   · 图片只认 PNG（JPEG / BMP 待补）
   · DOCX / PPTX / PDF 的导入导出还没上（Windows 侧同样在路上）
   · 剪贴板复制粘贴（Ctrl+C / Ctrl+V）暂时没有，先靠选区 + 导出 TXT

七、文件格式
   .qrof 是 Quiddre Officer 自有格式（QROF 3），纯 UTF-8 文本，行式结构，
   用记事本也能看。Windows 版与 Linux 版互通：只存磅值/对齐/行距/列宽比例，
   绝不存像素坐标，所以同一份文件两边都能打开编辑。
