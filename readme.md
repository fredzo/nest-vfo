# Nest VFO

### From thermostat to radio dial

A rooted Nest, a circular screen, and a ring that feels right at your fingertips:
meet a standalone VFO built as the first step toward controlling real radios.

[![Video: Nest VFO and ESP32 TCI server](https://img.youtube.com/vi/DkWFR3A6V00/hqdefault.jpg)](https://youtu.be/DkWFR3A6V00)

![VFO running on the actual Nest](assets/vfo.png)

**Today:** local controls and a TCI client for frequency, S-meter and radio
status (VFO, RX/TX, band, mode, squelch, filter, split, tuner, RF power, model
and TX meters). The [ESP32 TCI server](https://github.com/fredzo/esp32-tci-server)
provides an Icom IC-7300 bridge or a simulated radio. No CAT, PTT, or
transmission is implemented in this Nest application.

> Use a device dedicated to the VFO. This project replaces the thermostat
> interface and must not be used to control heating or cooling.

## Getting started

| Gesture | Action |
| --- | --- |
| Turn the ring | Increase / decrease the frequency |
| Short press | Cycle the step: 10 Hz → 100 Hz → 250 Hz → 1 kHz → 10 kHz → 100 kHz |
| Hold the button for 1 second | Open settings |
| Ring + press in a menu | Select, then confirm |
| Hold the button in a menu | Return to the VFO |
| Ring or press while asleep | Wake without changing the frequency or step |

Range: **100 kHz to 60 MHz**. Frequency and tuning step are saved.
The last digit is always 0. Turning the ring snaps the digits below the current
step to zero: with 250 Hz, the Hz part can only be 000, 250, 500 or 750.
The VFO starts automatically, even without the Nest base.

## Settings at your fingertips

![Settings menu on the Nest](assets/settings.png)

- **Display:** sleep timeout and brightness.
- **Wi-Fi:** current SSID/IP, network scanning and selection.
- **System info:** device hostname, kernel and platform.
- **Restart:** reboot with confirmation; Cancel is selected by default.
- **Back to VFO:** return to tuning.

Sleep turns the screen off after **30 seconds** by default.
Choose Never, 15 s, 30 s, 1 min, 2 min, 5 min or 10 min.
Brightness has five levels. Settings are saved across restarts.
Sleep leaves the application, Wi-Fi and input handling running; it is not
a full system suspend.

### Switching Wi-Fi

Open **Wi-Fi → Change network** and select a visible network.
The ring cycles through ASCII characters and **Delete**, **Connect**,
**Cancel**; a press adds the selected character. An asterisk in the list
marks a secured network. For a new WPA/WPA2-PSK connection, enter
8 to 63 characters, then select Connect.

The key stays on the Nest: input is hidden, and the VFO never puts the key in
logs, screenshots or state files. ConnMan handles remembered credentials.
Already remembered or provisioned networks keep their existing credentials;
new input is used when ConnMan requests a key. The VFO does not rewrite
those profiles.

Visible open and WPA/WPA2-PSK networks are supported, with up to
12 results. Hidden networks, WEP, WPA3-only and enterprise authentication
are not supported. Switching networks can disconnect SSH; check the new IP
on the Nest afterward.

### TCI radio connection

The client uses a plain WebSocket connection to the server's `/` path.
TCI is disabled until an IPv4 address and TCP port are configured; the
[ESP32 TCI server project](https://github.com/fredzo/esp32-tci-server)
currently defaults to port `40001`. After deploying the updated VFO:

```powershell
python tools\deploy.py configure-tci --host $Nest --fingerprint $Fingerprint --tci-host 192.168.1.50 --tci-port 40001
```

Replace the example address with the [server's actual IPv4
address](https://github.com/fredzo/esp32-tci-server). This saves the endpoint
on the Nest and restarts the VFO. To disable the client:

```powershell
python tools\deploy.py disable-tci --host $Nest --fingerprint $Fingerprint
```

The screen shows TCI status and the latest `rx_sensors` level in dBm, or `--`
if unavailable. TCI 2.1 sensors report changes only, so the last reading remains
visible until disconnection and may be outdated if the source stops reporting.
The graduated ring maps -127 to -13 dBm with S2/S4/S6-S9 and +10 to +60 dB marks.
Each graduation interval has its own waterfall color, from dark blue for weak
signals through yellow and orange to red for strong ones. The ring rises with a
short ease and falls gradually like an LED VU meter. The current S-unit and a
5-second peak hold are shown below the dBm value, and a violet marker shows the
peak on the ring. It is inactive without a dBm reading. The frequency digit for
the current step is underlined.

### Radio status and TX meters

![TX meters on the Nest (preview)](assets/vfo-tx.png)

With the [ESP32 server](https://github.com/fredzo/esp32-tci-server), the top
of the screen shows the active VFO with a green RX / red TX badge, then band,
a yellow mode badge and squelch, then filter
(FIL1-3), filter width and split next to an IC-7300-style passband icon.
A red TUNER badge (violet while tuning) sits under the frequency, with the RF
power setting on the right, and the radio model is shown at the bottom.
While transmitting, the radio status is replaced by Po, SWR, ALC, compression
and drain current bars, and the ring follows Po (0-100 W over the full arc,
with the same easing and fall-back) instead of the S-meter.
These use [ESP32 TCI extensions](https://github.com/fredzo/esp32-tci-server):
`device`, `rig_vfo`, `rig_filter`,
`rig_tuner`, `rig_squelch`, `drive`, `split_enable`, and `rig_tx_meters`
enabled with `tx_sensors_enable:true,30;`.
In `TCI ONLINE`, only `ONLINE` is green; `OFFLINE` and `ERROR` are red. Once TCI connects, Wi-Fi
power save is turned off for low latency, which uses more battery off the base.
Legacy `rx_smeter` is also supported, without an assumed unit, and expires after
3.5 seconds. The client uses TRX 0 / VFO A, requests `vfo:0,0;` and
`rx_smeter:0,0;`, and enables receiver sensor notifications.
Local ring changes send `vfo:0,0,<frequency>;` only after a
valid frequency has been received. The radio's frequency wins at connection
and reconnection; offline changes are never replayed. Each tuning step is sent
without waiting for a previous confirmation; the final frequency is checked
after movement. A missing confirmation or output overflow causes reconnection
and resynchronization.

`TCI ONLINE` means the server supplied a valid VFO frequency, not that a
physical radio is confirmed connected. WebSocket traffic has no encryption or
authentication: use a trusted network. The
[ESP32 server's simulated radio](https://github.com/fredzo/esp32-tci-server)
is not proof of interoperability with a physical radio. Frequency
synchronization in both directions and S-meter display have been tested with the
[ESP32 simulator](https://github.com/fredzo/esp32-tci-server).

## Building on Windows

Requirements:

- A **third-generation** Nest Learning Thermostat, rooted with
  [unfr0zen](https://github.com/unfr0zen/unfr0zen), reachable through root SSH.
- Python **3.14**, the tested version.
- GCC on `PATH` for host tests and previews, such as MSYS2 UCRT64.

From the project root, in PowerShell:

```powershell
python -m venv .venv
python -m pip install -r requirements-dev.txt
python tools\build.py test
python tools\build.py preview
```

If GCC is not already available, add its directory to `PATH`, for example:

```powershell
$env:Path = "D:\msys64\ucrt64\bin;" + $env:Path
```

Previews are generated as `build\preview.png`, `build\settings.png`,
`build\rx.png` and `build\tx.png` (demo radio data).
Pillow generates glyphs from Roboto Mono; Zig is installed through
`requirements-dev.txt`, so no separate ARM toolchain is needed.

For the live WebSocket simulator tests, run the following in a Linux environment
with Python 3, GCC and libcrypto available (for example Ubuntu under WSL):

```bash
python3 -m unittest discover -s tests -p test_tci.py -v
```

### Preparing the target and building the ARM binary

Enter **your** device address and **your** verified fingerprint:

```powershell
$Nest = "192.168.1.50"
$Fingerprint = "SHA256:REPLACE_WITH_VERIFIED_FINGERPRINT"
python tools\deploy.py prepare --host $Nest --fingerprint $Fingerprint
python tools\build.py arm
```

The root password is requested in your local terminal and is not saved
in the project.

**Verify the fingerprint independently** through a trusted serial console
before using it. The Nest's public host key is located at
`/media/system-config/ssh/ssh_host_ecdsa_key.pub`. Copy only that public key
into a local file, then calculate its fingerprint:

```powershell
ssh-keygen -lf .\nest-host-key.pub -E sha256
```

Do not trust a fingerprint obtained only from an unverified first SSH connection.

`prepare` copies the Nest's system libdbus into `build\` for linking only.
The build fetches checksum-pinned official libdbus headers and produces
`build\nest-vfo`. It uses the libraries already installed on the Nest,
without replacing glibc or libdbus.

## Deploying

```powershell
python tools\deploy.py install --host $Nest --fingerprint $Fingerprint
python tools\deploy.py status --host $Nest --fingerprint $Fingerprint
python tools\deploy.py capture --host $Nest --fingerprint $Fingerprint
```

Installation:

1. verifies uploaded files with SHA-256 and checks loader compatibility;
2. preserves the original Nest application and backs up its startup configuration;
3. replaces the thermostat interface and display sleep with the VFO;
4. enables automatic startup and Monit supervision;
5. preserves the existing frequency and settings.

Updates also keep the previous VFO until installation succeeds.
A failed installation restores the previous configuration and binary.
Captures are saved as `build\device.png`; if the Nest is asleep, wake
the screen before capturing it.

Wi-Fi, SSH and essential system services stay active. Files are streamed
directly over SSH; the Nest does not need SFTP.

### Restoring the original application

```powershell
python tools\deploy.py restore --host $Nest --fingerprint $Fingerprint
```

This command stops the VFO and restores the backed-up configurations.
Reboot the Nest afterward to return to the thermostat application.
**This restoration path has not yet been tested end to end.**

## Under the hood

A C application, Linux framebuffer, evdev input, a menu state machine and
ConnMan D-Bus. A nonblocking WebSocket client handles the TCI subset.
No browser or GUI framework running on the thermostat.

- Source: [src/](src/)
- Tests: [tests/test_vfo.c](tests/test_vfo.c)
- Project context and architecture: [context.md](context.md)
- Roboto Mono font: [SIL OFL license](assets/OFL.txt)

Sleep, wake, menus, persistence across service restarts and Wi-Fi scanning
have been verified on the Nest; physical controls have also been confirmed.
Switching to a different network and confirming a reboot from the new menu
still need end-to-end user validation.
