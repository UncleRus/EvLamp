# EvLamp

Clean implementation of Alex Guyver's FireLamp analogue in pure C for ESP32.

## What it does

Display beautiful effects on one or more matrices of NxN WS2812B/SK6812/APA106/SM16703 LEDs.

### Features

- 36 very beautiful effects from different authors, each with set of parameters
- GIF effect: built-in animations plus your own GIF files uploaded from the web interface
- WiFi connectivity in station or access point modes (support for DHCP/static IP addressing)
- [JSON HTTP API for remote controlling](API.md)
- Embedded webserver for remote controlling from browser

![Web interface](images/web_main.png)

## Compatibility

| Chip | Supported | LED matrices (blocks) |
|---|---|---|
| ESP32 | yes | up to 8 |
| ESP32-S3 | yes | up to 4 |
| ESP32-S2, ESP32-C3, ESP32-C6 and others | no | — |

The number of blocks is limited by the amount of RMT transmit channels: the ESP32 has 8 of them,
the ESP32-S3 has only 4 (although the peripheral itself has 8 channels). The firmware uses one RMT
channel per matrix, so four blocks is the maximum on the ESP32-S3. If more blocks
are configured, the extra ones are disabled at startup with a message in the log.

The ESP32-S3 also has no GPIO22..GPIO25. The default pins for this chip are chosen accordingly
(buttons on 12/13/14, blocks 6 and 7 on 21 and 18), and any pin that does not exist on the current
chip is skipped with a warning instead of aborting the firmware.

## Hardware

You will need:

- ESP32 or ESP32-S3 (see the compatibility table above)
- One or more WS2812B/SK6812/APA106/SM16703 LED matrices
- 4 buttons:
    - Main: long press - On/Off, click - next effect
    - Up/Down: brightness up/down
    - Reset: long press - Reset settings to defaults

You can use the KiCad 7 project located in the [hardware directory](hardware) and containing
an example implementation: a schematic, a simple board and ready-made Gerber files for production
(compatible with JLCPCB requirements).

### LED matrix

The LEDs in the matrix are connected in series like a snake, starting from the bottom row:

![8x8 matrix](images/8x8_matrix.png)

The sizes of the most common matrices:
- 8x8
- 32x8
- 16x16

You can build your own matrix with widely available WS2812B/SK6812/APA106 LED strips.

The dimensions of the matrix side are limited to the range 8..128 and
number of pixels in matrix cannot be more than 1024.

I do not recommend using matrices with a large number of LEDs due to the maximum frame
rate limitations: for a matrix containing 512 LEDs, this limit is 60 fps, and for a matrix of
1024 LEDs maximal fps is 30. It is better to use multiple small matrices.

### Single matrix configuration

To control one matrix, only one GPIO pin of the microcontroller is needed:

![Single matrix](images/single_block.png)

This configuration is the simplest supported.

### Multiple LED matrices (blocks) configuration

You can connect up to 8 LED matrices of the same size to different GPIO pins (up to 4 on the
ESP32-S3) and achieve high resolution rendering of the effect. For example:

![4 blocks configuration example](images/2x2_blocks.png)

### Minimal recommended configuration

1 block, 16x16 LEDs, 100 fps max.

### Maximal recommended configuration

2x4 blocks, each 32x16 LEDs.
Total screen dimensions: 64x64, 4096 LEDs, 60 fps max.

The frame rate is limited by the firmware depending on the total number of LEDs: the requested
value is clamped to the maximum that the current layout can handle.

### Changing LED layout

Configure your LED layout at runtime by API or in browser ("Menu -> LEDs Settings"):

![LED layout configuration](images/web_leds.png)

## GIF effect

The "Gif image" effect plays animated GIFs on the matrix. Four animations are built in
(coin, disk, hero and torch), and any of them can be replaced.

- Open the effect parameters and pick a file in the "File" list.
- "Auto switch" changes the GIF after "Period, s" seconds, either in order or randomly
  ("Random order"), and the period itself can be randomized ("Random period"). A GIF is always
  played at least one full cycle before switching.
- "GIF files" section of the page uploads and deletes your own GIFs.

