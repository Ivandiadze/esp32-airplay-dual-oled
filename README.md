# ESP32 AirPlay Receiver with Dual OLEDs

A small AirPlay receiver built around an ESP32-S3 N16R8, a PCM5102A DAC, and two 128×64 SSD1306 displays. The left display shows track information, an animated cassette, and elapsed time. The right display shows separate left and right signal levels. The level meters read the audio before software volume attenuation.

![Approved dual OLED design mockup](docs/display-design.png)

*Design mockup. The actual OLEDs render the interface in monochrome.*

![Assembled ESP32 AirPlay receiver showing the cassette display and stereo level meters](docs/assembled-receiver.webp)

*The assembled receiver playing music, with the cassette on the left OLED and stereo level meters on the right.*

## Version 1.1.0

This release keeps the same pin assignments, display geometry, fonts, meter response and 16-bit I²S path. It targets the ESP32-S3 build described below. Keep the existing AirPlay-only command and NVS settings when updating a working unit.

- Audio starts with a synchronized, decoded frame. A FLUSH that drops the entire queue no longer waits for a packet while holding its lock. Rolling clock estimates evict old samples.
- The receiver releases an active session after 30 seconds without audio packets. A recognized pause allows 15 minutes without RTSP control messages. Keepalives renew that interval. Closing the sender session still ends playback.
- The receiver reuses its listener across Wi-Fi and DHCP changes. A delayed or failed listener startup is retried while connected. Successful connections reset the Wi-Fi retry count.
- Wi-Fi setup ends on its own after the configured delay, even with the status page open. A second five-second BOOT hold returns to a saved station if available. A device without saved credentials stays in setup.
- A missing right OLED is retried every five seconds. The cassette runs independently. After a failed frame transfer the SSD1306 driver retries a full frame after one second.
- Open `/diagnostics` at the receiver’s current address to see firmware, uptime, last reset, AirPlay state, most recent session end and disconnect count. Session history is held in RAM. The same fields are available from `/status.json`.

Each application identifies itself as `1.1.0-<digest>`. The suffix is derived from the build script, overlay manifest and source files. A separate SHA-256 identifies the binary. The script uses `~/squeezelite-dual-oled/squeezelite-v1.1` and checks the base revisions before copying the overlay. Set `AIRPLAY_OFFLINE=1` only with the checked-out dependencies and toolchain already installed.

### Local network control

The receiver runs its own HTTP server. The browser, PowerShell and other HTTP clients can use it while the board is powered independently. Use a trusted local network. The stock command interface uses plain HTTP and accepts commands without a login. Keep it off the public internet.

Use the current address from the router. The examples below use a placeholder. From the repository directory, run the following in PowerShell.

```powershell
$ip = Read-Host "Receiver IPv4 address"
.\tools\receiver.ps1 -Address $ip
.\tools\receiver.ps1 -Address $ip -Command free
.\tools\receiver.ps1 -Address $ip -Command version
```

[The helper](tools/receiver.ps1) supports these three read-only queries. It does not need a serial port or Telnet. The browser's `/diagnostics` page can stay open. Close the main settings page before running console commands because the page and the helper share the same message queue.

| Request | Purpose |
| --- | --- |
| `GET /diagnostics` | Human-readable status, refreshed every four seconds |
| `GET /status.json` | Firmware build ID, uptime, AirPlay state and recent reset or disconnect information |
| `GET /commands.json` | Commands registered with the web UI |
| `POST /commands.json` | Queue a console command using a JSON body such as `{"command":"free"}` |
| `GET /messages.json` | Read and consume pending messages, including console replies |

A successful POST acknowledges the queue entry. The result arrives separately. For regular monitoring, read `/status.json` only. The `free` response reports free heap in bytes. The legacy `version` command reports ESP-IDF and can print `Unknow` for the ESP32-S3. Its flash figure can reflect the configured image size. Use `status.json` for the application version.

Firmware updates use a separate path. On a compatible S3 receiver, the web UI asks the device to boot its existing Recovery application. Recovery accepts a raw application image at `/flash.json`, verifies it, selects the application partition and reboots. Keep power connected. Confirm the new version and `recovery = 0` after reboot. Use a compatible image for the installed partition layout.

### Hardware check

Build `1.1.0-3813e7227e` was installed over Wi-Fi on the assembled S3 receiver. The owner confirmed playback resumed after a long pause. The exact pause duration was not measured. The receiver advertised AirPlay again after a restart. The DAC and OLED settings, AirPlay enable flag, port, autostart and standalone LMS option matched the pre-update checks.

### Tests

Run `python3 tests/regression.py` on Linux with GCC and Python 3. The tests compile selected firmware routines with simulated time, packets, network interfaces and I²C. They cover an empty queue, packet rollover, repeated pauses, timeouts, clock drift, meter levels, Wi-Fi setup, receiver recovery and failed OLED transfers. They do not exercise a physical DAC, radio, screen or phone.

