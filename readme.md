# Nest VFO

### From thermostat to radio dial

A rooted Nest, a circular screen, and a ring that feels right at your fingertips:
meet a standalone VFO built as the first step toward controlling real radios.

![VFO running on the actual Nest](assets/vfo.png)

**Today:** a working interface and local controls.
**Next:** connect the displayed frequency to a real radio.
No CAT, PTT, or transmission yet.

> Use a device dedicated to the VFO. This project replaces the thermostat
> interface and must not be used to control heating or cooling.

## Getting started

| Gesture | Action |
| --- | --- |
| Turn the ring | Increase / decrease the frequency |
| Short press | Cycle the step: 1 Hz → 10 Hz → 100 Hz → 1 kHz → 10 kHz → 100 kHz |
| Hold the button for 1 second | Open settings |
| Ring + press in a menu | Select, then confirm |
| Hold the button in a menu | Return to the VFO |
| Ring or press while asleep | Wake without changing the frequency or step |

Range: **100 kHz to 60 MHz**. Frequency and tuning step are saved.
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

## Building on Windows

Requirements:

- A **third-generation** Nest Learning Thermostat, rooted with
  [unfr0zen](https://github.com/unfr0zen/unfr0zen), reachable through root SSH.
- Python **3.14**, the tested version.
- GCC on `PATH` for host tests and previews, such as MSYS2 UCRT64.
- RTK for the commands below; outside this environment, simply remove
  the `rtk proxy` prefix.

From the project root, in PowerShell:

```powershell
rtk proxy python -m venv .venv
rtk proxy .\.venv\Scripts\python.exe -m pip install -r requirements-dev.txt
rtk proxy .\.venv\Scripts\python.exe tools\build.py test
rtk proxy .\.venv\Scripts\python.exe tools\build.py preview
```

If GCC is not already available, add its directory to `PATH`, for example:

```powershell
$env:Path = "D:\msys64\ucrt64\bin;" + $env:Path
```

Previews are generated as `build\preview.png` and `build\settings.png`.
Pillow generates glyphs from Roboto Mono; Zig is installed through
`requirements-dev.txt`, so no separate ARM toolchain is needed.

### Preparing the target and building the ARM binary

Enter **your** device address and **your** verified fingerprint:

```powershell
$Nest = "192.168.1.50"
$Fingerprint = "SHA256:REPLACE_WITH_VERIFIED_FINGERPRINT"
rtk proxy .\.venv\Scripts\python.exe tools\deploy.py prepare --host $Nest --fingerprint $Fingerprint
rtk proxy .\.venv\Scripts\python.exe tools\build.py arm
```

The root password is requested in your local terminal and is not saved
in the project.

**Verify the fingerprint independently** through a trusted serial console
before using it. The Nest's public host key is located at
`/media/system-config/ssh/ssh_host_ecdsa_key.pub`. Copy only that public key
into a local file, then calculate its fingerprint:

```powershell
rtk proxy ssh-keygen -lf .\nest-host-key.pub -E sha256
```

Do not trust a fingerprint obtained only from an unverified first SSH connection.

`prepare` copies the Nest's system libdbus into `build\` for linking only.
The build fetches checksum-pinned official libdbus headers and produces
`build\nest-vfo`. It uses the libraries already installed on the Nest,
without replacing glibc or libdbus.

## Deploying

```powershell
rtk proxy .\.venv\Scripts\python.exe tools\deploy.py install --host $Nest --fingerprint $Fingerprint
rtk proxy .\.venv\Scripts\python.exe tools\deploy.py status --host $Nest --fingerprint $Fingerprint
rtk proxy .\.venv\Scripts\python.exe tools\deploy.py capture --host $Nest --fingerprint $Fingerprint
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
rtk proxy .\.venv\Scripts\python.exe tools\deploy.py restore --host $Nest --fingerprint $Fingerprint
```

This command stops the VFO and restores the backed-up configurations.
Reboot the Nest afterward to return to the thermostat application.
**This restoration path has not yet been tested end to end.**

## Under the hood

A C application, Linux framebuffer, evdev input, a menu state machine and
ConnMan D-Bus. No browser or GUI framework running on the thermostat.

- Source: [src/](src/)
- Tests: [tests/test_vfo.c](tests/test_vfo.c)
- Project context and architecture: [context.md](context.md)
- Roboto Mono font: [SIL OFL license](assets/OFL.txt)

Sleep, wake, menus, persistence across service restarts and Wi-Fi scanning
have been verified on the Nest; physical controls have also been confirmed.
Switching to a different network and confirming a reboot from the new menu
still need end-to-end user validation.
