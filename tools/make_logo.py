"""VitaNuvio logo + LiveArea assets.

The mark: a bold rounded "V" whose notch holds a warm play triangle, on a deep
violet gradient. Writes a master PNG plus the Vita's LiveArea images, which
must be 8-bit palette PNGs.

    python3 tools/make_logo.py
"""
import os
from PIL import Image, ImageDraw, ImageFilter, ImageFont, ImageChops

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FONT = os.path.join(ROOT, 'assets', 'fonts', 'Roboto-Regular.ttf')

BG_LIGHT = (157, 140, 255)
BG_MID = (78, 50, 196)
BG_DARK = (16, 10, 40)
V_TOP = (255, 255, 255)
V_BOTTOM = (226, 220, 255)
PLAY_A = (255, 107, 120)   # coral
PLAY_B = (255, 186, 92)    # amber
WORD_LIGHT = (205, 197, 255)
WHITE = (255, 255, 255)


def gradient_fill(size, c0, c1, direction='v'):
    """Two-colour linear gradient image of `size`."""
    w, h = size
    g = Image.linear_gradient('L')            # 256x256, black top -> white bottom
    if direction == 'd':
        g = g.rotate(45, expand=True).crop((90, 90, 272, 272))
    g = g.resize((w, h), Image.BICUBIC)
    a = Image.new('RGB', (w, h), c0)
    b = Image.new('RGB', (w, h), c1)
    return Image.composite(b, a, g)


