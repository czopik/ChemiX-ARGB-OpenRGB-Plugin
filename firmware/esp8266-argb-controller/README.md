# ESP8266 ARGB fan controller firmware

PlatformIO/Arduino firmware for a Wemos D1 Mini controlling five independent
WS2812/ARGB zones. Zone sizes and GPIO assignments are persisted in EEPROM and
reported dynamically by `GET /api/state`; the companion OpenRGB plugin uses
those reported values instead of hard-coded LED counts.

| Zone | Default GPIO | Default LED count | Current installation |
|---|---:|---:|---:|
| Front top / Fan1 | 0 | 26 | 26 |
| Case top / Fan2 | 4 | 26 | 8 |
| Front bottom / Fan3 | 2 | 26 | 26 |
| Case rear / Fan4 | 14 | 26 | 8 |
| TopStrip | 12 | 26 | 10 |

## First upload

1. Copy `include/secrets.h.example` to `include/secrets.h`.
2. Enter the local Wi-Fi SSID and password. `secrets.h` is ignored by Git.
3. Build and upload with PlatformIO using the `d1_mini` environment:

   ```powershell
   platformio run
   platformio run --target upload
   platformio device monitor
   ```

The serial monitor runs at 115200 baud and prints the assigned IP address.

## HTTP API

- `GET /api/state` returns all zones and their current configuration.
- `POST /api/zones/<0-4>` changes effects and zone configuration.
- `POST /api/frame` accepts direct OpenRGB frames as
  `{"zone":0,"pixels":[[255,0,0], ...]}`.

Available effects: `solid`, `rainbow`, `chase`, `breathe`, `fan`, `direct`
and `off`.

Build output (`.pio`), editor settings, backup files and Wi-Fi credentials are
intentionally excluded from the repository.
