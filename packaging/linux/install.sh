#!/bin/sh
# Quiddre Officer Linux 绿色版安装脚本（不需要 root 也能跑，只是不给系统关联 .qrof）
set -e

HERE=$(cd "$(dirname "$0")" && pwd)
PREFIX="${PREFIX:-$HOME/.local}"
APPDIR="$PREFIX/share/quiddre-officer"
BIN="$PREFIX/bin"
APPS="$PREFIX/share/applications"

echo "安装到 $PREFIX"
mkdir -p "$APPDIR" "$BIN" "$APPS" "$PREFIX/share/icons/hicolor/256x256/apps" "$PREFIX/share/mime/packages"

cp "$HERE/quiddre-officer" "$APPDIR/"
chmod 755 "$APPDIR/quiddre-officer"
ln -sf "$APPDIR/quiddre-officer" "$BIN/quiddre-officer"
[ -f "$HERE/qrender" ] && cp "$HERE/qrender" "$APPDIR/" && chmod 755 "$APPDIR/qrender"

cp "$HERE/qrof-256.png" "$PREFIX/share/icons/hicolor/256x256/apps/quiddre-officer.png"
[ -f "$HERE/qref-256.png" ] && cp "$HERE/qref-256.png" "$PREFIX/share/icons/hicolor/256x256/apps/quiddre-officer-qref.png"
[ -f "$HERE/qrsl-256.png" ] && cp "$HERE/qrsl-256.png" "$PREFIX/share/icons/hicolor/256x256/apps/quiddre-officer-qrsl.png"
for t in md csv tsv docx xlsx pptx; do
    [ -f "$HERE/$t-256.png" ] && cp "$HERE/$t-256.png" "$PREFIX/share/icons/hicolor/256x256/apps/quiddre-officer-$t.png"
done
cp "$HERE/qrof.xml" "$PREFIX/share/mime/packages/quiddre-officer.xml"

# .desktop 里的路径要写实际安装位置
sed "s|@BIN@|$APPDIR/quiddre-officer|; s|@ICON@|quiddre-officer|" \
    "$HERE/quiddre-officer.desktop.in" > "$APPS/quiddre-officer.desktop"
chmod 644 "$APPS/quiddre-officer.desktop"

update-desktop-database "$APPS" 2>/dev/null || true
update-mime-database "$PREFIX/share/mime" 2>/dev/null || true
xdg-mime default quiddre-officer.desktop application/x-qrof 2>/dev/null || true
xdg-mime default quiddre-officer.desktop application/x-qref 2>/dev/null || true
xdg-mime default quiddre-officer.desktop application/x-qrsl 2>/dev/null || true
xdg-mime default quiddre-officer.desktop text/markdown 2>/dev/null || true
xdg-mime default quiddre-officer.desktop text/csv 2>/dev/null || true
xdg-mime default quiddre-officer.desktop text/tab-separated-values 2>/dev/null || true

echo "装好了：$BIN/quiddre-officer"
echo "（如果 \$HOME/.local/bin 不在 PATH 里，自己加一下）"
