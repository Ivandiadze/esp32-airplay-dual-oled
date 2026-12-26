# ESP32 AirPlay Receiver with Dual OLEDs

A small AirPlay receiver built around an ESP32-S3 N16R8, a PCM5102A DAC, and two 128×64 SSD1306 displays. The left display shows track information, an animated cassette, and elapsed time. The right display shows separate left and right signal levels. The level meters read the audio before software volume attenuation.

![Dual OLED screen layouts for AirPlay 1.2.2](docs/display-design.png)

*Display preview for firmware 1.2.2. The two SSD1306 panels each render 128 × 64 monochrome pixels.*

[![Firmware 1.3.3](https://img.shields.io/badge/firmware-1.3.3-167d77)](#firmware-downloads) · [Wiring](#wiring) · [First setup](#wi-fi-setup) · [Recovery](#password-recovery)

## Firmware downloads

- [Update an existing receiver](https://raw.githubusercontent.com/Ivandiadze/esp32-airplay-dual-oled/main/firmware/1.3.3/airplay-1.3.3.bin) — `airplay-1.3.3.bin`
- [Install on a blank board](https://raw.githubusercontent.com/Ivandiadze/esp32-airplay-dual-oled/main/firmware/1.3.3/airplay-1.3.3-factory.bin) — `airplay-1.3.3-factory.bin`
- [SHA-256 checksums](https://raw.githubusercontent.com/Ivandiadze/esp32-airplay-dual-oled/main/firmware/1.3.3/SHA256SUMS.txt) — `SHA256SUMS.txt`

## Version 1.3.3

[Latest release](https://github.com/Ivandiadze/esp32-airplay-dual-oled/releases/latest) · [Enclosure CAD](Case_design.STEP)

This release fixes retries at the end of the packet queue and across sequence rollover. It retries missing packets sooner and uses short fades when recovery fails. The display layout and wiring are unchanged.

Open **/diagnostics** on the receiver to check the latest 32 audio events. Start with normal playback. The local tone is optional and requires confirmation.

- [1.3.3 packet recovery and event log](docs/diagnostics-1.3.3.md)
- [1.3.2 volume smoothing and I2S output checks](docs/diagnostics-1.3.2.md)
- [1.3.1 live Wi-Fi signal, AirPlay counters and OLED test](docs/diagnostics-1.3.1.md)

### Setup introduced in 1.3.0

New receivers use a private setup network and a single phone form for the admin password and home Wi-Fi. The public images have no shared admin password. Existing installations keep their credentials and custom pin assignments.

### Install over USB in a browser

1. Check the [wiring](#wiring) and connect both displays before first use. This build targets the **ESP32-S3 N16R8** board shown in the diagram. Use one power source and a USB data cable.
2. Download **airplay-1.3.3-factory.bin** from [Firmware downloads](#firmware-downloads). Compare its SHA-256 with **SHA256SUMS.txt**. The factory file includes the bootloader, partition table, OTA selector, Recovery and application.
3. For a blank board, open [Espressif ESP Tool](https://espressif.github.io/esptool-js/) in desktop Chrome or Edge. Connect to the board's serial port. If needed, hold BOOT, tap RESET and release BOOT. Confirm the detected chip is ESP32-S3.
4. In Program select the factory file as the only image, set address **0x0** and write it. Leave power connected until complete. Reset the board. A full factory write replaces firmware and can clear credentials. On a used board, back up first and erase the full chip only if intentionally starting over.
5. Continue with [phone setup](#wi-fi-setup). No desktop tools are needed after flashing.

**Existing receiver** — use **airplay-1.3.3.bin** only for an application update on the matching S3 layout (OTA slot at 0x150000). Sign in, enter Recovery and upload the application. Do not upload the factory file there. Updating only the application leaves the previous Recovery and its security behavior in place. Save the original password before upgrading from 1.2.

### Verification status

Host tests cover setup, access controls, timers, audio and display rendering. The full blank-board install and the phone captive window still need physical validation. Check both OLEDs, sound, power cycling and password recovery after installation.

## Version 1.2.2

The left OLED shows Paused and a double bar in place of the phone while preserving the cassette, title and position. When a sender ends RTSP mid-track with TEARDOWN, the display keeps the last frame until sleep or a new connection (180 seconds if sleep is disabled). Intentional disconnection can look identical. This is a display hint only. The receiver releases the session immediately. Network failure and timeout still clear the playback screen. Build output is `outputs/airplay-1.2.2.bin`.

## Version 1.2.1

After PAUSE a subsequent FLUSH can rearm RTP without another RECORD. The sequence check still rejects packets older than the new boundary. Session timeouts are unchanged. The right OLED uses 16 full-width segments per channel with peak markers. The left panel keeps its reference layout. The application is `outputs/airplay-1.2.1.bin`.

## Version 1.2.0

This ESP32-S3 application retains the sender gain in RAM across pause and reconnect. It accepts multi-line SET_PARAMETER messages, honors mute and ramps the first 150 ms of output. Session deadlines and the pre-gain stereo tap are unchanged. The two SSD1306 panels use the supplied XBM sprites and a live native pixel renderer. Clock sync runs asynchronously. Set string keys `oled_sleep` (seconds, default 180, zero disables sleep) and `oled_tz` (POSIX TZ, default Berlin with DST) and restart. Setup, a new stream or an authenticated interaction wakes the panels.

Legacy 1.2 builds generated a local initial password in `~/.config/dual-oled/setup-password`. Version 1.3 does not read that file. Existing NVS verifiers still work.

**Trusted LAN only.** HTTP exposes credentials, cookies and commands to interception. Isolate administration from untrusted clients and never forward ports. An existing factory Recovery partition remains separate and can accept unauthenticated updates while active. Use it only on a trusted network. Neither credentials nor console commands belong in URLs.

Run `python3 tests/output_audio.py`, `python3 tests/audio_history.py`, `node tests/diagnostic-page.js`, `node tests/setup-form.js`, `python3 tests/regression.py`, `python3 tests/gain.py`, `python3 tests/panel.py`, `python3 tests/sleep.py` and `python3 tests/admin.py` on Linux with GCC and Node.js. These host checks include golden hashes, simulated NVS/HTTP with stub crypto, and audio/session regressions. Real sender, sleep, provisioning, DAC and endurance tests require hardware.

## Version 1.1.0

This release keeps the same pin assignments, display geometry, fonts, meter response and 16-bit I²S path. It targets the ESP32-S3 build described below. Keep the existing AirPlay-only command and NVS settings when updating a working unit.

- Audio starts with a synchronized, decoded frame. A FLUSH that drops the entire queue no longer waits for a packet while holding its lock. Rolling clock estimates evict old samples.
- The receiver releases an active session after 30 seconds without audio packets. A recognized pause allows 15 minutes without RTSP control messages. Keepalives renew that interval. Closing the sender session still ends playback.
- The receiver reuses its listener across Wi-Fi and DHCP changes. A delayed or failed listener startup is retried while connected. Successful connections reset the Wi-Fi retry count.
- Wi-Fi setup ends on its own after the configured delay, even with the status page open. A second five-second BOOT hold returns to a saved station if available. A device without saved credentials stays in setup.
- A missing right OLED is retried every five seconds. The cassette runs independently. After a failed frame transfer the SSD1306 driver retries a full frame after one second.
- Open `/diagnostics` at the receiver’s current address to see firmware, uptime, last reset, AirPlay state, most recent session end and disconnect count. Session history is held in RAM. The same fields are available from `/status.json`.

Each 1.1 application identifies itself as `1.1.0-<digest>`. The suffix is derived from the build script, overlay manifest and source files. A separate SHA-256 identifies the binary. The script uses `~/squeezelite-dual-oled/squeezelite-v1.1` and checks the base revisions before copying the overlay. Set `AIRPLAY_OFFLINE=1` only with the checked-out dependencies and toolchain already installed.

### Local network control

The receiver runs its own HTTP server. The browser, PowerShell and other HTTP clients can use it while the board is powered independently. Use a trusted local network. Version 1.2 requires an authenticated cookie for commands and status. Keep it off the public internet.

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
| `GET /diagnostics` | Human-readable status, refreshed every two seconds |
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

1. On a new receiver, look at the left OLED. If setup is closed, wait for normal boot, then hold **BOOT for 5–11 seconds and release**. Holding BOOT during reset enters the serial bootloader.
2. On the phone, join the displayed **squeezelite-…** network with the **KEY** printed on the OLED. The WPA2 key changes on reboot. Forget the saved network if the phone tries an older key. Stay connected even if the phone reports no internet.
3. Use the phone's network sign-in window. If it does not open, visit **http://192.168.4.1/** on the phone. Enter the eight-digit **CODE**, a new admin password (16–96 UTF-8 bytes), your home 2.4 GHz Wi-Fi name and its password. Use a distinct admin password and keep it in your password manager.
4. Tap **Save and connect** once. The receiver stores the admin verifier first. If Wi-Fi fails, reload the page and retry the network settings with the new admin password. Rejoin your home network when the LED turns green and select the receiver in AirPlay.

The setup code is single-use and expires after five minutes. The web panel stores a salted PBKDF2-SHA256 verifier in flash. Wi-Fi credentials are separate and must remain usable by the radio. HTTP has no end-to-end encryption. Use a trusted network, avoid forwarded ports and keep the OLED private during setup. A device without a captive window or browser needs another phone, tablet or computer with a browser.

### Password recovery

With the unit running, hold **BOOT for at least 12 seconds and release**. Open the receiver's current address, enter the new OLED code in the first field and a new admin password in the second, then choose **Set with OLED code**. If the receiver is offline, first use the 5-second Wi-Fi setup gesture. The previous password stays valid until a replacement is saved. Successful replacement invalidates the previous session without erasing Wi-Fi or audio settings. Five failed attempts block authentication for one minute. Use `/account` to change your password or sign out.

The onboard RGB LED on GPIO48 shows cyan during setup or connection, red after a connection error, and green after a successful connection. GPIO48 is the wiring assumption for this board. Once connected, select the receiver in the phone's AirPlay menu.

## Build and configure

This repository contains the project-specific changes and a build script. The script downloads the Squeezelite-ESP32 base and ESP-IDF, applies the local changes, and builds the ESP32-S3 firmware. Run it in Ubuntu or WSL with Git, Python 3 and venv, CMake, and Ninja available.

```sh
bash work/build-dual-oled-wsl.sh
```

The build produces `outputs/airplay-1.3.3.bin`, `outputs/airplay-1.3.3-factory.bin` and `outputs/SHA256SUMS.txt`. Use the packaged factory image for a new board. For an existing installation with the same partition layout, the application partition starts at `0x150000`.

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
