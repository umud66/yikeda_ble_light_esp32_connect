# Coral Light ESP32 Gateway

ESP-IDF test gateway for the supplied Gizwits / Suodi coral-light mini-program protocol.

## What it does

1. Starts an **open Wi-Fi AP** named `CoralLight-ESP32` (no password).
2. Starts an HTTP server on port 80. Default address: `http://192.168.4.1/`.
3. Scans for `XPG-GAgent-YOUR_DEVICE_ID`.
4. Connects as a BLE GATT client.
5. Discovers service `ABF0` and characteristic `ABF7`.
6. Enables ABF7 notifications.
7. Sends GAgent Bind (`0006`), extracts the returned passcode (`0007`), sends Login (`0008`), and waits for Login response (`0009`).
8. When the web page reports `READY`, the **开灯 / 关灯** buttons send the reconstructed `onOff` datapoint frames.
9. Prints BLE state, TX/RX chunks, complete reassembled GAgent frames, commands, errors, and passcode to the serial log.

There is also a raw HEX sender in the web UI for protocol testing.

## Supported hardware

Use an ESP32 family target that has **both Wi-Fi and BLE**, such as ESP32, ESP32-C3, or ESP32-S3. ESP32-S2 has Wi-Fi but no BLE and cannot run this gateway.

The code is aimed at ESP-IDF 5.x and uses the Bluedroid GATT client APIs.

## Build

Open an ESP-IDF terminal in this directory:

```bash
idf.py set-target esp32
idf.py build
idf.py -p COM5 flash monitor
```

Change `esp32` and `COM5` to your board / serial port as needed.

If your existing project configuration overrides `sdkconfig.defaults`, verify in `idf.py menuconfig` that Bluetooth is enabled and the Bluedroid host is selected.

## First test

1. Power the coral lamp and make sure the WeChat mini-program is disconnected from it (many BLE peripherals accept only one central connection).
2. Flash this project and open serial monitor.
3. Watch for roughly this state sequence:

```
scanning
connecting
discovering
subscribing
binding
logging_in
ready
```

4. On a phone/computer connect to the open AP:

```
CoralLight-ESP32
```

5. Browse to:

```
http://192.168.4.1/
```

6. Wait until `BLE 状态` shows `ready / READY`.
7. Test `关灯`, then `开灯`.

## Serial commands

The monitor also accepts:

```text
on
off
status
reconnect
raw 0000000303000006
help
```

## Configuration

Edit `main/app_config.h` if the device name changes:

```c
#define CORAL_TARGET_NAME "XPG-GAgent-YOUR_DEVICE_ID"
```

The current target was identified from the supplied logs. The service / characteristic are also configurable there.

## Expected protocol packets

Bind:

```text
00 00 00 03 03 00 00 06
```

Power OFF:

```text
00 00 00 03 0E 00 00 93 00 00 00 00 11 00 00 00 00 01 00
```

Power ON:

```text
00 00 00 03 0E 00 00 93 00 00 00 00 11 00 00 00 00 01 01
```

The ON/OFF packets are source-derived and cross-checked against the 22-byte ATT PDU lengths in the supplied Android log, but they still need the first real-hardware confirmation. The web UI and serial logs are intentionally verbose for this reason.

See `PROTOCOL_NOTES.md` for the reverse-engineered framing details.

## If it does not reach READY

Copy the serial log beginning at `Found target` through the failure point. The most useful lines are:

- ABF0 service / ABF7 characteristic discovery
- CCCD subscription result
- `TX packet`
- `Notify chunk`
- `RX complete GAgent frame`
- `GAgent CMD=...`

The raw HEX box can also be used to test frames without reflashing firmware.

## Docker ESP-IDF scripts

The project includes shell scripts for an ESP-IDF Docker workflow. By default they use:

```text
espressif/idf:latest
```

Override the image if your local setup uses another ESP-IDF tag/image:

```bash
export IDF_DOCKER_IMAGE=espressif/idf:release-v5.5
```

### Build

Default target is `esp32`:

```bash
./build.sh
```

Or specify a target:

```bash
./build.sh esp32c3
./build.sh esp32s3
```

You may also use the generic wrapper:

```bash
./docker-idf.sh idf.py menuconfig
./docker-idf.sh idf.py build
```

### Flash with a specified serial port

`flash.sh` 会在宿主机直接调用 esptool 写入构建生成的 bootloader、分区表和应用镜像，
不使用 Docker，也不通过 `idf.py flash` 执行烧录。请先在宿主机安装 `esptool`
（例如 `brew install esptool`）。

Flash only (uses the host-installed `esptool`):

```bash
./flash.sh /dev/ttyUSB0
```

or:

```bash
./flash.sh /dev/ttyACM0
```

Flash and immediately open the serial monitor:

```bash
./flash.sh /dev/ttyUSB0 monitor
```

Change flashing baud rate if needed:

```bash
FLASH_BAUD=921600 ./flash.sh /dev/ttyUSB0
```

Open monitor only:

```bash
./monitor.sh /dev/ttyUSB0
```

The flash/monitor scripts pass the selected host serial device into Docker using:

```text
--device /dev/ttyUSB0:/dev/ttyUSB0
```

This is intended for a Linux Docker host. If Docker itself is running inside a VM/WSL environment, the USB serial device must first be exposed to that Linux environment.

Optional extra `docker run` arguments can be supplied with `DOCKER_EXTRA_ARGS`, for example:

```bash
DOCKER_EXTRA_ARGS='--network host' ./build.sh
```
