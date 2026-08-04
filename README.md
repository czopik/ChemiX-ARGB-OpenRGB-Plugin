# ChemiX ARGB Fan Controller plugin for OpenRGB

Native OpenRGB Plugin API 4 DLL for the ESP8266 controller at `192.168.1.16`.
It registers one OpenRGB device named **ChemiX ARGB Fan Controller** and reads
zone identifiers and LED counts from `GET /api/state`.

The matching PlatformIO/Arduino firmware is included under
[`firmware/esp8266-argb-controller`](firmware/esp8266-argb-controller/README.md).
Its private `include/secrets.h` file and generated `.pio` directory are excluded
from version control.

The five expected zones are mapped by GPIO, independently of the temporary
`Fan1`–`Fan4` names returned by the firmware:

| OpenRGB zone | GPIO | LED count |
|---|---:|---:|
| Front top | 0 | from API (currently 26) |
| Case top | 4 | from API (currently 8) |
| Front bottom | 2 | from API (currently 26) |
| Case rear | 14 | from API (currently 8) |
| TopStrip | 12 | from API (currently 10) |

OpenRGB colors are sent as compact JSON to `POST /api/frame`:

```json
{"zone":0,"pixels":[[255,0,0],[0,255,0],[0,0,255]]}
```

The plugin exposes `Direct` (per-LED RGB plus brightness) and `Off` modes.
Unchanged zones are not transmitted again. Network errors clear the cache,
and WinHTTP retries each failed request after recreating the connection. The
settings page retries an offline controller every five seconds.

## Compatibility

- OpenRGB 1.0rc1–1.0rc3, Plugin API 4
- Windows x64
- MSVC runtime (`MSVCP140`/`VCRUNTIME140`)
- Qt 5.x ABI (tested with Qt 5.15.2 build tools and OpenRGB Qt 5.15.0 runtime)

Do not install this DLL into an OpenRGB pipeline build that requires Plugin
API 5. Rebuild against the matching OpenRGB source instead.

## Build on Windows

1. Install Visual Studio 2019 or 2022 Build Tools with **Desktop development
   with C++**. The resulting DLL uses the MSVC 14.x binary-compatible runtime.
2. Install Qt 5.15.2 for `msvc2019_64`. This workspace uses:

   ```powershell
   python -m pip install --user aqtinstall
   python -m aqt install-qt windows desktop 5.15.2 win64_msvc2019_64 --outputdir ..\toolchain\Qt
   ```

3. Place the OpenRGB 1.0rc3 source at `../third_party/OpenRGB`, checked out at
   commit `6fbcf62d7694e7b92fd0a5884b40b92984fbd1b0`.
4. Build:

   ```powershell
   .\build.ps1
   ```

The result is written to
`../build/ChemiXARGBPlugin/ChemiXARGBPlugin.dll`.

## Install and enable

Close OpenRGB before replacing an existing DLL, then run:

```powershell
.\install.ps1
```

This copies the DLL to `%APPDATA%\OpenRGB\plugins`. Start OpenRGB and open
**Settings → Plugins**. New compatible plugins are enabled automatically; make
sure **ChemiX ARGB Fan Controller** is enabled.

The plugin also adds **Settings → ChemiX ARGB**, where the default
`http://192.168.1.16` address can be replaced manually. Select **Save and
connect** to persist it in `%APPDATA%\OpenRGB\ChemiXARGBPlugin.json`.

OpenRGB loads plugins when its GUI/plugin manager is initialized. For an
automatic SDK server, launch it with both `--startminimized` and `--server`.
Using only `--server` starts a headless process that does not scan GUI plugins.
An `openrgb_server_watchdog.example.ps1` example is included. Adapt it to your
installation and register it as a logon task if the SDK server must restart
automatically.

## Firmware/API requirements

No firmware change is required for the current API. The plugin relies on:

- `GET /api/state` returning `zones[]` objects with `id`, `gpio`, and `leds`;
- `POST /api/frame` accepting `zone` and exactly `leds` RGB triplets in
  `pixels`;
- HTTP status `2xx` for a successful frame.

If the firmware changes any of those field names, the plugin will keep the
device offline and show the returned error on its settings page.
