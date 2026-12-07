# ESP32-S31 Korvo-1

Touchscreen firmware for the **ESP32-S31-Korvo-1** (ESP32-S31, 16 MB flash, 16 MB PSRAM) with the
4.3" 800x480 RGB LCD subboard and GT1151 touch. Built with ESP-IDF v6.1 and LVGL 9 via Espressif's
board package `espressif/esp32_s31_korvo_1`.

Separate from the ESP32-C6 projects in `../esp32-c6`.

## What is on the home screen

| Tile | What it does |
|------|--------------|
| Weather | Current temperature and a 7-day forecast for your location. Tap a day or swipe |
| GIF Viewer | Plays the GIFs in the SD card's `gifs` folder |
| Photo Frame | Slideshow of the photos in the SD card's `photos` folder |
| Settings | Wi-Fi, Weather, GIF viewer, Photo frame, File drop, Name, Display, Storage, About |
| Your name | Greeting with the name set in **Settings > Name** |
| Demo 3, Demo 4 | Placeholders for future apps |

## Build and flash

One-time setup: ESP-IDF v6.1 in `~/esp/esp-idf` (`./install.sh esp32s31`). If `install.sh` fails with
a certificate error, run it with `SSL_CERT_FILE=/etc/ssl/cert.pem`.

```bash
cd app
. ~/esp/esp-idf/export.sh
idf.py build
idf.py -p /dev/cu.usbserial-210 -b 460800 flash
```

The port name changes with the USB socket used; `ls /dev/cu.usbserial-*` shows the current one.
The chip target and all project settings come from `app/sdkconfig.defaults`, so a fresh checkout
builds without `idf.py set-target` or `menuconfig`.

## Using it

### Wi-Fi and weather

Open **Settings > Wi-Fi**, pick a network and type its password on the on-screen keyboard. It is
remembered across reboots (**Forget** removes it; **About > Reset settings** erases everything saved).

Once online, the weather tile loads the current temperature and a 7-day forecast from
[Open-Meteo](https://open-meteo.com) (no API key) and refreshes them every 5 minutes. The location is
looked up from the network's public IP address via ip-api.com; **Settings > Weather** lets you search
for a town instead and switch between Celsius and Fahrenheit.

### File drop (send files over Wi-Fi)

The SD card does not show up on a computer over USB, so files are sent over Wi-Fi instead. Open
**Settings > File drop** and switch it **On**: the screen shows an address and a QR code. Open that
address in a browser on a phone or computer that is on the same Wi-Fi, then choose (or drag in)
photos and GIFs. They are saved to the card's `photos` and `gifs` folders; the page also lists what is
on the card and can delete files.

Photos are resized in the browser before they are sent (to fit the 800x480 screen, saved as plain JPEG),
which keeps uploads short, makes the photo frame load them quickly, and converts formats the device
cannot read. iPhone HEIC photos work in any browser: Safari opens them itself, and in browsers that
cannot (Chrome, Firefox) the page loads a HEIC converter from the device (about 800 KB, only when a
HEIC photo is sent). HEIC photos are always converted; untick the box on the page to send JPEGs
untouched. GIFs are sent as they are, up to 8 MB.

File drop only runs while it is switched on and Settings is open; leaving Settings turns it off.
There is no password: anyone on the same Wi-Fi can open the page while it is on.

### Photo frame

Send photos with File drop, or copy JPEG photos (`.jpg` / `.jpeg`) into a folder named **`photos`**
in the root of a FAT32 microSD card (the app creates the folder if it is missing), and open
**Photo Frame**. Photos are shown in name order, scaled to fit the screen and turned upright from
their EXIF orientation. The picture changes every 3 minutes by default; **Settings > Photo frame**
offers 3, 10, 30 or 60 minutes.

Only ordinary (baseline) JPEGs up to 10 MB are supported. Photos sent with File drop are converted
for you; when copying to the card by hand, convert iPhone HEIC photos to JPEG first. Progressive
JPEGs and other formats are skipped. A 12-megapixel photo takes a few seconds to decode.

### GIF viewer

Send GIFs with File drop, or copy `.gif` files into a folder named **`gifs`** in the root of the SD
card (the app creates the folder if it is missing), and open **GIF Viewer**. Swipe or use the arrows
to browse. The folder is rescanned every time the viewer opens, so cards can be swapped without
rebooting. **Settings > GIF viewer** can turn on auto-swipe, which moves to the next GIF every 3, 5
or 10 minutes (off by default). `sample-gifs/` has a few GIFs to start with.

### Display brightness

The LCD backlight on this board is not connected to the chip, so it cannot be dimmed or switched
off. **Settings > Display** has a brightness slider that darkens the picture in software instead
(20-100 %).

## Project layout

| Path | Purpose |
|------|---------|
| `app/` | The ESP-IDF project |
| `app/sdkconfig.defaults` | Project settings (target, flash size, PSRAM, LVGL options) |
| `app/partitions.csv` | Flash layout: settings storage and one 3 MB app slot |
| `app/main/main.c` | Startup: display, Wi-Fi, weather task, home screen |
| `app/main/launcher.c` | Home screen. Wire up an app by giving its entry in `TILES[]` an `open` function; tiles without one show a "coming soon" toast |
| `app/main/weather_card.c` | Weather tile: shows the animated weather picture and the forecast, or why there is none |
| `app/main/wx_scene.c` | The animated weather picture: clouds, sun, moon, rain, snow, fog and lightning, drawn in software |
| `app/main/weather.c`, `weather_parse.c` | Background task that fetches the forecast, and its JSON parsing |
| `app/main/net.c` | Wi-Fi: scan, join, forget, auto-reconnect. The password is kept in flash by the Wi-Fi driver |
| `app/main/settings.c` | Settings app. Add a page with one line in `PAGES[]` |
| `app/main/filedrop.c`, `filedrop.html` | File drop: the web server and the page it serves |
| `app/main/gif_viewer.c` | GIF Viewer app and its auto-swipe setting |
| `app/main/photo_frame.c` | Photo Frame app: slideshow with cross-fade, tap for controls, swipe to browse |
| `app/main/photo_store.c`, `photo_decode.c` | Photo folder scan, background loader task, and JPEG decoding (rotation, fit to screen, dithering) |
| `app/main/sys.c` | SD-card mount, saved name and brightness, device facts for Settings |
| `app/main/ui.c`, `dither.h` | Shared look: colours, dithered gradient backgrounds, toast, glass button, brightness veil |
| `sample-gifs/` | Sample GIFs to copy or send to the SD card. Not part of the firmware |
| `firmware/factory-backup-16MB.bin` | Full flash dump of the factory firmware. Kept on this computer only (not in git) |

## Restoring the factory firmware

```bash
esptool --port /dev/cu.usbserial-210 write-flash 0 firmware/factory-backup-16MB.bin
```
