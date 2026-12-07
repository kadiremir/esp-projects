"""Outside temperature + an animated weather icon on the OLED.

Connects to the Wi-Fi from secrets.py, finds out roughly where the board is
from its public IP (ip-api.com), asks Open-Meteo (no API key needed) for the
current temperature and weather code there, and shows the temperature next to
an animated sun / cloud / rain / snow / storm / fog / moon icon.
"""
import gc
import json
import math
import time
import network
import framebuf
from display import open_display

try:
    import requests
except ImportError:
    import urequests as requests

try:
    from secrets import SSID, PASSWORD
except ImportError:
    SSID = None     # no secrets.py on the board

# ---- settings -------------------------------------------------------------
LOCATION = (49.195, 16.608, "Brno")   # None = guess by IP (was wrong: showed Prague)
FAHRENHEIT = False
REFRESH_S = 600     # how often to fetch new weather
RETRY_S = 20        # retry delay after a failed fetch
FRAME_MS = 80       # animation frame delay (~12 fps)
DEMO = False        # True = cycle through every icon, no network needed
DEMO_S = 5          # seconds per icon in demo mode
# ---------------------------------------------------------------------------

ICON_CX = 29        # icon is centred on this x (screen is 128x64)
PANEL_X = 60        # text panel (temperature, condition, city) starts here
PANEL_W = 72        # MONO_HLSB buffers need a width that is a multiple of 8

wlan = network.WLAN(network.STA_IF)
oled, _info = open_display()


# ---- network --------------------------------------------------------------
def wifi_up(timeout_s=20):
    wlan.active(True)
    if wlan.isconnected():
        return True
    if SSID is None:
        raise OSError("no secrets")
    wlan.connect(SSID, PASSWORD)
    for _ in range(timeout_s * 2):
        if wlan.isconnected():
            print("Wi-Fi: connected, IP", wlan.ifconfig()[0])
            return True
        time.sleep_ms(500)
    raise OSError("no wifi")


def get_json(url):
    r = requests.get(url)
    try:
        return r.json()
    finally:
        r.close()


def locate():
    if LOCATION:
        return LOCATION
    d = get_json("http://ip-api.com/json/?fields=status,lat,lon,city")
    if d.get("status") != "success":
        raise OSError("no location")
    return d["lat"], d["lon"], d.get("city", "")


def fetch_weather(lat, lon):
    url = ("https://api.open-meteo.com/v1/forecast?latitude=%.3f&longitude=%.3f"
           "&current=temperature_2m,weather_code,is_day&timezone=auto"
           % (lat, lon))
    if FAHRENHEIT:
        url += "&temperature_unit=fahrenheit"
    c = get_json(url)["current"]
    return c["temperature_2m"], c["weather_code"], c["is_day"]


def classify(code, day):
    """WMO weather code -> (icon kind, label of at most 8 characters)."""
    if code in (0, 1):
        return ("sun", "Sunny") if day else ("moon", "Clear")
    if code == 2:
        return ("partly", "Partly") if day else ("cloud", "Partly")
    if code == 3:
        return "cloud", "Cloudy"
    if code in (45, 48):
        return "fog", "Foggy"
    if 51 <= code <= 57:
        return "rain", "Drizzle"
    if 80 <= code <= 82:
        return "rain", "Showers"
    if 61 <= code <= 67:
        return "rain", "Rain"
    if 71 <= code <= 77 or code in (85, 86):
        return "snow", "Snow"
    if code >= 95:
        return "storm", "Storm"
    return "cloud", "Cloudy"


# ---- icons ----------------------------------------------------------------
def cloud(fb, cx, cy, c=1, g=0):
    """Cloud about 40x25 px with its flat bottom at cy+8; g grows it (outline)."""
    fb.ellipse(cx - 10, cy, 9 + g, 8 + g, c, True)
    fb.ellipse(cx + 10, cy, 9 + g, 8 + g, c, True)
    fb.ellipse(cx, cy - 6, 11 + g, 11 + g, c, True)
    fb.fill_rect(cx - 10, cy - g, 21, 9 + 2 * g, c)


def sun(fb, cx, cy, r, t):
    fb.ellipse(cx, cy, r, r, 1, True)
    spin = t * 0.12
    for i in range(8):
        a = spin + i * math.pi / 4
        co, si = math.cos(a), math.sin(a)
        fb.line(cx + int(co * (r + 3)), cy + int(si * (r + 3)),
                cx + int(co * (r + 7)), cy + int(si * (r + 7)), 1)


def sparkle(fb, x, y, big):
    fb.pixel(x, y, 1)
    if big:
        fb.pixel(x - 1, y, 1)
        fb.pixel(x + 1, y, 1)
        fb.pixel(x, y - 1, 1)
        fb.pixel(x, y + 1, 1)


def icon_sun(fb, cx, t):
    sun(fb, cx, 32, 11, t)


