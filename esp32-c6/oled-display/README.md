# OLED Display

MicroPython apps for an ESP32-C6-DevKitC-1 with a 4-pin I2C OLED: a static hello message, a
big scrolling "bubu ❤ dudu" banner and a GIF player that cycles through a collection of
converted GIFs with the board's BOOT button.

## Hardware

- Board: ESP32-C6-DevKitC-1 running MicroPython 1.29 (firmware in `../micropython-apps/firmware/`)
- Screen: 128x64 monochrome OLED, pins `GND VDD SCK SDA`, SSD1306 controller, I2C address `0x3C`
  (SH1106 1.3" modules are also supported and detected automatically)

### Current wiring (module plugged straight onto the header)

| Module | Board pin | GPIO | Note |
|--------|-----------|------|------|
| GND    | G         | –    | |
| VDD    | TX        | 16   | powered by driving the pin high (`VDD_PIN = 16`) |
| SCK    | RX        | 17   | |
| SDA    | 15        | 15   | |

This only works with the USB cable in the socket labelled **USB**. The **UART** socket routes the
serial console through GPIO16/17, which the screen occupies.

Powering a display from a GPIO is a demo-grade hack: the pin's current limit is close to what the
OLED draws when mostly lit. Recommended wiring with jumper wires:

| Module | Board pin |
|--------|-----------|
| GND    | G   |
| VDD    | 3V3 |
| SCK    | 18  |
| SDA    | 15  |

then set `VDD_PIN = None`, `SCL = 18`, `SDA = 15` in `display.py`. With `SCL = SDA = None` the
apps scan every header pin pair and find the screen on their own (slower software I2C).

## Layout

| Path | Purpose |
|------|---------|
| `display.py` | Wiring constants, OLED detection, driver selection (`open_display()`) |
| `main.py` | Static hello message |
| `scroll.py` | Scrolling banner: text + heart bitmap scaled 6x (48 px tall) across the screen |
| `gif.py` | Plays every `*.bin` on the board in a loop; the BOOT button (GPIO9) switches to the next one |
| `gifs/*.gif` | The GIF collection: `deploy.sh` converts each one to a `*.bin` frame file and syncs the board |
| `tools/gif2oled.py` | Desktop converter: any animated GIF -> `.bin` frame file for `gif.py` (needs Pillow) |
| `lib/ssd1306.py` | SSD1306 driver from [micropython-lib](https://github.com/micropython/micropython-lib) (MIT) |
| `lib/sh1106.py` | SH1106 driver from [robert-hh/SH1106](https://github.com/robert-hh/SH1106) (MIT) |
| `deploy.sh` | Converts `gifs/`, syncs the frame files to the board and installs an app as `main.py` |

## Run

One-off, without touching the board's `main.py` (`display.py` must be on the board once):

```bash
mpremote connect /dev/cu.usbmodem1101 cp display.py :display.py
```

```bash
mpremote connect /dev/cu.usbmodem1101 run scroll.py
```

Install so it runs on every boot (default app is `gif.py`; pass `scroll.py` for the banner or
`main.py` for the hello screen):

```bash
./deploy.sh
```

Tuning the banner in `scroll.py`: `TEXT` (any ASCII plus `\u2764` for the heart), `SCALE`
(6 = 48 px letters, 8 = full 64 px), `STEP` (pixels per frame) and `FRAME_MS` (extra delay).
Hardware I2C gives about 36 fps, so `STEP = 2` scrolls at roughly 70 px/s.

## Playing a GIF

The screen is 1-bit, so a GIF is converted on the desktop into black-and-white frames first:
each frame is scaled to fit 128x64 (aspect kept, centred), inverted so the background is dark
and the outlines light up, Floyd-Steinberg dithered, and packed in the `framebuf.MONO_HLSB`
layout the display driver uses. `gif.py` then just blits each frame and honours the GIF's own
frame delays. It plays every `*.bin` in the board's root in alphabetical order and jumps to the next one
when the BOOT button is pressed (`SHOW_NAME_MS` in `gif.py` flashes the file name on each switch
if you want that). A frame is exactly 1 KB, so a 6-frame GIF is 6 KB and a 200-frame one 200 KB,
fine for the flash filesystem; RAM use stays at one frame because frames are streamed.

Adding or removing GIFs is just editing the `gifs/` folder and running the deploy:

```bash
./deploy.sh
```

It converts any GIF that has no frame file yet or is newer than its frame file, deletes frame
files whose GIF is gone, removes those from the board, copies the new ones and restarts the
player. Conversion needs Pillow in the venv (`../.venv/bin/pip install pillow`), and the cable
must be in the socket labelled **USB**.

To convert by hand, for instance to try other options:

```bash
../.venv/bin/python tools/gif2oled.py gifs/bubu.gif bubu.bin --crop --preview /tmp/bubu-preview.png
```

`deploy.sh` always converts with `--crop`; set `CONVERT_OPTS` to change that, e.g.
`CONVERT_OPTS="--threshold 128" ./deploy.sh` (touch the GIFs first so they get reconverted).

Hardware I2C refreshes at roughly 36 fps, so GIFs up to about 30 fps play at their real speed.
