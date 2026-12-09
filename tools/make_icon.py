# make_icon.py - assets/icon.png (square, 256x256 or larger) -> assets/gigaengine.ico (16..256), the exe's icon (see assets/gigaengine.rc)
# Works from any folder. Then rebuild (package.bat, or make RELEASE=1 NATIVE=1): the Makefile rebuilds the icon resource when the .ico changes.
import os, sys, time
from PIL import Image

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
src = sys.argv[1] if len(sys.argv) > 1 else os.path.join(root, "assets", "icon.png")  # or give another image: make_icon.py my.png
dst = os.path.join(root, "assets", "gigaengine.ico")

im = Image.open(src).convert("RGBA")
w, h = im.size
print(f"read  {src}  ({w}x{h}, modified {time.ctime(os.path.getmtime(src))})")
if w != h:  # the icon is square: pad the short side with transparency instead of squashing
    s = max(w, h)
    sq = Image.new("RGBA", (s, s), (0, 0, 0, 0))
    sq.paste(im, ((s - w) // 2, (s - h) // 2))
    im = sq
if im.size[0] < 256:
    im = im.resize((256, 256), Image.NEAREST if im.size[0] <= 64 else Image.LANCZOS)
im.save(dst, sizes=[(16, 16), (24, 24), (32, 32), (48, 48), (64, 64), (128, 128), (256, 256)])
print(f"wrote {dst}  ({os.path.getsize(dst)} bytes)")