def icon_moon(fb, cx, t):
    fb.ellipse(cx - 2, 34, 14, 14, 1, True)
    fb.ellipse(cx + 6, 29, 12, 12, 0, True)          # bite out of the disc
    stars = ((cx + 12, 16), (cx + 19, 30), (cx + 6, 52), (cx - 17, 14))
    for i, (x, y) in enumerate(stars):
        sparkle(fb, x, y, (t // 4 + i) % 3 != 0)


def icon_partly(fb, cx, t):
    sun(fb, cx + 8, 22, 9, t)
    bx = cx - 2 + int(3 * math.sin(t * 0.1))
    cloud(fb, bx, 40, 0, 2)                          # black outline cuts the sun
    cloud(fb, bx, 40)


def icon_cloud(fb, cx, t):
    cloud(fb, cx + int(4 * math.sin(t * 0.1)), 32)


def drops(fb, cx, t):
    for i in range(5):
        y = 40 + (t * 3 + i * 7) % 20
        if y + 4 < 62:
            x = cx - 14 + i * 7
            fb.line(x, y, x - 2, y + 4, 1)


def icon_rain(fb, cx, t):
    cloud(fb, cx, 24)
    drops(fb, cx, t)


def icon_snow(fb, cx, t):
    cloud(fb, cx, 24)
    for i in range(5):
        y = 40 + (t + i * 7) % 20
        x = cx - 14 + i * 7 + int(2 * math.sin(t * 0.3 + i * 1.7))
        if y + 2 < 62:
            fb.fill_rect(x, y, 2, 2, 1)


def icon_storm(fb, cx, t):
    cloud(fb, cx, 22)
    if t % 12 < 7:                                   # flash
        for dx in (0, 1):
            fb.line(cx + 4 + dx, 36, cx - 2 + dx, 48, 1)
            fb.line(cx - 2 + dx, 48, cx + 5 + dx, 48, 1)
            fb.line(cx + 5 + dx, 48, cx - 3 + dx, 62, 1)
    else:
        drops(fb, cx, t)


def icon_fog(fb, cx, t):
    for i in range(5):
        off = int(6 * math.sin(t * 0.15 + i * 1.3))
        half = 18 if i % 2 == 0 else 13
        y = 14 + i * 9
        fb.fill_rect(cx - half + off, y, half * 2, 2, 1)


ICONS = {"sun": icon_sun, "moon": icon_moon, "partly": icon_partly,
         "cloud": icon_cloud, "rain": icon_rain, "snow": icon_snow,
         "storm": icon_storm, "fog": icon_fog}
DEMO_LABELS = (("sun", "Sunny"), ("moon", "Clear"), ("partly", "Partly"),
               ("cloud", "Cloudy"), ("rain", "Rain"), ("snow", "Snow"),
               ("storm", "Storm"), ("fog", "Foggy"))


# ---- text panel -----------------------------------------------------------
def ascii_fold(s):
    """The built-in font is ASCII only, so fold Turkish letters in city names."""
    for a, b in zip("çğıöşüÇĞİÖŞÜ", "cgiosuCGIOSU"):
        s = s.replace(a, b)
    return s


def big_text(dst, text, x, y, scale):
    n = len(text)
    small = framebuf.FrameBuffer(bytearray(n * 8), n * 8, 8, framebuf.MONO_HLSB)
    small.text(text, 0, 0)
    for py in range(8):
        for px in range(n * 8):
            if small.pixel(px, py):
                dst.fill_rect(x + px * scale, y + py * scale, scale, scale, 1)


def make_panel(temp, label, city):
    """Pre-render everything that does not animate into one buffer."""
    panel = framebuf.FrameBuffer(bytearray(PANEL_W * 64 // 8), PANEL_W, 64,
                                 framebuf.MONO_HLSB)
    deg = str(int(round(temp)))
    scale = 3 if len(deg) <= 2 else 2
    ty = 18 - 4 * scale
    big_text(panel, deg, 2, ty, scale)
    x = 2 + len(deg) * 8 * scale
    panel.ellipse(x + 3, ty + 3, 2, 2, 1)             # degree ring
    panel.text("F" if FAHRENHEIT else "C", x + 7, ty + 8 * scale - 8)
    panel.text(label[:8], 2, 38)
    panel.text(ascii_fold(city)[:8], 2, 52)
    return panel


# ---- screens --------------------------------------------------------------
def message(*lines):
    oled.fill(0)
    y = 32 - len(lines) * 5
    for ln in lines:
        oled.text(ln, (128 - len(ln) * 8) // 2, y)
        y += 12
    oled.show()


def draw(kind, panel, t):
    oled.fill(0)
    ICONS[kind](oled, ICON_CX, t)
    oled.blit(panel, PANEL_X, 0)
    oled.show()


def run_demo():
    i, t = 0, 0
    kind, label = DEMO_LABELS[0]
    panel = make_panel(21.4, label, "Demo")
    last = time.ticks_ms()
    while True:
        if time.ticks_diff(time.ticks_ms(), last) > DEMO_S * 1000:
            last = time.ticks_ms()
            i = (i + 1) % len(DEMO_LABELS)
            kind, label = DEMO_LABELS[i]
            panel = make_panel(-7.6 if i % 2 else 21.4, label, "Demo")
        draw(kind, panel, t)
        t += 1
        time.sleep_ms(FRAME_MS)


# ---- main -----------------------------------------------------------------
def main():
    if DEMO:
        run_demo()
    message("weather", "connecting")
    where = None
    shown = None                       # (kind, panel) once we have data
    t = 0
    next_fetch = time.ticks_ms()
    while True:
        if time.ticks_diff(time.ticks_ms(), next_fetch) >= 0:
            try:
                wifi_up()
                if where is None:
                    where = locate()
                    print("Location:", where)
                temp, code, day = fetch_weather(where[0], where[1])
                kind, label = classify(code, day)
                print("Weather: %.1f, code %d, %s" % (temp, code, label))
                shown = (kind, make_panel(temp, label, where[2]))
                delay = REFRESH_S
            except Exception as e:
                print("Fetch failed:", repr(e))
                if shown is None:
                    msg = str(e)
                    message("no data", msg[:16] if len(msg) <= 16 else "retrying")
                delay = RETRY_S
            gc.collect()
            next_fetch = time.ticks_add(time.ticks_ms(), delay * 1000)
        if shown:
            draw(shown[0], shown[1], t)
            t += 1
            time.sleep_ms(FRAME_MS)
        else:
            time.sleep_ms(500)


main()
