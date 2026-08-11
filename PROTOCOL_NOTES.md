# Protocol notes (current reverse-engineering result)

These values come from the supplied Android Bluetooth logs and the supplied WeChat mini-program wxapkg files.

## BLE transport

- Target name: `XPG-GAgent-YOUR_DEVICE_ID`
- GATT service: `0000ABF0-0000-1000-8000-00805F9B34FB`
- Characteristic: `0000ABF7-0000-1000-8000-00805F9B34FB`
- ABF7 properties observed in Android cache: `0x14` = Write Without Response + Notify
- Android log observed ABF7 value handle `0x0010`, CCCD `0x0011`
- Mini-program writer splits outgoing buffers into 20-byte BLE writes with a short delay.

## GAgent framing

Header: `00 00 00 03`

Then a variable-length payload length (7-bit groups), followed by:

- flag: 1 byte
- command: 2 bytes, big-endian textual representation in the JS parser
- command-dependent payload

Known commands used here:

- `0006` Bind request
- `0007` Bind response (contains 2-byte passcode length + ASCII passcode)
- `0008` Login request (contains passcode)
- `0009` Login response (`content[0] == 0` means success in the supplied SDK)
- `0093` App -> device datapoint command
- `0094` Device -> app datapoint response/status

## Bind

```
00 00 00 03 03 00 00 06
```

## Power datapoint

The lamp template calls `sendCmdLimit({onOff: ...})`. `onOff` is datapoint 1, Boolean.
The product uses the adaptive / variable-length datapoint action (`0x11`).
The reconstructed product datapoint space reaches ID 34, so the mask is five bytes; selecting only DP1 yields `00 00 00 00 01`.

OFF:

```
00 00 00 03 0E 00 00 93 00 00 00 00 11 00 00 00 00 01 00
```

ON:

```
00 00 00 03 0E 00 00 93 00 00 00 00 11 00 00 00 00 01 01
```

Each frame is 19 bytes. The supplied Android log showed the two likely power writes as 22-byte ATT PDUs, consistent with 3 bytes of ATT Write Command overhead + 19 bytes of value.

## Product identification

- Product name in mini-program data: `蓝牙水族灯`
- productKey: `c25270dec5c84e44b7086b6270b6c0af`
- template: `com.gizwits.wx.suodi.waterLight`
- transport: BLE

This project intentionally keeps the GAgent codec in a separate source file so additional datapoints can be added later.
