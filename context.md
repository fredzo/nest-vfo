# Project context and architecture

## Purpose

Nest VFO turns a rooted third-generation Google Nest Learning Thermostat into
a standalone radio-style tuning dial. The circular screen displays a frequency;
the physical ring tunes it, and the front button selects the tuning step or opens
system settings.

The device is dedicated to this project, not to controlling heating or cooling.
It must boot into the VFO and remain usable without its thermostat base.
The rooting/platform reference is
[unfr0zen](https://github.com/unfr0zen/unfr0zen). This project implements its own
application and original settings screens; it does not reuse the proprietary
thermostat UI.

The Nest has a TCI WebSocket client for VFO frequency and receiver S-meter.
There is no direct CAT connection, PTT, or transmission. The neighboring ESP32
server provides a simulated radio; real radio communication requires driver support.

## Source map

| Component | Responsibility |
| --- | --- |
| `src/vfo.h`, `src/vfo.c` | Frequency model, tuning steps, ring accumulation, bounds, formatting and informational band labels |
| `src/ui.h`, `src/ui.c` | Menu state machine, long/short press handling, inactivity, wake consumption, display preferences and local password editor |
| `src/render.c` | Original circular UI, cached backgrounds, glyph drawing and supersampled rendering |
| `src/main.c` | Linux framebuffer/evdev integration, event loop, backlight, persistence, status, signals and confirmed reboot; host preview entry points |
| `src/wifi.h`, `src/wifi.c` | Native asynchronous ConnMan D-Bus client and passphrase agent |
| `src/tci.h`, `src/tci.c` | Nonblocking WebSocket TCI connection, frequency synchronization and S-meter |
| `tests/test_vfo.c` | Host tests for tuning and the UI state machine |
| `tests/test_tci.py`, `tests/tci_driver.c` | Live local WebSocket/TCI simulator and protocol integration tests |
| `tools/build.py` | Font generation, host tests/previews and ARM cross-compilation |
| `tools/deploy.py` | Host-key-pinned SSH, build preparation, uploads, installation, status, capture and restoration |
| `device/` | Init service, Monit supervision, installer and restoration script |
| `assets/` | Roboto Mono, its redistribution license, and real-device documentation screenshots |

## Target platform

The verified device uses ARMv7 (Freescale i.MX6 SoloX), Linux 4.1.15 and glibc 2.22.
Its existing ConnMan service manages Wi-Fi. Root SSH and a working initial network
connection are prerequisites; COM3 at 115200 baud, 8N1 provides an independent
root console on the development PC.

The ARM application dynamically links the device's existing glibc and
`libdbus-1.so.3`. `deploy.py prepare` downloads the latter into ignored build
storage for linking; it is not shipped back as a replacement system library.
The build downloads checksum-pinned official libdbus 1.10.22 headers into the
build cache. Zig targets `arm-linux-gnueabihf.2.19`, with ARMv7 enabled.
Lazy PLT binding is intentional: eager binding crashed in the Nest's old loader
before application startup, while lazy binding passed device validation.

### Display

`/dev/fb0` is 480 x 640, with a 480 x 1280 virtual surface and two pages.
The format is 32-bit BGRX in little-endian memory, with a 1920-byte row stride.
Only the top 480 x 480 of a page is visible through the circular face.
The sideways-mounted panel maps upright coordinates `(u, v)` to `(479 - v, u)`.
The application draws into the hidden page and presents it with
`FBIOPAN_DISPLAY`.

Rendering happens at 960 x 960 before downsampling to 480 x 480. Both VFO and menu
backgrounds are cached. Dynamic frames are rendered only when the UI changes,
with a 20 ms minimum frame interval. On the VFO screen, the renderer compares
the displayed state with the previous frame and redraws, downsamples and copies
only changed rectangles. With double buffering, each back-page update also
replays the previous frame's rectangles. Menus and sleep use full frames.

The backlight is controlled through
`/sys/class/backlight/1-0063/brightness`, whose maximum is 2047.
The default is 900; selectable levels are 200, 450, 900, 1400 and 2047.

### Input and interaction

Input devices are discovered by evdev capabilities and exclusively grabbed:
`REL_DIAL` for the ring and `KEY_ENTER` for the button. The power key and beeper
devices are not grabbed. On the verified device these are event2 and event3.

Kernel events have a 16-byte ABI, including 32-bit timestamp fields.
The application explicitly requests monotonic evdev timestamps and uses those
timestamps rather than event-processing time, so rendering delays cannot turn a
real short press into a zero-duration press.

Clockwise motion has negative raw counts; 120 counts correspond to one tuning
step or menu item. Partial motion is accumulated. Step changes, menu transitions,
waking, saturation and `SYN_DROPPED` clear the appropriate partial state.

- Short press: release after at least 40 ms; changes the VFO step or confirms a menu item.
- Long press: at least 1000 ms; opens settings from the VFO, or returns to the VFO from a menu. Release does not also trigger a short press.
- Sleep: after the selected inactivity duration, clears the visible frame and sets the backlight to zero. The application, input handling, Wi-Fi and supervision keep running.
- Wake: a press or ring movement restores the screen. A waking press is consumed through release; a waking ring burst is consumed until 250 ms without ring activity. Neither changes the frequency or step.
- Sleep is postponed while the button is held or a Wi-Fi operation is busy.

Sleep choices are Never, 15 s, 30 s, 1 min, 2 min, 5 min and 10 min.
The default is 30 s.

## Menus and network management

Settings contain Display, Wi-Fi, System info, Restart and Back to VFO.
Display contains inactivity timeout and brightness. System info displays the
host name, kernel release, platform and TCI state.
Restart defaults to Cancel and requires explicitly selecting Yes; the application
saves state, synchronizes storage and requests a kernel reboot.

The Wi-Fi screen shows the connected SSID and IPv4 address from ConnMan.
Scanning and connecting use asynchronous D-Bus calls so input and rendering stay
responsive. Up to 12 visible networks are presented. Open networks and
WPA/WPA2-PSK are supported; hidden networks, WEP, WPA3-only and enterprise
credentials are outside this implementation.

For a new secured network, the user enters an 8-63-character printable ASCII
passphrase using the Nest ring/button. The full passphrase is never displayed.
The editor also offers Delete, Connect and Cancel. ConnMan's local agent requests
the passphrase only when necessary; already remembered or externally provisioned
profiles continue using their existing credentials. The VFO does not remove or
rewrite those profiles.

Passphrases are sent only over the local device D-Bus connection, not to a remote
service. The VFO does not put them in state files, status JSON, logs, command-line
arguments or screenshots. Its editor buffer is cleared after submission,
cancellation, leaving the editor, sleep or exit. ConnMan owns any remembered
credentials. Network errors and timeouts are shown on screen and logged without
the passphrase. A successful connection is checked against the requested service
and an assigned IPv4 address.

Switching Wi-Fi can interrupt SSH and change the IP address. The Nest UI remains
available independently of SSH.

## TCI client

The optional endpoint is configured as an IPv4 address and TCP port in
`/media/user-config/nest-vfo/tci`; absent file means disabled. The deployment
tool can configure or disable the endpoint and restart the service. It never
changes the ESP32 project or its Wi-Fi credentials. The connection is plain
WebSocket at `/`, without TLS or authentication; it requires a trusted network.

The client uses nonblocking sockets in the main loop, verifies the WebSocket
upgrade and accept hash, masks client frames, handles fragmented text and
ping/pong, and bounds input/output buffers. It dynamically loads the Nest's
existing libcrypto for SHA-1 in the WebSocket handshake. Failed connections and
protocol errors are logged and retried. A five-second initial frequency timeout
prevents reporting an unresponsive WebSocket endpoint as a functioning radio.

TCI commands target TRX 0 / VFO A: `vfo:0,0;` requests frequency,
`vfo:0,0,<Hz>;` changes it, and `rx_smeter:0,0;` requests the S-meter.
The client also requests sensor notifications using
`rx_sensors_enable:true,30;`. It only accepts well-formed, finite values for
the selected TRX/VFO and frequencies in the existing VFO range. TCI 2.1
`rx_sensors:0,<dBm>;` is displayed in dBm and takes precedence over legacy
`rx_smeter`. Since TCI 2.1 reports changes only, the last sensor value remains
until disconnection and may become outdated if its source stops reporting.
Legacy readings have no assumed unit and expire after 3.5 seconds.
The ring maps -127 to -13 dBm (S9 = -73 dBm, 6 dB per S-unit) with one waterfall
color per graduation interval (dark blue, yellow, orange, red; no green), S2/S4/S6-S9
and +10..+60 marks, eased rise with VU-style 30 dB/s decay, and a violet 5-second
peak-hold marker.
It is inactive when no dBm reading is available. The TCI socket is part of the
main `poll()` set, so sensor and frequency notifications are handled on arrival.
Once connected, the client disables Wi-Fi power save (`iw dev wlan0 set
power_save off`) because it batches incoming frames on DTIM beacons.

The radio's first valid frequency is authoritative on every connection.
Changes made while offline or waiting for that value are not sent later.
While connected, every tuning step is sent in order without waiting for
confirmation. The last frequency is queried after movement and must be
confirmed. Output overflow or confirmation timeout disconnects and starts a
fresh synchronization. Incoming frequency changes
update the display and persisted state without waking a sleeping screen.
TCI online indicates a synchronized server, not proof of a physical radio.

Reference specification: `spec/TCI Protocol 2.1.pdf` (Expert Electronics, from
https://github.com/ExpertSDR3/TCI, MIT license in `spec/TCI-LICENSE`). In TCI 2.1,
`RX_SMETER` is a TCI 1.x meter listed as replaced by `RX_SENSORS` /
`RX_CHANNEL_SENSORS` (pushed after `RX_SENSORS_ENABLE`, levels in dBm as integers);
a 2.1-only server may ignore `rx_smeter:0,0;`.

## State, runtime and boot

| Location on the Nest | Contents |
| --- | --- |
| `/media/scratch/.nest-vfo/` | Executable, deployment scripts, font license and original startup backups |
| `/media/user-config/nest-vfo/state` | `frequency_hz step_index`; backward-compatible with the first prototype |
| `/media/user-config/nest-vfo/settings` | `sleep_seconds brightness`; separate from tuning state |
| `/media/user-config/nest-vfo/tci` | Optional `IPv4 port` TCI endpoint |
| `/var/run/nest-vfo/` | PID, log and status JSON |
| `/etc/init.d/nest-vfo` | Start/stop/restart/status service |
| `/etc/monit.d/nest-vfo.monitrc` | Process supervision |

The hidden scratch directory avoids the stock scratch cleanup. Tuning state is
saved five seconds after the last tuning change and on clean exit. Display
settings are saved when confirmed and on clean exit. Files are written through
a private temporary file, flushed, file-synchronized and atomically renamed.
Malformed saved data produces an explicit startup error rather than a silent
reset. Abrupt power loss during a save has not been validated.

Frequency limits are 100,000-60,000,000 Hz. Steps are 10, 100, 250, 1,000, 10,000
and 100,000 Hz; turning snaps the digits below the step to zero. With no state
file the initial frequency is 7,162,000 Hz and the
step is 1 kHz. Menu navigation never modifies these values.

The installer preserves `/nestlabs/sbin/nlclient` and the original startup files.
It disables the thermostat UI, nestlocal bridge and stock display sleep, while
retaining networking, SSH, watchdog/heartbeat and shutdown management. An update
also preserves the previous VFO binary and startup configuration until success;
the loader preflight runs before service replacement, and a failed installation
restores the previous deployment. Monit restarts the VFO if it exits.

Deployment streams uploads over SSH because the device has no working SFTP
subsystem. Every upload is SHA-256-verified before replacement. Shell resources
are normalized to LF. SSH fingerprints must be obtained independently through a
trusted console; a mismatch aborts before authentication.

## Validation and limits

Host tests cover frequency bounds, ring accumulation, reversal, steps, sleep
thresholds, disabled sleep, wake consumption, long-press suppression, settings
validation and password-buffer lifetime. Host previews exercise the renderer.
ARM builds use `-Wall -Wextra -Werror`.
Linux integration tests run a local simulated WebSocket server and exercise
handshake validation, masked frames, fragmentation, ping/pong, frequency
updates, write confirmation, timeout, reconnection and S-meter staleness.
The ESP32 simulated radio has also been tested with the Nest: sensor display,
ring-to-server frequency changes and server-to-Nest updates.

Device validation exercised the framebuffer, actual backlight off/on, evdev
event injection through the device's input path, long-press menus, setting changes
and persistence across VFO service restart, Wi-Fi status/scanning, the password
screen, system info and reboot cancellation. Captures in `assets/` come from the
actual framebuffer, except `vfo-tx.png`, a host preview with demo TX data. The user also confirmed physical display, ring/button,
long-press menus and sleep/wake operation for this upgrade. Boot without the base
was confirmed for the original VFO prototype.

A change to a different Wi-Fi network with a newly entered passphrase and the
new menu's confirmed reboot still need end-to-end user validation. The restoration
script exists but has not been executed. TCI interoperability with a real radio
has not yet been verified.