Further hardware checks include timed pauses of 45 seconds, 5 minutes and 15 minutes, sender disconnect, DHCP changes and Wi-Fi setup. Compare the uptime and last session end in diagnostics. Confirm sound, both OLEDs and the status LED.

## Wiring

```mermaid
flowchart LR
    USB["5 V USB-C supply"] --> COM["ESP32-S3 COM USB-C"]
    COM --> ESP["ESP32-S3 N16R8"]
    ESP -->|"GPIO5 BCK · GPIO6 LRCK · GPIO7 DATA"| DAC["PCM5102MK 2.0 DAC"]
    ESP -->|"GPIO8 SDA · GPIO9 SCL"| LEFT["Left SSD1306"]
    ESP -->|"GPIO10 SDA · GPIO11 SCL"| RIGHT["Right SSD1306"]
    ESP -->|"5Vin · GND"| DAC
    ESP -->|"3V3 · GND"| LEFT
    ESP -->|"3V3 · GND"| RIGHT
    DAC -->|"RCA line out"| AMP["Amplifier or powered speakers"]
```

| Module | Signal | ESP32-S3 pin |
| --- | --- | --- |
| PCM5102MK 2.0 DAC | BCK / LRCK / DATA | GPIO5 / GPIO6 / GPIO7 |
| PCM5102MK 2.0 DAC | VCC / GND | 5 V / GND |
| Left SSD1306 | SDA / SCL | GPIO8 / GPIO9 |
| Right SSD1306 | SDA / SCL | GPIO10 / GPIO11 |
| Both SSD1306 modules | VCC / GND | 3V3 / GND |

Set the DAC format jumper to I²S. Both OLEDs can use address 0x3C because they are on separate I²C buses. With USB power, the diagram assumes that the board routes USB 5 V to its 5Vin pin. Confirm this on your board revision. Use a common ground.

## Wi-Fi setup

After the receiver boots, hold **BOOT** for five seconds. Join the temporary **squeezelite-…** Wi-Fi network on your phone and open **http://192.168.4.1**. Choose your local network and reconnect your phone to it. Holding BOOT during reset enters the ESP32 bootloader instead.

The onboard RGB LED on GPIO48 shows cyan during setup or connection, red after a connection error, and green after a successful connection. GPIO48 is the wiring assumption for this board. Once connected, select the receiver in the phone's AirPlay menu.

## Build and configure

This repository contains the project-specific changes and a build script. The script downloads the Squeezelite-ESP32 base and ESP-IDF, applies the local changes, and builds the ESP32-S3 firmware. Run it in Ubuntu or WSL with Git, Python 3 and venv, CMake, and Ninja available.

```sh
bash work/build-dual-oled-wsl.sh
```

The application image is written to `outputs/squeezelite-dual-oled.bin`. The build log shows the full flash command and partition addresses for a fresh board. For an existing installation with the same partition layout, the application partition starts at `0x150000`.

| NVS setting | Example value |
| --- | --- |
| `autoexec` | `1` |
| `enable_airplay` | `1` |
| `dac_config` | `model=I2S,bck=5,ws=6,do=7` |
| `i2c_config` | `sda=8,scl=9,port=1,speed=100000` |
| `display_config` | `I2C,driver=SSD1306,width=128,height=64,address=60,stereo_oled` |

### AirPlay without an LMS server

Keep `autoexec` and `enable_airplay` set to `1`. In the web panel's NVS Editor, append `-s -disable` to the existing `autoexec1` command, save the setting, and reboot. Preserve your existing output options and device name. If the command already contains an `-s` server option, replace that option and its argument with `-s -disable`.

Example:

```sh
squeezelite -o I2S -b 500:2000 -d all=info -C 30 -W -n squeezelite-airplay -s -disable
```

This keeps the audio process running with AirPlay enabled and skips the LMS connection. Use this setting for an AirPlay-only receiver. In one pause test, the audio process exited and the firmware logged `Rebooting in 60 sec` while Wi-Fi remained connected. The issue has not recurred in initial testing with LMS disabled. A sender may still close its AirPlay session during a long pause.

## Upstream and licensing

- [Squeezelite-ESP32 base](https://github.com/sle118/squeezelite-esp32/tree/feba031be516892b8c3924ebb462076d6f697189), release tag `S3-i2s.16.1779.master-v4.3`.
- [ESP-IDF v4.4.8](https://github.com/espressif/esp-idf/tree/e499576efdb086551abe309a72899302f82077b7).
- Upstream copyright and license notices are retained in the source files. See the upstream repositories for dependency notices.
- The additional Cyrillic bitmap glyphs are rasterized from DejaVu Sans. See [the font license](licenses/DejaVu.txt).
