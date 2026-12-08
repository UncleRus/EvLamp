# Development and release guide

This document describes how EvLamp is built, tested and released. It is meant for
people who change the code; end users need only the [README](README.md) and the
[browser flasher](https://unclerus.github.io/EvLamp/flash/).

## Repository layout

| Path | Contents |
| --- | --- |
| `main/` | Application: the event bus, settings, Wi-Fi, HTTP API, the LED surface and the effects |
| `main/effects/` | One file per effect, plus `effect.c` with the registry |
| `files/web/` | The single page web UI, embedded into the firmware |
| `files/gifs/` | Built-in GIFs that seed the storage partition on the first mount |
| `docs/` | The GitHub Pages site source: the flasher page and the redirect |
| `components/` | Vendored components, mostly `libnsgif` and its `esp-idf-lib` helpers |
| `scripts/` | Build helpers, currently the generator of the settings layout hash |
| `hardware/` | KiCad sources of the board |
| `partitions.csv` | Flash layout: two OTA slots of 1.5 MB and a 960 KB storage partition |

Files that must stay local and are never committed: `sdkconfig`, `sdkconfig.old`,
`AGENTS.md`, `dist/`, `build/`.

## Toolchain

The firmware builds with ESP-IDF v6.1 or newer (the CI uses the `espressif/idf:v6.1`
container, the developer machine here runs v6.2). Set `IDF_PATH`, then:

```sh
. $IDF_PATH/export.sh
idf.py set-target esp32        # or esp32s3
idf.py build
idf.py -p /dev/ttyUSB0 flash
idf.py -p /dev/ttyUSB0 monitor
```

Supported targets are ESP32 and ESP32-S3. The S3 has four RMT transmit channels
instead of eight, so surfaces larger than four blocks lose the remaining blocks with
a warning at boot; that is expected.

Submodules must be checked out. `components/libnsgif/libnsgif` is *not* a submodule
of a upstream repository anymore: the sources are vendored inside
[esp-idf-libnsgif](https://github.com/UncleRus/esp-idf-libnsgif) precisely because
the upstream Netsurf repository is frequently unreachable from CI. To update it,
copy the new sources into a clone of that repository, commit and push there, then
point the submodule of this repository at the new commit.

## Defaults and configuration

Build time defaults live in `main/Kconfig.projbuild` and are read with `idf.py
menuconfig`. Values that matter for a fresh board:

- `Default brightness` is 100. Never raise the brightness above 100/255 for a
  permanent setting: the LEDs get hot and draw a lot of current.
- `Default WiFi mode` is `AP`, SSID `EvLamp`, open network, address `192.168.4.1`.
  The AP address deliberately avoids `192.168.1.0/24`, which collides with most home
  routers.
- The channel of the access point is limited to `0..11` (`WIFI_AP_CHANNEL_AUTO` /
  `WIFI_AP_CHANNEL_MAX` in `main/config.h`): the driver starts with the worldwide
  country code `01`, and it refuses channels above 11.

`SETTINGS_MAGIC` is not a hand-written constant: `scripts/gen_settings_magic.py`
runs on every CMake configure and hashes the declarations of `system_settings_t`
into `build/settings_magic.h`. A change of a field, its type or its order therefore
changes the magic by itself, an old blob is discarded and the board falls back to
the build defaults. The volatile settings are deliberately not covered: they are
validated and clamped on load, and a reset there costs nothing.

The hash follows the layout only. When a change narrows the set of valid values
without touching the fields (the allowed access point channel, a current limit),
the stored value may be outside the new range with the same magic. Such cases are
handled by the `sys_settings_fix_*()` / `vol_settings_fix_*()` helpers in
`main/settings.c`: add one instead of trusting the stored data.

## Adding an effect

1. Create `main/effects/name.c` and `main/effects/name.h`, following any existing
   effect, for example `main/effects/tvstatic.c`.
2. Declare the parameters with `EFFECT_PARAMS(name, count)` in the `.c` file and
   `extern EFFECT_PARAMS(name, count);` in the header. The header exports
   `DESCR_EFFECT_NAME` via `DECL_EFFECT_FULL(name, "Human name")`; effects that need
   to allocate memory implement `prepare()` and use `DECL_EFFECT_FULL_R` when they
   also need a `release()` callback.
3. Parameter kinds: `DECL_PARAM_RANGE` for a number, `DECL_PARAM_BOOL` for a switch
   and `DECL_PARAM_ENUM` for a list of named values. An enum needs a
   `static const char *const names[]` array, which the web UI renders as a drop-down
   list and the API reports as `items`.
4. Register the effect in `main/effect.c` and add the file to `main/CMakeLists.txt`.
   New effects are appended, never inserted in the middle: the index is stored in
   NVS and in the settings of every user.
5. Bump the effect count in `README.md`.
6. Draw through `fb_begin()`/`fb_end()` and the `fb_*` helpers. Do not write into
   `fb->pixels` directly: on large surfaces the coordinates are `size_t` and a
   narrow type silently wraps.
7. Drive movement from elapsed time, not from the frame counter, so that the effect
   looks the same at 25 and at 100 FPS. `main/effects/crazybees.c` and
   `main/effects/rain.c` show the pattern.
8. Test on the board at several speeds and sizes before committing.

## Working on the code

- Branch from `master`, one topic per branch, commit as you go.
- Keep the existing style: four spaces, no reformatting of untouched code. Do not
  run `astyle` over whole files, it rewrites unrelated lines.
- The web UI is a single HTML file with jQuery; check the script with
  `node --check` after editing, and click the changed pages in a browser.
- The API is documented in [API.md](API.md). Changing a request or a response is a
  breaking change for scripts, so update `API.md` in the same commit and mention the
  change in the release notes.
- `GET` never returns Wi-Fi passwords, only `password_set`. Every `POST` requires
  `Content-Type: application/json`, and a request with a foreign `Origin` is
  rejected. That is the CSRF protection; do not remove it.
- Verify on a real board. A clean build proves nothing about the runtime: check the
  serial log for `E`/`W` lines and for `Guru Meditation` panics, and exercise the
  changed API with `curl`.
- Firmware updates (`POST /api/ota`, `main/ota.c`) have no authentication on
  purpose: they only guard against a wrong file, not against a hostile one. The
  image is checked before the flash is touched (magic byte, chip id, project name,
  slot size) and once more by the bootloader at the end of the upload. After a
  successful upload the boot partition is switched and the device restarts; a new
  firmware that does not reach the application is rolled back by the bootloader,
  because `CONFIG_BOOTLOADER_APP_ROLLBACK_CONFIRM_ON_STARTUP` is enabled by default.

## Version and releases

The version lives in `CMakeLists.txt` (`PROJECT_VER`). It can be overridden from the
command line (`idf.py -DPROJECT_VER=1.2.0 build`), which is what the release workflow
does. Bump it by hand.

To release a version:

1. Merge everything into `master`, wait for the `Build` workflow to pass for both
   targets.
2. Set `PROJECT_VER` in `CMakeLists.txt` to the new version and commit.
3. Tag the commit and push the tag:

   ```sh
   git tag -a v1.2.0 -m "EvLamp 1.2.0"
   git push origin v1.2.0
   ```

   The `Release` workflow runs on any `v*` tag. If a tag has to be redone, force
   update it (this is a personal repository, moving a tag is acceptable) and either
   push it again or start the workflow by hand with the version as the input:
   `gh workflow run release.yml -f version=1.2.0`.
4. The workflow publishes a GitHub release with these assets per target
   (`esp32`, `esp32s3`):

   | Asset | Purpose |
   | --- | --- |
   | `EvLamp-<version>-<target>.bin` | Merged image for offset `0x0`, used by the browser flasher |
   | `EvLamp-<version>-<target>-app.bin` | Application only, for offset `0x10000` |
   | `EvLamp-<version>-<target>-bootloader.bin` | Bootloader, offset `0x1000` (the factory image at `0x1000`) |
   | `EvLamp-<version>-<target>-partition-table.bin` | Partition table, offset `0x8000` |
   | `manifest-<target>.json` | Descriptor for `esp-web-tools` |
   | `SHA256SUMS` | Checksums of all of the above |

5. Check the published release: the assets are there, `manifest-esp32.json` points to
   the assets of the same tag, and `https://unclerus.github.io/EvLamp/flash/` shows
   the new version.

The merged image is produced by `.github/scripts/build-release.sh` with
`esptool merge-bin`. Two rules there are load bearing:

- The flash mode, frequency and size are taken from `build/flash_args`. Forcing
  another mode rewrites the header of the bootloader and the board does not boot.
- `merge-bin` writes the bootloader, the partition table and the application only.
  The NVS partition inside the covered range is erased, but the storage partition at
  `0x310000` is outside of it, so uploaded GIF files survive a full image flash.
  A chip erase (what the web installer offers as "Erase device") wipes them too.

## Browser flasher

`docs/flash/index.html` is a static page that uses `esp-web-tools` from unpkg. It
offers two install buttons, one per target, that read
`../firmware/manifest-<target>.json` — a sibling of the page, not a release asset. The
page also shows the version of the latest release and the manual `esptool`
instructions.

The manifests and the firmware images have to be served from the same origin as the
page. GitHub serves release assets through `release-assets.githubusercontent.com`
without `Access-Control-Allow-Origin`, so the browser refuses the fetch and the
installer fails with "Failed to download manifest". That is why the `Pages` workflow
(`.github/scripts/build-site.sh`) assembles the site itself: it copies `docs/`, then
downloads the binaries of the latest release with `gh release download` into
`firmware/` and writes the manifests next to them. Pages is built from that artifact,
so the page, the manifests and the images share one origin. Nothing is committed to
the repository, and switching the Pages source back to "deploy from a branch" would
break the flasher.

Web Serial works in Chrome and Edge 89+, and in Firefox 151+ where the API is not always
enabled: the `dom.webserial.enabled` preference is off on some builds and whenever Firefox
runs in enterprise policy mode (a `policies.json` is present), so `navigator.serial` is
missing until the user flips the preference in `about:config`. Safari does not implement
Web Serial at all. The page must be opened over HTTPS (the GitHub Pages site qualifies) or
from `localhost`.

After flashing, the board starts an open access point `EvLamp`; the user connects to
it and opens <http://192.168.4.1/>. Keep those two facts in sync with
`main/Kconfig.projbuild` whenever the defaults change: the flasher page and the
README mention them.

## CI

- `Build` runs on every push to `master` and on every pull request, in the
  `espressif/idf:v6.1` container, for `esp32` and `esp32s3`. It must stay green.
- `Release` runs on `v*` tags and on demand. It needs `contents: write` to publish
  the release.
- `Pages` runs on a push to `master` that touches `docs/`, on a published release and
  on demand. It assembles `docs/` plus the latest release binaries into `_site` and
  deploys that artifact, so the flasher gets the firmware from its own origin.
