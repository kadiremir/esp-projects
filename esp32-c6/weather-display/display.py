"""Shared OLED setup for the ESP32-C6-DevKitC-1 apps in this folder.

Finds a 4-pin I2C OLED (SSD1306 0.96" or SH1106 1.3"), powers it if its VDD
sits on a GPIO, and returns a framebuf-backed display object.
"""
import time
from machine import Pin, I2C, SoftI2C

# The module is plugged straight onto the header pins G / TX / RX / 15, so its
# VDD sits on GPIO16 (TX) and gets powered by driving that pin high. This only
# works with the USB cable in the socket labelled "USB", not "UART".
# For a proper wiring (VDD->3V3, SCK->GPIO18, SDA->GPIO15) set VDD_PIN = None.
VDD_PIN = 16
SCL = 17     # module SCK (RX header pin); None = scan for it
SDA = 15     # module SDA;                None = scan for it
WIDTH, HEIGHT = 128, 64

# Header GPIOs on ESP32-C6-DevKitC-1 (8=RGB LED, 9=BOOT, 12/13=USB left out)
EXPOSED = [0, 1, 2, 3, 4, 5, 6, 7, 10, 11, 15, 16, 17, 18, 19, 20, 21, 22, 23]
OLED_ADDRS = (0x3C, 0x3D)


def find_oled():
    if SCL is not None and SDA is not None:
        # hardware I2C: ~3x faster frame updates than the bit-banged SoftI2C
        i2c = I2C(0, scl=Pin(SCL), sda=Pin(SDA), freq=400000)
        for a in i2c.scan():
            if a in OLED_ADDRS:
                return i2c, a, SCL, SDA
        raise RuntimeError("no OLED at 0x3C/0x3D on scl=%d sda=%d" % (SCL, SDA))
    for scl in EXPOSED:
        for sda in EXPOSED:
            if scl == sda:
                continue
            try:
                i2c = SoftI2C(scl=Pin(scl), sda=Pin(sda), freq=100000, timeout=2000)
                devs = i2c.scan()
            except OSError:
                continue
            if 0 < len(devs) < 20:        # >20 hits means a stuck/shorted line
                for a in devs:
                    if a in OLED_ADDRS:
                        return SoftI2C(scl=Pin(scl), sda=Pin(sda), freq=400000), a, scl, sda
    raise RuntimeError("no I2C OLED found on any pin pair - check VCC/GND/SCL/SDA")


def controller_name(i2c, addr):
    # SH1106 reports its ID in the low nibble of the status byte (0x8);
    # SSD1306 answers with 0x0/0x4 style values.
    try:
        status = i2c.readfrom(addr, 1)[0]
    except OSError:
        return "ssd1306"
    return "sh1106" if (status & 0x0F) == 0x08 else "ssd1306"


def open_display():
    """Return (oled, info) where info is a dict with driver/addr/scl/sda."""
    if VDD_PIN is not None:
        Pin(VDD_PIN, Pin.OUT, value=1)
        time.sleep_ms(200)
    i2c, addr, scl, sda = find_oled()
    name = controller_name(i2c, addr)
    if name == "sh1106":
        from sh1106 import SH1106_I2C
        oled = SH1106_I2C(WIDTH, HEIGHT, i2c, addr=addr)
        oled.sleep(False)
    else:
        from ssd1306 import SSD1306_I2C
        oled = SSD1306_I2C(WIDTH, HEIGHT, i2c, addr=addr)
    info = {"driver": name, "addr": addr, "scl": scl, "sda": sda}
    print("OLED at", hex(addr), "scl=GPIO%d sda=GPIO%d driver=%s" % (scl, sda, name))
    return oled, info
