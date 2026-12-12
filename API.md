# API

EvLamp provides a simple API based on HTTP GET and POST requests containing JSON data.

All requests that change the state of the device are POST requests and must be sent with the
`Content-Type: application/json` header. The server does not send CORS headers and rejects
requests whose `Origin` header does not match the address of the device, so the API cannot be
called from a web page hosted on another site.

---

## Contents

- [Get firmware information](#get-firmware-information)
- [Get current WiFi settings](#get-current-wifi-settings)
- [Set WiFi settings](#set-wifi-settings)
- [Get current LED settings](#get-current-led-settings)
- [Set LED settings](#set-led-settings)
- [Reset system settings](#reset-system-settings)
- [Reboot device](#reboot-device)
- [Get current lamp state](#get-current-lamp-state)
- [Set lamp state](#set-lamp-state)
- [Get full list of effects and its parameters](#get-full-list-of-effects-and-its-parameters)
- [Reset parameters of all effects](#reset-parameters-of-all-effects)
- [Get current effect parameters](#get-current-effect-parameters)
- [Set effect parameters](#set-effect-parameters)
- [Get list of GIF files](#get-list-of-gif-files)
- [Upload a GIF file](#upload-a-gif-file)
- [Download a GIF file](#download-a-gif-file)
- [Delete a GIF file](#delete-a-gif-file)
- [Upload a firmware image](#upload-a-firmware-image)

---

## Get firmware information

### Request

**GET** `/api/info`

### Response

```jsonc
{
  "app_name": <String, Application name, usually "EvLamp">,
  "app_version": <String, Application version>,
  "build_date": <String, Application build date>,
  "idf_ver": <String, Version of used ESP-IDF>,
  "ota": <Boolean, True when the device has a spare application slot for firmware updates>,
  "network": {
    "mode": <String, "ap", "sta" or "apsta" when the rescue access point is up>,
    "connected": <Boolean, the station has an address>,
    "rescue_ap": <Boolean, the rescue access point is running>,
    "ip": <String, Address of the device, empty when there is none>,
    "ssid": <String, Configured station SSID, absent in access point mode>,
    "rssi": <Number, Signal level in dBm, present when the station is connected>,
    "attempts": <Number, Connection attempts made since the last success>,
    "rescue_ap_ssid": <String, SSID of the rescue access point, "<AP SSID>-Rescue". Present only when rescue_ap is true>,
    "rescue_ap_ip": <String, Present only when rescue_ap is true>
  }
}
```

**Example**

```json
{
  "app_name": "EvLamp",
  "app_version": "0.6.3",
  "build_date": "May  2 2022",
  "idf_ver": "v5.0-dev-1829-ge29e96101d-dirty",
  "network": {
    "mode": "ap",
    "connected": false,
    "rescue_ap": false,
    "ip": "192.168.4.1",
    "attempts": 0
  }
}
```

---

## Get current WiFi settings

### Request

**GET** `/api/settings/wifi`

### Response

```jsonc
{
  "mode": <Integer, WiFi mode. 1 - Station, 2 - Access point>,
  "fallback": <Boolean, raise the rescue access point when the station cannot connect>,
  "ip": {
    /* IP settings for both AP and station modes */
    "dhcp": <Boolean, DHCP client enable in station mode>,
    "ip": <String, IP address. In station mode only makes sense if DHCP client is disabled>,
    "netmask": <String, Network mask. In station mode only makes sense if DHCP client is disabled>,
    "gateway": <String, Gateway IP address. In station mode only makes sense if DHCP client is disabled>,
    "dns": <String, IP-address of DNS server. In station mode only makes sense if DHCP client is disabled, 
          in AP mode used as fallback DNS server'>
  },
  "ap": {
    /* Access Point settings, only makes sense in AP mode */
    "ssid": <String, SSID of Access Point>,
    "channel": <Integer, Channel number>,
    "password_set": <Boolean, true if the Access Point is password protected. The password itself is never returned>,
  },
  "sta": {
    /* Station settings, only makes sense in station mode */
    "ssid": <String, Contains the SSID of the network being connected to in station mode>,
    "password_set": <Boolean, true if a password of the network is saved. The password itself is never returned>,
  }
}
```

**Example**

```json
{
  "mode": 1,
  "fallback": true,
  "ip": {
    "dhcp": true,
    "ip": "192.168.1.1",
    "netmask": "255.255.255.0",
    "gateway": "192.168.1.1",
    "dns": "192.168.1.1"
  },
  "ap": {
    "ssid": "EvLamp",
    "channel": 6,
    "password_set": false
  },
  "sta": {
    "ssid": "MyHomeWiFi",
    "password_set": true
  }
}
```

---

## Set WiFi settings

### Request

**POST** `/api/settings/wifi`

```jsonc
{
  "mode": <Integer, WiFi mode. 1 - Station, 2 - Access point>,
  "fallback": <Boolean, raise the rescue access point when the station cannot connect>,
  "ip": {
    /* IP settings for both AP and station modes */
    "dhcp": <Boolean, DHCP client enable in station mode>,
    "ip": <String, IP address. In station mode only makes sense if DHCP client is disabled>,
    "netmask": <String, Network mask. In station mode only makes sense if DHCP client is disabled>,
    "gateway": <String, Gateway IP address. In station mode only makes sense if DHCP client is disabled>,
    "dns": <String, IP-address of DNS server. In station mode only makes sense if DHCP client is disabled, 
          in AP mode used as fallback DNS server'>
  },
  "ap": {
    /* Access Point settings, only makes sense in AP mode */
    "ssid": <String, SSID of Access Point>,
    "channel": <Integer, Channel number, 0 - pick automatically, otherwise 1..11. Higher
                channels are rejected: the driver runs with the worldwide country code,
                which does not allow them>,
    "password": <String, Optional. 8..63 characters - set a new WPA2 password,
                 empty string - remove the password, the Access Point becomes open,
                 omitted - keep the saved password>,
  },
  "sta": {
    /* Station settings, only makes sense in station mode */
    "ssid": <String, Contains the SSID of the network being connected to in station mode>,
    "password": <String, Optional. 8..63 characters - set a new password,
                 empty string - the network is open,
                 omitted - keep the saved password>,
  }
}
```

### Response

```jsonc
{
  "result": <Integer, Result code. 0 - no errors>,
  "name": <String, Name of the result code, "ESP_OK" for result code 0>,
  "message": <String, Error message if result code != 0>
}
```

---

## Get current LED settings

### Request

**GET** `/api/settings/leds`

### Response

```jsonc
{
  "block_width": <Integer, single block (LED matrix) width (number of columns), 8..128>,
  "block_height": <Integer, single block (LED matrix) height (number of rows), 8..128>,
  "horizontal_blocks_count": <Integer, number of blocks horizontally>,
  "vertical_blocks_count": <Integer, number of blocks vertically>,
  "type": <Integer, Type of LEDs. 0 - WS2812, 1 - SK6812, 2 - APA106, 3 - SM16703>,
  "surface_rotation": <Integer, Rotation of the whole surface clockwise: 0 - none, 1 - 90°, 2 - 180°, 3 - 270°>,
  "led_current": <Integer, Current consumed by a single LED at full brightness in milliamps, 1..255.
                  Take it from the LED datasheet: 60 for WS2812B, 80 for SK6812 RGBW.>,
  "current_limit": <Integer, Approximate limit of current consumed by all LEDs in milliamps.
                   The larger this value, the higher the maximum brightness.>,
}
```

*Note: The total number of blocks (horizontal_blocks_count * vertical_blocks_count) should not be more than 8*

**Example**

Single 16x16 WS2812B matrix:

```json
{
  "block_width": 16,
  "block_height": 16,
  "horizontal_blocks_count": 1,
  "vertical_blocks_count": 1,
  "type": 0,
  "surface_rotation": 0,
  "led_current": 60,
  "current_limit": 5000
}
```

---

## Set LED settings

### Request

**POST** `/api/settings/leds`

```jsonc
{
  "block_width": <Integer, single block (LED matrix) width (number of columns), 8..128>,
  "block_height": <Integer, single block (LED matrix) height (number of rows), 8..128>,
  "horizontal_blocks_count": <Integer, number of blocks horizontally>,
  "vertical_blocks_count": <Integer, number of blocks vertically>,
  "type": <Integer, Type of LEDs. 0 - WS2812, 1 - SK6812, 2 - APA106, 3 - SM16703>,
  "surface_rotation": <Integer, Rotation of the whole surface clockwise: 0 - none, 1 - 90°, 2 - 180°, 3 - 270°>,
  "led_current": <Integer, Current consumed by a single LED at full brightness in milliamps, 1..255.
                  Take it from the LED datasheet: 60 for WS2812B, 80 for SK6812 RGBW.>,
  "current_limit": <Integer, Approximate limit of current consumed by all LEDs in milliamps.
                   The larger this value, the higher the maximum brightness.>,
}
```

### Response

```jsonc
{
  "result": <Integer, Result code. 0 - no errors>,
  "name": <String, Name of the result code, "ESP_OK" for result code 0>,
  "message": <String, Error message if result code != 0>
}
```

---

## Reset system settings

Resets all system settings including both WiFi and LED settings to default values.
After resetting device must be rebooted.

### Request

**POST** `/api/settings/reset`

The request body is ignored, but the `Content-Type: application/json` header is still required:

### Response

```jsonc
{
  "result": <Integer, Result code. 0 - no errors>,
  "name": <String, Name of the result code, "ESP_OK" for result code 0>,
  "message": <String, Error message if result code != 0>
}
```

---

## Reboot device

### Request

**POST** `/api/reboot`

The request body is ignored, but the `Content-Type: application/json` header is still required.

```bash
curl -X POST -H "Content-Type: application/json" -d '{}' http://192.168.4.1/api/reboot
```

### Response

No response, device just reboots.

---

## Get current lamp state

### Request

**GET** `/api/lamp/state`

### Response

```jsonc
{
  "on": <Boolean, true - Lamp is on, false - Lamp is off>,
  "effect": <Integer, Current effect ID, 0-based>,
  "brightness": <Integer, LED matrix brightness, 0..255>,
  "fps": <Integer, Frames per seconds, 1..120>,
  "fps_limit": <Integer, Maximum FPS supported by the current block size>
}
```

---

## Set lamp state

With this function you can switch LEDs on and off, change current effect, brightness and FPS.

### Request

**POST** `/api/lamp/state`

```jsonc
{
  "on": <Boolean, true - Lamp is on, false - Lamp is off>,
  "effect": <Integer, Selected effect ID, 0-based>,
  "brightness": <Integer, LED matrix brightness, 0..255>,
  "fps": <Integer, Frames per seconds, 1..120, higher values are limited to fps_limit>
}
```

Any item in request can be omitted. For example, you can switch off the lamp with this POST:
```json
{ "on": false }
```
or change effect to "Fire" (id = 1) and set brightness:
```json
{ "effect": 1, "brightness": 50 }
```

### Response

```jsonc
{
  "result": <Integer, Result code. 0 - no errors>,
  "name": <String, Name of the result code, "ESP_OK" for result code 0>,
  "message": <String, Error message if result code != 0>
}
```

---

## Get full list of effects and its parameters

### Request

**GET** `/api/effects`

### Response

```jsonc
[
  {
    "name": <String, Effect name>,
    "params": [
      {
        "name": <String, Parameter name>,
        "min": <Integer, Minimal value>,
        "max": <Integer, Maximal value>,
        "default": <Integer, Default value>,
        "value": <Integer, Current value>,
        "type": <Integer, Parameter type. 0 - range, 1 - boolean, 2 - enum>,
        "items": [ <String, Optional, human readable names of the enum values> ]
      },
      ...
    ]
  },
  ...
]
```

The effect index in the response array is the effect ID.
The parameter's index in the effect's parameter list is the parameter ID.

Parameters of the enum type accept a value from `min` to `max` like any other parameter, but the
`items` array gives every value a human readable label: `items[n]` describes the value `n`. A client
is free to show the raw number instead, so the API is the same for all parameter types.

**Example**

```json
[{
    "name": "Color lamp",
    "params": [{
        "name": "Red",
        "min": 0,
        "max": 255,
        "default": 255,
        "value": 255
      }, {
        "name": "Green",
        "min": 0,
        "max": 255,
        "default": 159,
        "value": 159
      }, {
        "name": "Blue",
        "min": 0,
        "max": 255,
        "default": 70,
        "value": 70
      }]
  },
  {
    "name": "Fire",
    "params": [{
        "name": "Palette",
        "min": 0,
        "max": 7,
        "default": 0,
        "value": 0
      }, {
        "name": "Scale",
        "min": 10,
        "max": 100,
        "default": 60,
        "value": 60
      }]
  },
  ... 
  {
    "name": "Fireflies",
    "params": [{
        "name": "Number of fireflies",
        "min": 4,
        "max": 48,
        "default": 16,
        "value": 16
      }, {
        "name": "Chaotic movements",
        "min": 0,
        "max": 1,
        "default": 1,
        "value": 1
      }, {
        "name": "Speed",
        "min": 1,
        "max": 255,
        "default": 255,
        "value": 255
      }, {
        "name": "Update time",
        "min": 1,
        "max": 10,
        "default": 3,
        "value": 3
      }]
  }]
```

---

## Reset parameters of all effects

### Request

**POST** `/api/effects/reset`

The request body is ignored, but the `Content-Type: application/json` header is still required:

### Response

```jsonc
{
  "result": <Integer, Result code. 0 - no errors>,
  "name": <String, Name of the result code, "ESP_OK" for result code 0>,
  "message": <String, Error message if result code != 0>
}
```

---

## Get current effect parameters

### Request

**GET** `/api/lamp/effect`

### Response

```jsonc
{
  "effect": <Integer, Current effect ID, 0-based>,
  "has_files": <Boolean, The effect works with the GIF files stored on the device>,
  "params": [
    {
      "name": <String, Parameter name>,
      "min": <Integer, Minimal value>,
      "max": <Integer, Maximal value>,
      "default": <Integer, Default value>,
      "value": <Integer, Current value>,
      "type": <Integer, Parameter type. 0 - range, 1 - boolean, 2 - enum>,
      "items": [ <String, Optional, human readable names: file names for the GIF file list parameter, labels for the enum values> ]
    },
    ...
  ]
}
```

**Example**

```json
{
  "effect": 1,
  "params": [
    {
      "name": "Palette",
      "min": 0,
      "max": 7,
      "default": 0,
      "value": 0
    },
    {
      "name": "Scale",
      "min": 10,
      "max": 100,
      "default": 60,
      "value": 60
    }
  ]
}
```

---

## Set effect parameters

### Request

**POST** `/api/lamp/effect`

```jsonc
{
  "effect": <Integer, Effect ID, 0-based>,
  "params": [
    <Integer, 0 parameter value>,
    ...
    <Integer, n parameter value>,
  ]
}
```

**Example**

Set Palette = 1 and Scale = 60 for the "Fire" effect. 

```json
{
  "effect": 1,
  "params": [ 1, 60 ]
}
```

### Response

```jsonc
{
  "result": <Integer, Result code. 0 - no errors>,
  "name": <String, Name of the result code, "ESP_OK" for result code 0>,
  "message": <String, Error message if result code != 0>
}
```

---

## Get list of GIF files

The GIF effect plays GIF files stored on the device. The device ships with four GIFs in the
`g00.gif`..`g03.gif` slots, and any of them can be deleted or replaced. Slots are numbered
`g00.gif`..`g15.gif`; deleting a file frees its slot and the next upload takes the lowest free slot.

### Request

**GET** `/api/gifs`

### Response

```jsonc
{
  "gifs": [
    {
      "name": <String, File name, e.g. "g00.gif">,
      "size": <Integer, File size in bytes>
    },
    ...
  ],
  "max_file_size": <Integer, Maximum accepted GIF size in bytes>,
  "max_files": <Integer, Number of available slots>
}
```

---

## Upload a GIF file

The file is placed into the lowest free slot, its name is assigned by the device.

### Request

**POST** `/api/gifs`

The request body is the raw GIF file, `Content-Type: image/gif` is required. Maximum size is
64 KiB; the GIF must be a valid image, frames larger than 128x128 pixels are not supported.
The body is written to the storage partition while it is received, so the upload itself does not
need memory for the whole file.

```bash
curl -X POST -H "Content-Type: image/gif" --data-binary @cat.gif http://192.168.4.1/api/gifs
```

### Response

```jsonc
{
  "result": <Integer, Result code. 0 - no errors>,
  "name": <String, Name of the result code, "ESP_OK" for result code 0>,
  "message": <String, Error message if result code != 0>
}
```

---

## Download a GIF file

### Request

**GET** `/api/gifs/file?name=g00.gif`

### Response

Raw GIF file with `Content-Type: image/gif`.

---

## Delete a GIF file

### Request

**POST** `/api/gifs/delete`

```jsonc
{
  "name": <String, File name to delete, e.g. "g00.gif">
}
```

### Response

```jsonc
{
  "result": <Integer, Result code. 0 - no errors>,
  "name": <String, Name of the result code, "ESP_OK" for result code 0>,
  "message": <String, Error message if result code != 0>
}
```

---

## Upload a firmware image

The request body is the `.bin` file produced by the build, it is streamed into the application
slot that is not running. The update is not authenticated: the only checks are that the image
is a signed-off EvLamp build for this chip and that it fits into the slot. A failed update leaves
the current firmware in place: the bootloader falls back to it when the new image does not start.

The lamp restarts about two seconds after a successful upload.

### Request

**POST** `/api/ota`

Header: `Content-Type: application/octet-stream`

Body: raw firmware image, e.g. `EvLamp-<version>-esp32.bin`.

```bash
curl -X POST -H "Content-Type: application/octet-stream" \
     --data-binary @EvLamp-<version>-esp32.bin http://192.168.4.1/api/ota
```

### Response

```jsonc
{
  "result": <Integer, Result code. 0 - no errors>,
  "name": <String, Name of the result code, "ESP_OK" for result code 0>,
  "message": <String, Human readable message>
}
```

### Error codes

| `name`                       | Meaning                                                     |
|------------------------------|-------------------------------------------------------------|
| `ESP_ERR_NOT_SUPPORTED`      | The partition table has no spare application slot           |
| `ESP_ERR_INVALID_ARG`        | Not an EvLamp image for this chip, an empty request body, or a wrong `Content-Type` |
| `ESP_ERR_INVALID_SIZE`       | The image is larger than the application slot               |
| `ESP_ERR_NO_MEM`             | Not enough memory for the upload buffer                     |
| `ESP_FAIL`                   | The connection broke before the whole body was received     |
| `ESP_ERR_OTA_VALIDATE_FAILED`| The image was written but rejected by the image verifier    |
