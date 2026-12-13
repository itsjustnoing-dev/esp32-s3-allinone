# Live wire check of the ESP32-P4-NANO: shows every second which wires are right. usage: wires.py COM25 [seconds]
import sys, time, os, serial

port = sys.argv[1] if len(sys.argv) > 1 else "COM25"
stop = time.time() + float(sys.argv[2]) if len(sys.argv) > 2 else None
os.system("")                                  # switches on colors in the Windows console
G, R, Y, D, N = "\x1b[92m", "\x1b[91m", "\x1b[93m", "\x1b[90m", "\x1b[0m"
OK, BAD, ASK = G + "OK     " + N, R + "NO WIRE" + N, Y + "LOOK   " + N
try:
    s = serial.Serial(port, 115200, timeout=0.5)
except Exception:
    print("Can't open " + port + ". Is the P4 connected, and is no other program using it?"); sys.exit(1)
s.dtr = False; s.rts = True; time.sleep(0.1); s.rts = False


def show(pins, info):
    out = ["", "  WIRE CHECK of the ESP32-P4-NANO   (push a wire in and watch it turn green, Ctrl+C = stop)", ""]
    missing = []
    for p in pins:
        gpio, name, up, down, ns, need = int(p[0]), p[1], p[2], p[3], int(p[4]), int(p[5])
        note = ""
        if gpio == 36:
            good = info.get("dht", ["0"])[0] == "1"
            mark = OK if good else ASK
            note = info["dht"][1] if good else "no answer: check DATA, 3V3 and GND"
        elif gpio in (2, 3):
            cam = info.get("camera", ["0", ""])
            mark = OK if cam[0] == "1" else (ASK if ns > need else BAD)
            note = cam[1]
        elif up == "0" and down == "0" and gpio not in (23, 4, 5):
            mark, note = (ASK, "pressed, or touching GND") if gpio in (22, 25, 26, 46, 47, 48) else (ASK, "touches GND?")
        else:
            mark = OK if ns > need else BAD
        if gpio in (20, 21) and mark == OK:
            v = int(p[6].split()[1])
            if not 1200 < v < 2900 and up != down:
                mark, note = ASK, "wire found, but no middle value: check the joystick's 3V3 and GND (or the stick is pushed)"
        if mark == BAD: missing.append(str(gpio))
        out.append("  %s GPIO%-3d %-15s %s%s%s" % (mark, gpio, name, D, note, N))
    out.append("")
    scr = info.get("screen", ["0"])[0] == "1"
    out.append("  Screen chip : " + (G + "ANSWERS" if scr else R + "no answer") + N)
    out.append("  Touch chip  : " + (G + "ANSWERS" if info.get("touch", ["0"])[0] == "1" else R + "no answer") + N)
    if "swapped" in info: out.append("  " + Y + "Swapped wires! " + info["swapped"][0] + N)
    if missing: out.append("  Still to do : GPIO " + ", ".join(missing))
    elif scr: out.append("  " + G + "All wires found. Press the RESET button on the P4 to go to the home screen." + N)
    print("\x1b[2J\x1b[H" + "\n".join(out), flush=True)


pins, info, keep, seen, t0 = [], {}, {}, False, time.time()
try:
    while stop is None or time.time() < stop:
        line = s.readline().decode("utf-8", "replace").strip()
        if not seen and time.time() - t0 > 15:
            print("The wire test didn't start. Run:  p4.ps1 flash " + port + " wiretest"); break
        if line.startswith("WT"): seen = True
        if line == "WT begin": pins, info = [], {}
        elif line == "WT searching": print("\n  All wires found, but the screen chip gives no answer. Trying every order of the 7 wires (45 seconds)...", flush=True)
        elif line.startswith("WT pin|"): pins.append(line[7:].split("|"))
        elif line.startswith("WT swapped|"): keep["swapped"] = line.split("|")[1:]
        elif line == "WT end": show(pins, {**keep, **info})
        elif line.startswith("WT ") and "|" in line: k, *v = line[3:].split("|"); info[k] = v
except KeyboardInterrupt:
    pass
s.close()
