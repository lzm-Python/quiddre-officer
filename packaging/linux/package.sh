#!/bin/bash
# 打 Linux 两份包：绿色版（tar.gz）与安装包（.deb）
#   用法：packaging/linux/package.sh [版本号]
set -e
cd "$(dirname "$0")/../.."
ROOT=$(pwd)
VER="${1:-0.9.0}"
NAME="QuiddreOfficer-$VER-linux-x86_64"
DIST="$ROOT/dist/linux"
PKG="$ROOT/packaging/linux"

make -f Makefile.linux green render >/dev/null

mkdir -p "$DIST"
rm -rf "$DIST/$NAME" "$DIST/deb"
mkdir -p "$DIST/$NAME" "$DIST/deb/DEBIAN"

# 256 图标（程序 + qrof / qref / qrsl 各自一套）
if [ -f build/qrof-1024.png ]; then
    convert build/qrof-1024.png -resize 256x256 "$DIST/qrof-256.png"
fi
[ -f docs/qref-icon.png ] && cp docs/qref-icon.png "$DIST/qref-256.png"
[ -f docs/qrsl-icon.png ] && cp docs/qrsl-icon.png "$DIST/qrsl-256.png"
# 0.9.7：md / csv / tsv 各自一套图标（256 进包）
for t in md csv tsv docx xlsx pptx; do
    [ -f "$PKG/icons/quiddre-officer-$t-256.png" ] \
        && cp "$PKG/icons/quiddre-officer-$t-256.png" "$DIST/$t-256.png"
done

# ---------- 绿色版 ----------
G="$DIST/$NAME"
cp build/linux/quiddre-officer "$G/"
cp build/linux/qrender "$G/"
cp "$DIST/qrof-256.png" "$G/"
cp "$PKG/qrof.xml" "$PKG/install.sh" "$PKG/uninstall.sh" "$PKG/quiddre-officer.desktop.in" "$G/"
[ -f "$DIST/qref-256.png" ] && cp "$DIST/qref-256.png" "$G/qref-256.png"
[ -f "$DIST/qrsl-256.png" ] && cp "$DIST/qrsl-256.png" "$G/qrsl-256.png"
for t in md csv tsv docx xlsx pptx; do
    [ -f "$DIST/$t-256.png" ] && cp "$DIST/$t-256.png" "$G/"
done
cp "$PKG/README-Linux.txt" "$G/" 2>/dev/null || true
chmod +x "$G/install.sh" "$G/uninstall.sh"
strip "$G/quiddre-officer" "$G/qrender"
tar -C "$DIST" -czf "$DIST/$NAME.tar.gz" "$NAME"

# ---------- .deb ----------
D="$DIST/deb"
mkdir -p "$D/opt/quiddre-officer" "$D/usr/bin" "$D/usr/share/applications" \
         "$D/usr/share/mime/packages" "$D/usr/share/icons/hicolor/256x256/apps" \
         "$D/usr/share/doc/quiddre-officer"
install -m755 build/linux/quiddre-officer "$D/opt/quiddre-officer/quiddre-officer"
install -m755 build/linux/qrender "$D/opt/quiddre-officer/qrender"
strip "$D/opt/quiddre-officer/quiddre-officer" "$D/opt/quiddre-officer/qrender"
ln -sf /opt/quiddre-officer/quiddre-officer "$D/usr/bin/quiddre-officer"
install -m644 "$DIST/qrof-256.png" "$D/usr/share/icons/hicolor/256x256/apps/quiddre-officer.png"
[ -f "$DIST/qref-256.png" ] && install -m644 "$DIST/qref-256.png" "$D/usr/share/icons/hicolor/256x256/apps/quiddre-officer-qref.png"
[ -f "$DIST/qrsl-256.png" ] && install -m644 "$DIST/qrsl-256.png" "$D/usr/share/icons/hicolor/256x256/apps/quiddre-officer-qrsl.png"
for t in md csv tsv docx xlsx pptx; do
    [ -f "$DIST/$t-256.png" ] \
        && install -m644 "$DIST/$t-256.png" "$D/usr/share/icons/hicolor/256x256/apps/quiddre-officer-$t.png"
done
install -m644 "$PKG/qrof.xml" "$D/usr/share/mime/packages/quiddre-officer.xml"
sed "s|@BIN@|/usr/bin/quiddre-officer|; s|@ICON@|quiddre-officer|" \
    "$PKG/quiddre-officer.desktop.in" > "$D/usr/share/applications/quiddre-officer.desktop"
chmod 644 "$D/usr/share/applications/quiddre-officer.desktop"
[ -f "$PKG/README-Linux.txt" ] && install -m644 "$PKG/README-Linux.txt" "$D/usr/share/doc/quiddre-officer/README.txt"

cat > "$D/DEBIAN/control" <<CTL
Package: quiddre-officer
Version: $VER
Section: editors
Priority: optional
Architecture: amd64
Depends: libc6, libcairo2, libpango-1.0-0, libpangocairo-1.0-0, libx11-6, libglib2.0-0, libjpeg62-turbo
Maintainer: LZM <lzm@quiddre.local>
Installed-Size: 320
Description: Quiddre Officer - 国产轻量办公软件
 纯 C 写的办公套件，自有 QROF 文档 / QREF 表格 / QRSL 幻灯片三种格式。0.9.4 起表格
 与幻灯片都能插图（QREF 2 行高 + 格内图片、QRSL 2 图片框铺满/缩放/删除），另有页面
 设置、表格合并与独立边框、项目符号与编号、查找替换、导出 PDF、打印、DOCX 只读导入。
 x86_64 Linux，X11 环境，界面自绘（不依赖 GTK/Qt）。
CTL

cat > "$D/DEBIAN/postinst" <<'POST'
#!/bin/sh
set -e
update-mime-database /usr/share/mime 2>/dev/null || true
update-desktop-database /usr/share/applications 2>/dev/null || true
exit 0
POST
cat > "$D/DEBIAN/postrm" <<'POST'
#!/bin/sh
set -e
update-mime-database /usr/share/mime 2>/dev/null || true
update-desktop-database /usr/share/applications 2>/dev/null || true
exit 0
POST
chmod 755 "$D/DEBIAN/postinst" "$D/DEBIAN/postrm"

dpkg-deb --build "$D" "$DIST/quiddre-officer_${VER}_amd64.deb" >/dev/null

echo "--- 产物 ---"
ls -lh "$DIST/$NAME.tar.gz" "$DIST/quiddre-officer_${VER}_amd64.deb" | awk '{print $9, $5}'
echo "--- 裸二进制 ---"
ls -l build/linux/quiddre-officer build/linux/qrender | awk '{print $9, $5}'