def background(size, center=(0.3, 0.25), spread=1.5):
    """Three-stop radial gradient, light spot at `center`."""
    w, h = size
    big = int(max(w, h) * spread * 2)
    g = Image.radial_gradient('L').resize((big, big), Image.BICUBIC)  # 0 at centre
    cx, cy = int(center[0] * w), int(center[1] * h)
    g = g.crop((big // 2 - cx, big // 2 - cy, big // 2 - cx + w, big // 2 - cy + h))
    from PIL import ImageOps
    return ImageOps.colorize(g, black=BG_LIGHT, mid=BG_MID, white=BG_DARK, midpoint=110)


def rounded_mask(size, draw_fn, round_px):
    """Draw a sharp shape, then round its corners by blur + threshold."""
    m = Image.new('L', size, 0)
    draw_fn(ImageDraw.Draw(m))
    if round_px > 0:
        m = m.filter(ImageFilter.GaussianBlur(round_px)).point(lambda v: 255 if v > 128 else 0)
    return m


def emblem(s):
    """RGBA emblem of size s x s (transparent background)."""
    out = Image.new('RGBA', (s, s), (0, 0, 0, 0))
    P = lambda x, y: (x * s, y * s)
    sw = 0.13 * s
    L, B, R = P(0.255, 0.29), P(0.50, 0.74), P(0.745, 0.29)

    def draw_v(d):
        d.line([L, B, R], fill=255, width=int(sw), joint='curve')
        for (x, y) in (L, R):
            d.ellipse([x - sw / 2, y - sw / 2, x + sw / 2, y + sw / 2], fill=255)
        d.ellipse([B[0] - sw / 2, B[1] - sw / 2, B[0] + sw / 2, B[1] + sw / 2], fill=255)

    v_mask = rounded_mask((s, s), draw_v, 0)
    # soft shadow under the V
    shadow = v_mask.filter(ImageFilter.GaussianBlur(s * 0.025))
    shadow = ImageChops.offset(shadow, 0, int(s * 0.02)).point(lambda v: int(v * 0.45))
    out.paste((10, 5, 30, 255), (0, 0), shadow)
    out.paste(gradient_fill((s, s), V_TOP, V_BOTTOM, 'v'), (0, 0), v_mask)

    tri = [P(0.452, 0.268), P(0.452, 0.452), P(0.592, 0.36)]
    play_mask = rounded_mask((s, s), lambda d: d.polygon(tri, fill=255), s * 0.010)
    pshadow = ImageChops.offset(play_mask.filter(ImageFilter.GaussianBlur(s * 0.012)), 0, int(s * 0.012))
    out.paste((60, 10, 40), (0, 0), pshadow.point(lambda v: int(v * 0.35)))
    out.paste(gradient_fill((s, s), PLAY_A, PLAY_B, 'd'), (0, 0), play_mask)
    return out


def icon(s):
    img = background((s, s)).convert('RGBA')
    # faint inner ring for the circular LiveArea bubble
    ring = Image.new('L', (s, s), 0)
    ImageDraw.Draw(ring).ellipse([s * 0.07, s * 0.07, s * 0.93, s * 0.93], outline=40, width=max(1, int(s * 0.008)))
    img.paste((255, 255, 255), (0, 0), ring)
    img.alpha_composite(emblem(s))
    return img


def wordmark(height, scale=4):
    """'Vita' light + 'Nuvio' bold, transparent background."""
    px = int(height * scale)
    font = ImageFont.truetype(FONT, px)
    w1 = font.getlength('Vita')
    w2 = font.getlength('Nuvio')
    stroke = max(1, px // 28)
    W, H = int(w1 + w2 + stroke * 4), int(px * 1.3)
    im = Image.new('RGBA', (W, H), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    d.text((0, 0), 'Vita', font=font, fill=WORD_LIGHT)
    d.text((w1 + stroke, 0), 'Nuvio', font=font, fill=WHITE, stroke_width=stroke, stroke_fill=WHITE)
    im = im.crop(im.getbbox())
    return im.resize((max(1, im.width // scale), max(1, im.height // scale)), Image.LANCZOS)


def to_palette(img):
    """The Vita LiveArea requires 8-bit indexed PNGs."""
    return img.convert('RGB').quantize(colors=256, method=Image.Quantize.MEDIANCUT,
                                       dither=Image.Dither.FLOYDSTEINBERG)


class VitaPNG:
    """Wraps a palette image so .save() writes the minimal PNG layout that the
    Vita's LiveArea importer accepts: IHDR, a full 256-entry PLTE, one IDAT
    with filter type 0 on every row, IEND. No other chunks, no adaptive
    filtering (Pillow's default encoder output crashed the shell on install)."""

    def __init__(self, pimg):
        self.p = pimg

    def save(self, path):
        import struct, zlib
        w, h = self.p.size
        pal = (self.p.getpalette() or [])[:768]
        pal += [0] * (768 - len(pal))
        idx = self.p.tobytes()
        raw = b"".join(b"\x00" + idx[y * w:(y + 1) * w] for y in range(h))

        def chunk(t, d):
            c = struct.pack(">I", len(d)) + t + d
            return c + struct.pack(">I", zlib.crc32(t + d) & 0xffffffff)

        data = (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 3, 0, 0, 0))
                + chunk(b"PLTE", bytes(pal)) + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))
        with open(path, "wb") as f:
            f.write(data)


def supersample(fn, size, k=4):
    big = fn((size[0] * k, size[1] * k))
    return big.resize(size, Image.LANCZOS)


def livearea_bg(size):
    w, h = size
    img = background(size, center=(0.85, 0.75), spread=1.1).convert('RGBA')
    # large faded emblem as a watermark, bottom right (the Start gate sits in the centre)
    e = int(h * 0.9)
    mark = emblem(e)
    alpha = mark.getchannel('A').point(lambda v: int(v * 0.28))
    mark.putalpha(alpha)
    img.alpha_composite(mark, (w - int(e * 0.78), h - int(e * 0.82)))
    return img


def main():
    os.makedirs(os.path.join(ROOT, 'assets', 'logo'), exist_ok=True)
    la = os.path.join(ROOT, 'sce_sys', 'livearea', 'contents')
    os.makedirs(la, exist_ok=True)

    master = icon(1024)
    master.save(os.path.join(ROOT, 'assets', 'logo', 'vitanuvio-icon-1024.png'))
    VitaPNG(to_palette(master.resize((128, 128), Image.LANCZOS))).save(os.path.join(ROOT, 'sce_sys', 'icon0.png'))

    # LiveArea background: wordmark top-left, watermark bottom-right
    bg = supersample(livearea_bg, (840, 500), 2)
    wm = wordmark(52)
    bg.alpha_composite(wm, (56, 52))
    tag = Image.new('RGBA', bg.size, (0, 0, 0, 0))
    ImageDraw.Draw(tag).text((58, 52 + wm.height + 14), 'Movies & shows from your Nuvio add-ons',
                             font=ImageFont.truetype(FONT, 22), fill=(205, 197, 255, 230))
    bg.alpha_composite(tag)
    bg.save(os.path.join(ROOT, 'assets', 'logo', 'livearea-bg-preview.png'))
    VitaPNG(to_palette(bg)).save(os.path.join(la, 'bg.png'))

    # startup gate image
    st = background((280, 158), center=(0.25, 0.3), spread=1.2).convert('RGBA')
    em = emblem(124).resize((124, 124), Image.LANCZOS)
    st.alpha_composite(em, (14, 17))
    wm2 = wordmark(30)
    st.alpha_composite(wm2, (136, 158 // 2 - wm2.height // 2))
    st.save(os.path.join(ROOT, 'assets', 'logo', 'startup-preview.png'))
    VitaPNG(to_palette(st)).save(os.path.join(la, 'startup.png'))

    # combined preview sheet for review
    sheet = Image.new('RGBA', (1240, 560), (12, 10, 24, 255))
    sheet.alpha_composite(master.resize((360, 360), Image.LANCZOS), (20, 20))
    sheet.alpha_composite(bg.resize((840, 500), Image.LANCZOS), (390, 20))
    ic = Image.open(os.path.join(ROOT, 'sce_sys', 'icon0.png')).convert('RGBA')
    sheet.alpha_composite(ic, (136, 410))
    sheet.save(os.path.join(ROOT, 'assets', 'logo', 'preview-sheet.png'))
    print('ok')


if __name__ == '__main__':
    main()
