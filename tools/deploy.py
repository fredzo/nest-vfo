import argparse
import base64
import getpass
import hashlib
import json
import os
from pathlib import Path
import shlex

import paramiko
from PIL import Image

ROOT = Path(__file__).resolve().parents[1]
REMOTE = "/media/scratch/.nest-vfo"


class PinnedHostKey(paramiko.MissingHostKeyPolicy):
    def __init__(self, expected):
        self.expected = expected.removeprefix("SHA256:")

    def missing_host_key(self, client, hostname, key):
        fingerprint = base64.b64encode(hashlib.sha256(key.asbytes()).digest()).decode().rstrip("=")
        if fingerprint != self.expected:
            raise paramiko.SSHException("SSH host fingerprint mismatch; password not sent")


def execute(client, command, timeout=60):
    _, stdout, stderr = client.exec_command("set -eu; " + command, timeout=timeout)
    output = stdout.read()
    error = stderr.read()
    status = stdout.channel.recv_exit_status()
    if status != 0:
        raise RuntimeError(f"Remote command exited {status}: {error.decode(errors='replace')}")
    if error:
        print(error.decode(errors="replace").strip())
    return output


def upload(client):
    execute(client, f"mkdir -p {REMOTE}; chmod 700 {REMOTE}")
    files = {
        ROOT / "build" / "nest-vfo": "nest-vfo",
        ROOT / "device" / "nest-vfo.init": "nest-vfo.init",
        ROOT / "device" / "nest-vfo.monitrc": "nest-vfo.monitrc",
        ROOT / "device" / "install.sh": "install.sh",
        ROOT / "device" / "restore.sh": "restore.sh",
        ROOT / "assets" / "OFL.txt": "OFL.txt",
    }
    for source, name in files.items():
        remote = f"{REMOTE}/{name}"
        temporary = remote + ".new"
        data = source.read_bytes()
        if source.suffix in (".sh", ".init", ".monitrc"):
            data = data.replace(b"\r\n", b"\n")
        with client.get_transport().open_session(timeout=10) as channel:
            channel.settimeout(30)
            channel.exec_command(f"umask 077; cat > {shlex.quote(temporary)}")
            channel.sendall(data)
            channel.shutdown_write()
            if channel.recv_exit_status() != 0:
                raise RuntimeError(f"Upload failed: {name}")
        expected = hashlib.sha256(data).hexdigest()
        actual = execute(client, f"sha256sum {shlex.quote(temporary)}").decode().split()[0]
        if actual != expected:
            raise RuntimeError(f"Upload hash mismatch: {name}")
        mode = "644" if name.endswith((".txt", ".monitrc")) else "755"
        if name == "nest-vfo":
            execute(client, f"if [ -f {remote} ]; then cp -p {remote} {remote}.previous; fi")
        execute(client, f"chmod {mode} {shlex.quote(temporary)}; mv {shlex.quote(temporary)} {shlex.quote(remote)}")
    execute(client, f"sh -n {REMOTE}/install.sh; sh -n {REMOTE}/restore.sh; sh -n {REMOTE}/nest-vfo.init")
    print("Uploaded binary, startup scripts and font license; SHA-256 verified")


def capture(client):
    pan = execute(client, "cat /sys/class/graphics/fb0/pan").decode().strip()
    _, yoffset = (int(value) for value in pan.split(","))
    if yoffset not in (0, 640):
        raise RuntimeError(f"Unsupported framebuffer pan: {pan}")
    data = execute(client, f"dd if=/dev/fb0 bs=1920 skip={yoffset} count=480 2>/dev/null")
    if len(data) != 1920 * 480:
        raise RuntimeError("Incomplete framebuffer capture")
    image = Image.frombytes("RGB", (480, 480), data, "raw", "BGRX").transpose(Image.Transpose.ROTATE_90)
    path = ROOT / "build" / "device.png"
    image.save(path)
    print(path)


def prepare(client):
    data = execute(client, "cat /lib/libdbus-1.so.3")
    if data[:5] != b"\x7fELF\x01":
        raise RuntimeError("Expected the Nest's 32-bit libdbus")
    expected = execute(client, "sha256sum /lib/libdbus-1.so.3").decode().split()[0]
    if hashlib.sha256(data).hexdigest() != expected:
        raise RuntimeError("libdbus download hash mismatch")
    path = ROOT / "build" / "libdbus-1.so.3"
    path.parent.mkdir(exist_ok=True)
    path.write_bytes(data)
    print("Nest system libdbus downloaded for linking only; SHA-256 verified")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("action", choices=("prepare", "install", "status", "capture", "restore"))
    parser.add_argument("--host", required=True)
    parser.add_argument("--fingerprint", required=True)
    parser.add_argument("--password-env")
    args = parser.parse_args()
    password = os.environ.pop(args.password_env) if args.password_env else getpass.getpass("Nest root password: ")
    client = paramiko.SSHClient()
    client.set_missing_host_key_policy(PinnedHostKey(args.fingerprint))
    try:
        client.connect(args.host, username="root", password=password, timeout=10, auth_timeout=10,
                       banner_timeout=10, look_for_keys=False, allow_agent=False)
        password = None
        if args.action == "prepare":
            prepare(client)
        elif args.action == "install":
            upload(client)
            print(execute(client, f"sh {REMOTE}/install.sh", timeout=150).decode().strip())
        elif args.action == "status":
            status = json.loads(execute(client, "cat /var/run/nest-vfo/status"))
            print(json.dumps(status, indent=2))
            print(execute(client, "/etc/init.d/nest-vfo status; cat /var/run/nest-vfo/log").decode().strip())
        elif args.action == "capture":
            capture(client)
        elif args.action == "restore":
            print(execute(client, f"sh {REMOTE}/restore.sh").decode().strip())
    finally:
        password = None
        client.close()


if __name__ == "__main__":
    main()