Up to 16 GIF files can be stored, each one up to 64 KiB and up to 128x128 pixels. Files are kept
in a separate LittleFS partition (960 KiB), so they survive firmware updates of the application;
the built-in animations are copied there on the first boot. Upload, download and delete are also
available through the [API](API.md).

![GIF effect](images/web_gif.png)

## Flashing without ESP-IDF

You do not need a toolchain to get a ready-made firmware: every release ships images for the
ESP32 and the ESP32-S3, and the installer in the browser flashes them over USB.

- Open <https://unclerus.github.io/EvLamp/flash/> in Chrome, Edge, or Firefox 151 and newer
  (in Firefox the `dom.webserial.enabled` preference has to be on, see the note on that page;
  Safari does not support Web Serial at all);
- connect the board over USB - a CP210x or CH340 driver may be needed on Windows;
- put the board into the download mode if it is not detected: hold `BOOT`, tap `EN`, release
  `BOOT`;
- press `Connect`, pick the port, choose the image for your chip (`ESP32` or `ESP32-S3`) and
  confirm. The installer asks whether to erase the device: erasing wipes the settings and the
  uploaded GIF files, flashing without erasing keeps them;
- after the reboot, connect to the `EvLamp` access point and open <http://192.168.4.1/>.

The same images are attached to the release page. `EvLamp-<version>-<target>.bin` is a merged
image to be written at offset `0x0`:

```
esptool.py --chip esp32 -p /dev/ttyUSB0 write_flash 0x0 EvLamp-<version>-esp32.bin
```

## Troubleshooting and reporting issues

Something does not work? Open an issue at
<https://github.com/UncleRus/EvLamp/issues> and describe what you did, what you expected and
what happened instead. The most useful thing you can attach is the boot log of the device: it
tells which pins are used for the LED blocks and the buttons, how the matrix is configured and
what current limit is applied, so most wiring mistakes are visible right away.

To capture the log, connect the board over USB and read the serial port at 115200 baud, for
example:

```
idf.py -p /dev/ttyUSB0 monitor
```

or, without ESP-IDF installed, with any serial terminal. `pyserial` brings one that is enough
for this job:

```
python -m serial.tools.miniterm /dev/ttyUSB0 115200
```

`picocom -b 115200 /dev/ttyUSB0` or `screen /dev/ttyUSB0 115200` work as well. Note that
`esptool` has no `monitor` command: it flashes and talks to the bootloader, not to a running
application.

Press the `EN` button to reboot the board and copy the output starting from `Starting EvLamp`
up to `HTTPD started on port 80`. If the web interface misbehaves, a screenshot of the page and
the request that failed (the browser developer console shows it) also help.

## Wi-Fi connection fallback

A lamp configured as a station does not become a brick when the network it was told to join
disappears, changes its password or moves to another channel. It keeps trying, and after a while
gives you a way back in without a serial cable.

### What happens

- Connection attempts are logged one by one, with a growing delay between them: 1, 2, 4, 8, 16,
  then up to `Maximum delay between connection attempts, seconds` (30 by default), each attempt
  with a random jitter so that several lamps do not retry in lockstep.
- When there is still no address after `Seconds without network before the rescue access point
  starts` (60 by default), the device brings up its own access point and keeps retrying the station
  in the background. The access point takes its name, password and channel from the access point
  settings on the WiFi page: `EvLamp` becomes `EvLamp-Rescue`, an empty password means an open
  network, and the SSID is cut so that the suffix always fits.
- The web interface works there as usual, so the settings can be fixed from a phone or a laptop.
- Once the station gets an address again, the rescue access point stays for `Seconds to keep the
  rescue access point after the network is back` (120 by default) and then goes away. If somebody
  is still connected to it, it waits another 30 seconds and checks again, so an open settings page
  is not yanked from under the user.

### What to do when the lamp is not on your network

1. Look for a network named like your lamp with the `-Rescue` suffix, for example `EvLamp-Rescue`,
   and connect to it with the access point password (empty if the lamp has no password).
2. Open `http://192.168.4.1/` in a browser. The main page shows a banner explaining that the home
   network is unreachable and that this access point is temporary.
