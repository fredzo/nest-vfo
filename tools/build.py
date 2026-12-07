import argparse
import hashlib
from pathlib import Path
import shutil
import subprocess
import sys
import tarfile
import urllib.request

from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "build"
DBUS_VERSION = "1.10.22"
DBUS_SHA256 = "e2b1401e3eedc7b5c9a2034d31254c886e1fcbc7858006e0a1c59158fe4b7b97"


def dbus_headers():
    library = BUILD / "libdbus-1.so.3"
    if not library.exists():
        raise RuntimeError("Run tools/deploy.py prepare against your Nest before the ARM build")
    archive = BUILD / f"dbus-{DBUS_VERSION}.tar.gz"
    if not archive.exists():
        with urllib.request.urlopen(
            f"https://dbus.freedesktop.org/releases/dbus/dbus-{DBUS_VERSION}.tar.gz", timeout=30
        ) as response:
            archive.write_bytes(response.read())
    if hashlib.sha256(archive.read_bytes()).hexdigest() != DBUS_SHA256:
        raise RuntimeError("libdbus source checksum mismatch")
    source = BUILD / f"dbus-{DBUS_VERSION}"
    with tarfile.open(archive) as package:
        members = [item for item in package.getmembers()
                   if item.name.startswith(f"dbus-{DBUS_VERSION}/dbus/")
                   and item.name.endswith((".h", ".h.in")) and item.isfile()]
        package.extractall(BUILD, members=members, filter="data")
    template = (source / "dbus" / "dbus-arch-deps.h.in").read_text(encoding="utf-8")
    replacements = {
        "@DBUS_INT64_TYPE@": "long long", "@DBUS_INT64_CONSTANT@": "(val##LL)",
        "@DBUS_UINT64_CONSTANT@": "(val##ULL)", "@DBUS_INT32_TYPE@": "int",
        "@DBUS_INT16_TYPE@": "short", "@DBUS_MAJOR_VERSION@": "1",
        "@DBUS_MINOR_VERSION@": "10", "@DBUS_MICRO_VERSION@": "22",
        "@DBUS_VERSION@": DBUS_VERSION,
    }
    for key, value in replacements.items():
        template = template.replace(key, value)
    if "@" in template:
        raise RuntimeError("Unresolved libdbus architecture header placeholders")
    (source / "dbus" / "dbus-arch-deps.h").write_text(template, encoding="utf-8")
    return source, library


def generate_font():
    source = ROOT / "assets" / "RobotoMono.ttf"
    entries = []
    output = ["typedef struct { int width, height, advance; const unsigned char *pixels; } VfoFont;"]
    for index, size in enumerate((26, 36, 48, 112, 100)):
        font = ImageFont.truetype(str(source), size)
        font.set_variation_by_name("Medium")
        advance = round(font.getlength("0"))
        width, height = advance + 2, size + 4
        top = font.getbbox("0", anchor="la")[1]
        pixels = bytearray()
        for code in range(32, 127):
            image = Image.new("L", (width, height))
            ImageDraw.Draw(image).text((0, -top), chr(code), font=font, fill=255, anchor="la")
            pixels.extend(image.tobytes())
        output.append(f"static const unsigned char font_{index}[] = {{")
        for offset in range(0, len(pixels), 48):
            output.append(",".join(str(value) for value in pixels[offset:offset + 48]) + ",")
        output.append("};")
        entries.append(f"{{{width},{height},{advance},font_{index}}}")
    output.append("static const VfoFont vfo_fonts[] = {" + ",".join(entries) + "};")
    (BUILD / "font.h").write_text("\n".join(output), encoding="ascii")


def run(*args):
    subprocess.run(args, cwd=ROOT, check=True)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("action", choices=("test", "preview", "arm"))
    args = parser.parse_args()
    BUILD.mkdir(exist_ok=True)
    common = ("-std=c11", "-O2", "-Wall", "-Wextra", "-Werror", "-Isrc", "-Ibuild")
    if args.action == "test":
        compiler = shutil.which("gcc")
        if not compiler:
            raise RuntimeError("gcc required for host tests")
        executable = BUILD / ("test-vfo.exe" if sys.platform == "win32" else "test-vfo")
        run(compiler, *common, "src/vfo.c", "src/ui.c", "tests/test_vfo.c", "-o", str(executable), "-lm")
        run(str(executable))
        generate_font()
        executable = BUILD / ("test-render.exe" if sys.platform == "win32" else "test-render")
        run(compiler, *common, "src/vfo.c", "src/ui.c", "src/render.c", "tests/test_render.c",
            "-o", str(executable), "-lm")
        run(str(executable))
        return
    generate_font()
    sources = ("src/vfo.c", "src/ui.c", "src/render.c", "src/main.c")
    if args.action == "arm":
        headers, library = dbus_headers()
        # The Nest's glibc 2.22 loader crashes with eager PLT binding.
        run(sys.executable, "-m", "ziglang", "cc", "-target", "arm-linux-gnueabihf.2.19",
            "-mcpu=generic+v7a", "-DVFO_DEVICE", *common, f"-I{headers}", *sources, "src/wifi.c", "src/tci.c",
            str(library), "-Wl,-z,lazy", "-o", str(BUILD / "nest-vfo"), "-lm", "-ldl")
    else:
        compiler = shutil.which("gcc")
        if not compiler:
            raise RuntimeError("gcc required for preview")
        executable = BUILD / ("preview.exe" if sys.platform == "win32" else "preview")
        run(compiler, *common, *sources, "-o", str(executable), "-lm")
        run(str(executable), "--preview", str(BUILD / "preview.ppm"))
        with Image.open(BUILD / "preview.ppm") as image:
            image.save(BUILD / "preview.png")
        for name in ("settings", "rx", "tx"):
            run(str(executable), f"--preview-{name}", str(BUILD / f"{name}.ppm"))
            with Image.open(BUILD / f"{name}.ppm") as image:
                image.save(BUILD / f"{name}.png")
        print(BUILD / "preview.png")


if __name__ == "__main__":
    main()
