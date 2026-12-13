# Send files to the SD card of the ESP32-P4 over the USB cable (the card stays in the board).
# usage: send.py PORT file1 file2 ...    Never overwrites: if the name exists already, the file is skipped.
import os, sys, time, zlib, serial

KIND = {"songs": ".mp3 .wav .mid .midi .flac .m4a", "videos": ".mp4 .mjpeg .fps", "pictures": ".jpg .jpeg .png .gif .bmp", "texts": ".txt",
        "soundfonts": ".sf2", "flashcards": ".csv"}
BLOCK = 4096


def target(name):
    ext = os.path.splitext(name)[1].lower()
    for folder, kinds in KIND.items():
        if ext in kinds.split():
            return "/sd/%s/%s" % (folder, name)
    return "/sd/" + name


def wait(s, words, seconds):                    # the next line that starts with one of these words
    end, buf = time.time() + seconds, b""
    while time.time() < end:
        c = s.read_until(b"\n")
        buf += c
        if not buf.endswith(b"\n"):
            continue
        t, buf = buf.decode("utf-8", "replace").strip(), b""
        for w in words:
            if w in t:
                return t[t.index(w):]
    return ""


def send(s, path):
    name, size = os.path.basename(path), os.path.getsize(path)
    data = open(path, "rb").read()
    s.baudrate = 115200
    s.reset_input_buffer()
    s.write(("+%d|%s\n" % (size, target(name))).encode("utf-8"))
    t = wait(s, ["@FILE", "@NO"], 5)
    if not t.startswith("@FILE"):
        print("  %s: %s" % (name, t[4:] or "the board doesn't answer (is the home screen or the player open?)"))
        return False
    s.baudrate = 1500000
    time.sleep(0.1)
    pos, bad, t0, shown = 0, 0, time.time(), -1
    while pos < size:
        b = data[pos:pos + BLOCK]
        s.write(b + zlib.crc32(b).to_bytes(4, "little"))
        t = wait(s, ["@K", "@R", "@NO"], 4)
        if t.startswith("@K"):
            pos += len(b)
        elif t.startswith("@NO") or bad > 20:
            print("\n  stopped: " + t)
            s.baudrate = 115200
            return False
        else:
            bad += 1
        if sys.stdout.isatty() and pos * 100 // size != shown:
            shown = pos * 100 // size
            print("\r  %s: %d%%  (%.0f KB/s)   " % (name, pos * 100 // size, pos / 1024 / max(0.01, time.time() - t0)), end="", flush=True)
    s.baudrate = 115200
    time.sleep(0.2)
    print("\r  %s -> %s  OK (%d KB%s)            " % (name, target(name), size // 1024, ", %d blocks sent twice" % bad if bad else ""))
    return True


if __name__ == "__main__":
    s = serial.Serial()
    s.port, s.baudrate, s.timeout, s.dtr, s.rts = sys.argv[1], 115200, 0.3, False, False
    s.open()
    good = sum(send(s, p) for p in sys.argv[2:] if os.path.isfile(p))
    s.close()
    print("%d file(s) sent." % good)
