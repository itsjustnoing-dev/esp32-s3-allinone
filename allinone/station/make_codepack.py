# Packs the source code of all the programs into main/codepack.bin, so the File Explorer
# can show the C files on the ESP itself (drive "ESP code"). Runs before every station build.
#
# Format: "CPK1", u32 count, then per file: u16 path length, path, u32 offset, u32 size, u32 packed size,
# then the zlib-packed files.
import os, struct, zlib, sys

here = os.path.dirname(os.path.abspath(__file__))
allinone = os.path.dirname(here)
esp = os.path.dirname(allinone)

folders = [
    ("Boot Manager", os.path.join(allinone, "bootmenu")),
    ("Games and Studio", os.path.join(allinone, "games")),
    ("Weather Station", os.path.join(allinone, "station")),
    ("Media Player", os.path.join(esp, "music")),
    ("Shared (IR remote)", os.path.join(allinone, "common")),
]
exts = (".c", ".h", ".txt", ".csv", ".py", ".ps1", ".defaults", ".md")
skip_dirs = {"build", "fonts", "lib", "managed_components", ".git", "__pycache__"}

files = []
for label, root in folders:
    for top in ["", "main"]:
        d = os.path.join(root, top)
        if not os.path.isdir(d):
            continue
        for dirpath, dirnames, names in os.walk(d):
            dirnames[:] = sorted(x for x in dirnames if x not in skip_dirs)
            if top == "" and dirpath != d:   # project folder: only its own files, "main" comes separately
                dirnames[:] = []
                continue
            for n in sorted(names):
                if not n.lower().endswith(exts) or n == "codepack.bin" or n.startswith("sdkconfig.old"):
                    continue
                full = os.path.join(dirpath, n)
                rel = os.path.relpath(full, root).replace("\\", "/")
                files.append((label + "/" + rel, full))

for n in ["allinone.ps1", "partitions.csv"]:
    files.append((n, os.path.join(allinone, n)))

readme = """THE CODE OF THIS DEVICE
=======================

These are the C files all the programs on this ESP32 were made from.

The ESP can't read C code itself. On the PC, a program called a compiler
(from ESP-IDF) turns them into machine code: the .bin files. Those were
flashed into the 16 MB flash chip, one program per "partition":

  Boot Manager      0x010000   (bootmenu.bin)
  DOOM launcher     0x110000
  DOOM game         0x290000
  Media Player      0x410000   (music_player.bin)
  MIDI SoundFont    0x710000
  Games + Studio    0xD30000   (games.bin)
  Weather Station   0xE30000   (station.bin: weather, AI, timer, files)
  storage           0xFD0000   (the "ESP flash" drive: wifi.txt, config.txt)

This copy of the code is packed (zipped) inside the Weather Station
program, so it is the code from the moment that program was built.
(DOOM's code is very big, so it isn't included.)

Files ending in .c are the code, .h files are lists of what's inside
the .c files, CMakeLists.txt tells the compiler which files to use.
"""
entries = [("README.txt", readme.encode("utf-8"))]
for path, full in files:
    with open(full, "rb") as f:
        entries.append((path, f.read()))

header = bytearray(b"CPK1" + struct.pack("<I", len(entries)))
table_size = sum(2 + len(p.encode()) + 12 for p, _ in entries)
data = bytearray()
for path, raw in entries:
    packed = zlib.compress(raw, 9)
    pb = path.encode("utf-8")
    header += struct.pack("<H", len(pb)) + pb + struct.pack("<III", 8 + table_size + len(data), len(raw), len(packed))
    data += packed

out = os.path.join(here, "main", "codepack.bin")
blob = bytes(header + data)
old = open(out, "rb").read() if os.path.exists(out) else None
if old != blob:
    with open(out, "wb") as f:
        f.write(blob)
print("codepack: %d files, %d KB packed" % (len(entries), len(blob) // 1024))
# the emoji pictures start 0xE0000 into the same flash slot (see emoji.c)
if len(blob) > 0xE0000:
    raise SystemExit("codepack.bin is too big: it would overwrite the emoji (max 896 KB)")
