# Make the adaptive launcher icon (Android 8+) from the square one, so it fills the launcher's circle.
# The canvas is 108dp and launchers show about the middle 72dp. The art is ART_DP wide, which keeps the
# letters inside the circle; around it the background carries on from the art's own blurred edges.
import os, sys
import numpy as np
from PIL import Image, ImageDraw, ImageFilter
ART_DP = 66
res = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'res')
src = Image.open(os.path.join(res, 'mipmap-xxxhdpi', 'ic_launcher.png')).convert('RGB')
S = 864                                  # 108dp at 8 px per dp, scaled down per density
a = ART_DP * 8; o = (S - a) // 2
art = np.asarray(src.resize((a, a), Image.LANCZOS))
pad = Image.fromarray(np.pad(art, ((o, S - a - o), (o, S - a - o), (0, 0)), mode='edge'))
bg = pad.filter(ImageFilter.GaussianBlur(40))
f = 28                                   # the art fades into the background over its outer edge
m = Image.new('L', (S, S), 0)
ImageDraw.Draw(m).rectangle((o + f, o + f, o + a - f, o + a - f), fill=255)
full = Image.composite(pad, bg, m.filter(ImageFilter.GaussianBlur(f / 2.5)))
for name, px in dict(mdpi=108, hdpi=162, xhdpi=216, xxhdpi=324, xxxhdpi=432).items():
    full.resize((px, px), Image.LANCZOS).save(os.path.join(res, 'mipmap-' + name, 'ic_launcher_art.png'))
if len(sys.argv) > 1:                    # preview: the middle 72dp in a circle
    c = full.crop((144, 144, 720, 720)); k = Image.new('L', c.size, 0)
    ImageDraw.Draw(k).ellipse((0, 0, 575, 575), fill=255)
    out = Image.new('RGB', c.size, (20, 20, 20)); out.paste(c, mask=k); out.save(sys.argv[1])