3. Open the WiFi settings, enter the correct network name and password for the station, and save.
   The station settings are applied after a reboot, so press the reboot button in the menu.
4. As soon as the lamp joins the network again, the rescue access point disappears after the grace
   period. The lamp stays reachable at its usual address from the access point settings.

The rescue access point normally lives at `192.168.4.1`. If the station is configured with a static
address in `192.168.4.0/24`, it moves to `192.168.5.1` to avoid a routing conflict; the device logs
the address it picked at startup and the banner shows it.

### Turning it off and tuning it

The current state is visible in `GET /api/info` (the `network` object: mode, connection state,
rescue flag, addresses, SSID, RSSI, attempt counter) and as a banner on the main page of the web
interface.

The feature can be switched off at runtime with "Rescue access point when the network is
unreachable" on the WiFi settings page (the `fallback` field of the WiFi settings API). The
timings live in `menuconfig` under "EvLamp configuration -> Default WiFi configuration":

| Option | Default | Meaning |
| --- | --- | --- |
| `Start a rescue access point when the station cannot connect` | on | Initial value of the runtime flag only |
| `Seconds without network before the rescue access point starts` | 60 | How long the lamp waits before helping you |
| `Seconds to keep the rescue access point after the network is back` | 120 | Grace period before the access point goes away |
| `Maximum delay between connection attempts, seconds` | 30 | Ceiling of the retry backoff |

The option "Start a rescue access point..." sets the initial value only: the flag is stored in the
settings, so switching it on the WiFi page survives a reboot. In access point mode the whole
mechanism is idle.

## Firmware update over the air

A device with the two-slot flash layout updates itself over Wi-Fi: the image is uploaded through
the web interface (`Firmware update` in the menu, the item appears only when the partition table
has a spare slot) or with a plain POST request:

```
curl -X POST -H "Content-Type: application/octet-stream" \
     --data-binary @EvLamp-<version>-esp32.bin http://192.168.4.1/api/ota
```

The image is written into the slot that is not running and the lamp restarts into it after about
two seconds. The request body must be an `.bin` file built for the same chip: the upload is
rejected before anything is written when the image header or the application name does not match
this device, and the image is verified again by the bootloader before it is allowed to boot.

There is no rollback button: if the new firmware crashes before it reaches the application, the
bootloader switches back to the previous slot on the next boot. A firmware that starts but
misbehaves has to be replaced by uploading a good one.

The update is not authenticated — see [Security and limitations](#security-and-limitations).

## Changing default settings

You can select GPIOs, set default WiFi config, LED layout and more in `idf.py menuconfig`
(`*** EvLamp configuration ***`).

## How to build firmware

- Setup ESP-IDF v6.1 (the version this firmware is tested with)
- `git clone https://github.com/UncleRus/EvLamp.git`
- `git submodule init --recursive --remote`
- `idf.py set-target esp32` or `idf.py set-target esp32s3`
- `idf.py menuconfig`
- `idf.py build`
- `idf.py erase-flash` (not necessary but recommended)
- `idf.py flash` to upload firmware to ESP

The flash layout is described in `partitions.csv`: two OTA application slots of 1.5 MB each and a
960 KiB storage partition for GIF files. If you are updating a device that was flashed with an
older layout, use the full `idf.py flash` (not `app-flash`), otherwise the partition table and
the storage partition will not match the firmware.

## Security and limitations

There is no authentication and no TLS: anyone who can reach the device on the network can control
the lamp, read or change its settings and upload a new firmware. Run it only in a trusted network
segment, or keep it in access point mode with a password, where the device is reachable only by
clients you let in.

Also keep in mind:

- the web interface and the API serve plain HTTP, so the traffic can be observed in an open or
  untrusted WiFi network;
- no more than 8 LED matrices on the ESP32 and 4 on the ESP32-S3;
- no more than 16 GIF files, 64 KiB each, 128x128 pixels max;
- the LED brightness is limited by two settings on the LEDs settings page: `Max current per LED, mA`
  (take it from the LED datasheet) and `Current limit, mA` (what your power supply can deliver) -
  do not raise the limit beyond what the supply can actually give.
