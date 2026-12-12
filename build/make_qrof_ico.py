from PIL import Image, ImageDraw
import os

d = os.path.dirname(os.path.abspath(__file__))
src = Image.open(os.path.join(d, "qrof-icon-source.png")).convert("RGBA")
print("source:", src.size)

# 按 alpha 裁边，留 6% 边距，保证小尺寸下主体够大
box = src.getbbox()
src = src.crop(box)
side = max(src.size)
pad = int(side * 0.06)
canvas = Image.new("RGBA", (side + pad * 2, side + pad * 2), (0, 0, 0, 0))
canvas.paste(src, ((canvas.width - src.width) // 2, (canvas.height - src.height) // 2))
src = canvas.resize((1024, 1024), Image.LANCZOS)
src.save(os.path.join(d, "qrof-1024.png"))

sizes = [16, 20, 24, 32, 40, 48, 64, 128, 256]
src.save(os.path.join(d, "qrof.ico"), format="ICO", sizes=[(s, s) for s in sizes])

# 预览：浅底 / 深底两行
canvas_w = 24 + sum(sizes) + 12 * len(sizes)
prev = Image.new("RGB", (canvas_w, 320), (247, 247, 249))
ImageDraw.Draw(prev).rectangle([0, 160, canvas_w, 320], fill=(32, 33, 38))
for y0 in (16, 176):
    x = 12
    for s in sizes:
        im = src.resize((s, s), Image.LANCZOS)
        prev.paste(im, (x, y0 + (128 - s) // 2), im)
        x += s + 12
prev.save(os.path.join(d, "qrof-preview.png"))

# 资源管理器模拟：16/32/48 并排在文件列表里
expl = Image.new("RGB", (460, 120), (255, 255, 255))
dr = ImageDraw.Draw(expl)
for i, s in enumerate((16, 32, 48)):
    y = 20 + i * 34
    im = src.resize((s, s), Image.LANCZOS)
    expl.paste(im, (24, y), im)
    dr.text((24 + s + 14, y + (s // 2) - 6), "notes.qrof", fill=(60, 60, 60))
expl.save(os.path.join(d, "qrof-explorer.png"))
print("ico bytes:", os.path.getsize(os.path.join(d, "qrof.ico")))
