import time
import network
import machine
import neopixel

# ESP32-C6-DevKitC-1 has an addressable RGB LED on GPIO8
led = neopixel.NeoPixel(machine.Pin(8), 1)
GREEN = (0, 20, 0)   # low brightness, full 255 is blinding
OFF = (0, 0, 0)


def set_led(color):
    led[0] = color
    led.write()

try:
    from secrets import SSID, PASSWORD
except ImportError:
    SSID = None   # no secrets.py on the board


def connect_wifi(timeout_s=20):
    wlan = network.WLAN(network.STA_IF)
    wlan.active(True)
    if SSID is None:
        print("Wi-Fi: no secrets.py on the board, nothing to connect to")
        return wlan
    wlan.connect(SSID, PASSWORD)
    for _ in range(timeout_s):
        if wlan.isconnected():
            print("Wi-Fi: connected, IP", wlan.ifconfig()[0])
            return wlan
        time.sleep(1)
    print("Wi-Fi: failed, status", wlan.status())
    return wlan


def internet_ok():
    # A plain TCP connection to a public DNS server proves we reach the internet
    import socket
    try:
        s = socket.socket()
        s.settimeout(3)
        s.connect(("1.1.1.1", 53))
        s.close()
        return True
    except OSError:
        return False


wlan = connect_wifi()

set_led(OFF)
while wlan.isconnected():
    ok = internet_ok()
    set_led(GREEN if ok else OFF)
    print("Wi-Fi: {} dBm | Internet: {}".format(
        wlan.status("rssi"), "yes" if ok else "no"))
    time.sleep(2)
set_led(OFF)
print("Wi-Fi: not connected, stopping")
