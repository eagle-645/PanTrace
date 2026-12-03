# cubic vs quint 对照图：
#   上排 = ease-out cubic（原版）  下排 = ease-out quint（用户选的这版）
#   同一时间点并排，直接看"快起慢收"的差异
import base64
import io
import json
import os
import sys

from PIL import Image, ImageDraw

CUB = os.path.join(os.getcwd(), "frames")
QUI = os.path.join(os.getcwd(), "frames_q")


def load(d):
    return [Image.open(os.path.join(d, f)).convert("RGB")
            for f in sorted(x for x in os.listdir(d) if x.endswith(".jpg"))]


a, b = load(CUB), load(QUI)
n = min(len(a), len(b))

# 选 4 个时间点：动效中最能看出差别的区间（0-60%）
idxs = [int(n * p) for p in (0.10, 0.22, 0.32, 0.45)]
w, h = a[0].size
tw, th = int(w * 0.34), int(h * 0.34)
pad, lab = 10, 24
cols = len(idxs)
rows = 2
canvas = Image.new("RGB", (pad + cols * (tw + pad),
                           pad + rows * (th + lab + pad) + lab), (245, 247, 248))
d = ImageDraw.Draw(canvas)
d.text((pad, 4), "same timestamps:  top = ease-out cubic (original)   bottom = ease-out quint",
       fill=(80, 86, 94))

for r, (src, name) in enumerate([(a, "cubic"), (b, "quint")]):
    for c, i in enumerate(idxs):
        x = pad + c * (tw + pad)
        y = lab + pad + r * (th + lab + pad)
        canvas.paste(src[i].resize((tw, th), Image.LANCZOS), (x, y))
        d.rectangle([x, y, x + tw - 1, y + th - 1], outline=(208, 213, 219))
        t_ms = int(i / (n - 1) * 1200)
        d.text((x + 2, y + th + 5), f"{name}  t={t_ms}ms", fill=(90, 96, 104))

buf = io.BytesIO()
canvas.save(buf, format="PNG")
sys.stdout.write(json.dumps({
    "png": base64.b64encode(buf.getvalue()).decode("ascii"),
    "kb": len(buf.getvalue()) // 1024,
}))
