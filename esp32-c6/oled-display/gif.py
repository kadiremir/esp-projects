"""Play the GIFs on the board in a loop; the BOOT button switches to the next one.

Every *.bin file in the board's root made by tools/gif2oled.py is part of the
collection (add or remove files to change it; deploy.sh syncs them from this
folder). Frames are streamed one at a time into a reusable 1 KB buffer.
"""
import os
import time
import framebuf
from machine import Pin
from display import open_display, WIDTH, HEIGHT

BUTTON = 9           # BOOT button on the ESP32-C6-DevKitC-1, pulls GPIO9 low
SPEED = 1.0          # 2.0 = twice as fast, 0.5 = half speed
MIN_FRAME_MS = 20    # never go faster than this, whatever the file says
SHOW_NAME_MS = 0     # flash the file name for this long when switching (0 = off)
DEBOUNCE_MS = 250

FRAME_BYTES = WIDTH * HEIGHT // 8


def find_anims():
    files = []
    for name in sorted(os.listdir()):
        if name.endswith(".bin"):
            try:
                with open(name, "rb") as f:
                    if f.read(4) == b"OLG1":
                        files.append(name)
            except OSError:
                pass
    return files


def open_anim(path):
    f = open(path, "rb")
    hdr = f.read(8)
    if hdr[:4] != b"OLG1":
        raise ValueError("%s is not a gif2oled file" % path)
    w, h, n = hdr[4], hdr[5], hdr[6] | (hdr[7] << 8)
    if (w, h) != (WIDTH, HEIGHT):
        raise ValueError("%s is %dx%d, screen is %dx%d" % (path, w, h, WIDTH, HEIGHT))
    return f, n


pressed = False
_last_press = 0


def on_button(pin):
    global pressed, _last_press
    now = time.ticks_ms()
    if time.ticks_diff(now, _last_press) > DEBOUNCE_MS:
        pressed = True
        _last_press = now


def show_name(name):
    oled.fill(0)
    label = name[:-4]
    oled.text(label, max(0, (WIDTH - 8 * len(label)) // 2), HEIGHT // 2 - 4)
    oled.show()
    time.sleep_ms(SHOW_NAME_MS)


def play(path):
    """Loop one animation until the button is pressed."""
    global pressed
    f, nframes = open_anim(path)
    print("%s: %d frames" % (path, nframes))
    try:
        while True:
            f.seek(8)
            for _ in range(nframes):
                t0 = time.ticks_ms()
                d = f.read(2)
                dur = d[0] | (d[1] << 8)
                f.readinto(buf)
                oled.blit(frame, 0, 0)
                oled.show()
                deadline = time.ticks_add(t0, max(MIN_FRAME_MS, int(dur / SPEED)))
                while time.ticks_diff(deadline, time.ticks_ms()) > 0:
                    if pressed:
                        pressed = False
                        return
                    time.sleep_ms(5)
                if pressed:
                    pressed = False
                    return
    finally:
        f.close()


oled, info = open_display()
buf = bytearray(FRAME_BYTES)
frame = framebuf.FrameBuffer(buf, WIDTH, HEIGHT, framebuf.MONO_HLSB)
button = Pin(BUTTON, Pin.IN, Pin.PULL_UP)
button.irq(on_button, Pin.IRQ_FALLING)

anims = find_anims()
if not anims:
    oled.fill(0)
    oled.text("no .bin files", 0, 20)
    oled.text("run deploy.sh", 0, 32)
    oled.show()
    raise SystemExit("no gif2oled .bin files on the board")
print("collection:", anims)

i = 0
while True:
    if SHOW_NAME_MS and len(anims) > 1:
        show_name(anims[i])
    play(anims[i])
    i = (i + 1) % len(anims)
