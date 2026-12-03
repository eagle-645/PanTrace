# 把 --animdemo 渲染出的帧合成 GIF + 六格关键帧拼图
#
# 注意：沙箱里 Python 进程不能写文件（PermissionError），
# 所以这里只把两份产物 base64 打到 stdout，由 PowerShell 落盘。
import base64
import io
import json
import os
import sys

from PIL import Image, ImageDraw

FRAMES = os.path.join(os.getcwd(), sys.argv[1] if len(sys.argv) > 1 else "frames")
files = sorted(f for f in os.listdir(FRAMES) if f.endswith(".jpg"))
if not files:
    sys.exit("no frames")

imgs = [Image.open(os.path.join(FRAMES, f)).convert("RGB") for f in files]
w, h = imgs[0].size

# ── GIF：缩到 60%，128 色（体积约减半，动效判断够用）
scale = 0.6
gw, gh = int(w * scale), int(h * scale)
gif_frames = [im.resize((gw, gh), Image.LANCZOS) for im in imgs]
gif_frames = [f.quantize(colors=128, method=Image.MEDIANCUT, dither=Image.FLOYDSTEINBERG)
              for f in gif_frames]

gif_buf = io.BytesIO()
gif_frames[0].save(gif_buf, format="GIF", save_all=True, append_images=gif_frames[1:],
                   duration=33, loop=0, optimize=True, disposal=2)

# ── 六格拼图：挑时间轴上最有代表性的 6 帧
idx = [0, int(len(imgs) * 0.18), int(len(imgs) * 0.36),
       int(len(imgs) * 0.55), int(len(imgs) * 0.75), len(imgs) - 1]
tw, th = int(w * 0.42), int(h * 0.42)
pad = 10
label_h = 26
cols, rows = 3, 2
strip = Image.new("RGB", (cols * tw + (cols + 1) * pad,
                          rows * (th + label_h) + (rows + 1) * pad), (245, 247, 248))
d = ImageDraw.Draw(strip)
for n, i in enumerate(idx):
    cx = pad + (n % cols) * (tw + pad)
    cy = pad + (n // cols) * (th + label_h + pad)
    strip.paste(imgs[i].resize((tw, th), Image.LANCZOS), (cx, cy))
    d.rectangle([cx, cy, cx + tw - 1, cy + th - 1], outline=(210, 214, 218))
    t_ms = int(i / (len(imgs) - 1) * 1200)
    d.text((cx + 4, cy + th + 6), f"t = {t_ms} ms   (frame {i + 1}/{len(imgs)})",
           fill=(90, 96, 104))

png_buf = io.BytesIO()
strip.save(png_buf, format="PNG")

sys.stdout.write(json.dumps({
    "gif": base64.b64encode(gif_buf.getvalue()).decode("ascii"),
    "png": base64.b64encode(png_buf.getvalue()).decode("ascii"),
    "w": gw, "h": gh, "frames": len(gif_frames),
    "gif_kb": len(gif_buf.getvalue()) // 1024,
    "png_kb": len(png_buf.getvalue()) // 1024,
}))
