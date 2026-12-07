"""Scroll a big "müyesser emir" banner across the whole OLED.

The 8x8 built-in font is rendered once into a small buffer (Turkish letters
the font lacks are custom 8x8 bitmaps in GLYPHS), scaled up SCALE times into an off-screen strip, and the
strip is then slid across the screen each frame with a single blit.
"""
import time
import framebuf
from display import open_display, WIDTH, HEIGHT

TEXT = "müyesser emir"   # ğ ı ü ❤ are not in the built-in font, see GLYPHS below
SCALE = 6                   # 6 -> 48 px tall letters (8 fills the full 64 px)
STEP = 2                    # pixels per frame (~36 fps -> ~70 px/s)
FRAME_MS = 0                # extra delay between frames (0 = as fast as I2C allows)
GAP = 4                     # blank characters between repeats

# Custom 8x8 glyphs for characters missing from the built-in ASCII font.
GLYPHS = {
    "❤": bytearray((
        0b01100110,
        0b11111111,
        0b11111111,
        0b11111111,
        0b01111110,
        0b00111100,
        0b00011000,
        0b00000000,
    )),
    "ü": bytearray((
        0b00100100,
        0b00000000,
        0b01100110,
        0b01100110,
        0b01100110,
        0b01100110,
        0b00111110,
        0b00000000,
    )),
    "ı": bytearray((
        0b00000000,
        0b00000000,
        0b00111000,
        0b00011000,
        0b00011000,
        0b00011000,
        0b00111100,
        0b00000000,
    )),
    "ğ": bytearray((
        0b01000100,
        0b00111000,
        0b00111110,
        0b01100110,
        0b01100110,
        0b00111110,
        0b00000110,
        0b00111100,
    )),
}


def render_strip(text, scale):
    """Return a FrameBuffer holding `text` scaled up `scale` times."""
    n = len(text)
    small = framebuf.FrameBuffer(bytearray(n * 8), n * 8, 8, framebuf.MONO_HLSB)
    for i, ch in enumerate(text):
        if ch in GLYPHS:
            small.blit(framebuf.FrameBuffer(GLYPHS[ch], 8, 8, framebuf.MONO_HLSB), i * 8, 0)
        else:
            small.text(ch, i * 8, 0)
    w, h = n * 8 * scale, 8 * scale
    big = framebuf.FrameBuffer(bytearray(w * h // 8), w, h, framebuf.MONO_HLSB)
    for y in range(8):
        for x in range(n * 8):
            if small.pixel(x, y):
                big.fill_rect(x * scale, y * scale, scale, scale, 1)
    return big, w, h


oled, info = open_display()
strip, strip_w, strip_h = render_strip(TEXT + " " * GAP, SCALE)
y = (HEIGHT - strip_h) // 2
print("strip %dx%d, scrolling" % (strip_w, strip_h))

x = WIDTH                    # start just off the right edge
frames = 0
t0 = time.ticks_ms()
while True:
    oled.fill(0)
    oled.blit(strip, x, y)
    if x + strip_w < WIDTH:      # second copy so the loop is seamless
        oled.blit(strip, x + strip_w, y)
    oled.show()
    x -= STEP
    if x <= -strip_w:
        x += strip_w
    frames += 1
    if frames == 100:
        print("%.1f fps" % (100000 / time.ticks_diff(time.ticks_ms(), t0)))
    time.sleep_ms(FRAME_MS)
