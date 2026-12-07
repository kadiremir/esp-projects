"""Print a static hello message on the OLED. See display.py for the wiring."""
from display import open_display, WIDTH

MESSAGE = ["Hello from", "ESP32-C6!", "MicroPython", "1.29"]

oled, info = open_display()
oled.fill(0)
for i, line in enumerate(MESSAGE):
    oled.text(line, 0, i * 12)
oled.hline(0, 50, WIDTH, 1)
oled.text("%s %s/%s" % (info["driver"], info["scl"], info["sda"]), 0, 56)
oled.show()
print("message shown")
