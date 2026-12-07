# Weather Display

Shows the current outside temperature and an animated weather icon (sun, moon, clouds, rain,
snow, storm, fog) on the 4-pin I2C OLED of an ESP32-C6-DevKitC-1.

## How it works

1. Connects to the Wi-Fi from `../micropython-apps/secrets.py` (copied to the board on deploy).
2. Finds roughly where the board is from its public IP with [ip-api.com](https://ip-api.com)
   (city-level accuracy, so it can be off by a few km, or show the ISP's city).
3. Asks [Open-Meteo](https://open-meteo.com) (free, no API key) for the current temperature and
   weather code at that spot, every 10 minutes.
4. Draws the animated icon on the left and temperature, condition and city on the right.

If a fetch fails the last reading stays on screen and it retries after 20 s.

## Wiring

Same as `../oled-display/` (see its README); `display.py` and `lib/` are copies of its files.

## Run

```bash
./deploy.sh              # installs as main.py, runs on every boot
mpremote connect /dev/cu.usbmodem1101 run main.py   # or just try it without installing
```

## Settings (top of `main.py`)

| Setting | Meaning |
|---------|---------|
| `LOCATION` | `None` = locate by IP, or `(lat, lon, "Name")` to pin an exact place |
| `FAHRENHEIT` | `True` for °F |
| `REFRESH_S` / `RETRY_S` | seconds between fetches / after a failure |
| `DEMO` | `True` cycles through every icon without Wi-Fi, to preview the animations |

The built-in font is ASCII only, so Turkish letters in the city name are folded to plain ones.

## Layout

| Path | Purpose |
|------|---------|
| `main.py` | Wi-Fi, location, weather fetch, icons and text panel |
| `display.py`, `lib/` | OLED setup and drivers (copied from `../oled-display/`) |
| `deploy.sh` | Copies everything to the board and resets it |
