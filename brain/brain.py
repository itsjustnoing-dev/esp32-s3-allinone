"""AI Brain: this computer does the heavy thinking for the ESP32-P4 device. Start it with "Start AI Brain.bat".

 - Chat: LM Studio on this computer (a model that can look at pictures), with a key you make there: see lm_key(). Free, no waiting time, nothing leaves the house.
 - Eyes: YOLO names about 200 things (people, animals, tools...), MediaPipe finds the fingers, YuNet faces, HSEmotion the emotion.
 - Voice: Windows reads the names out loud, the sound plays on the device.

How they meet: this program calls "who is there?" into the home network, the device answers and this program connects TO the
device (so the Windows firewall needs no hole). The device remembers the first brain it met and refuses others.

One message = "BR", type (1 byte), flags (1 byte), number (4), length (4), then the data. Little endian.
"""
import base64, io, json, os, queue, re, secrets, socket, struct, subprocess, sys, threading, time, traceback, urllib.error, urllib.request, zipfile
from pathlib import Path

HERE, START = Path(__file__).resolve().parent, Path.cwd()
PORT_CALL, PORT = 8791, 8790
CHAT, LOOK, STOP, SAY = 1, 2, 3, 4                                    # from the device
HELLO, TEXT, DONE, SEEN, VOICE, PING, STATUS = 10, 11, 12, 13, 14, 15, 16   # to the device

CONFIG = {"model": "google/gemma-4-e4b", "lm_studio": "http://127.0.0.1:1234", "yolo": "yoloe-26l-seg.pt", "voice": True}
cfg_file = HERE / "settings.json"
if cfg_file.exists():
    CONFIG.update(json.loads(cfg_file.read_text("utf8")))
else:
    cfg_file.write_text(json.dumps(CONFIG, indent=2), "utf8")


def log(*a):
    line = time.strftime("%H:%M:%S ") + " ".join(str(x) for x in a)
    print(line, flush=True)


def brain_id():
    f = HERE / "brain_id.txt"
    if not f.exists():
        f.write_text(secrets.token_hex(16))
    return f.read_text().strip()


# ------------------------------------------------------------------ the chat (LM Studio)

def lms(*args, timeout=60):
    exe = Path.home() / ".lmstudio/bin/lms.exe"
    return subprocess.run([str(exe), *args], capture_output=True, text=True, timeout=timeout, encoding="utf8", errors="replace",
                          creationflags=subprocess.CREATE_NO_WINDOW)


KEY_FILE = HERE / "lmstudio_key.txt"
KEY_HELP = f"""
  LM Studio wants a key (an "API token") from every program that uses it. Make one for this program:
    1. Open LM Studio, go to Developer > Server Settings > Manage Tokens, and create a token.
    2. Put it in the file {KEY_FILE} (only the key, nothing else).
    3. Start this program again.
  The camera eyes (YOLO) work without it.
"""


def lm_key():
    return KEY_FILE.read_text("utf8").strip() if KEY_FILE.exists() else ""


def lm_headers():
    k = lm_key()
    return {"Authorization": "Bearer " + k} if k else {}


def lm_ask():
    """'ok', 'key' (it wants a key, or another one) or '' (it doesn't run)"""
    try:
        urllib.request.urlopen(urllib.request.Request(CONFIG["lm_studio"] + "/v1/models", headers=lm_headers()), timeout=3).read()
        return "ok"
    except urllib.error.HTTPError as e:
        return "key" if e.code in (401, 403) else ""
    except OSError:
        return ""


def lm_start():
    r = lm_ask()
    if r:
        return r
    log("starting the LM Studio server")
    try:
        lms("server", "start")
    except Exception as e:
        log("LM Studio:", e)
    for _ in range(20):
        r = lm_ask()
        if r:
            return r
        time.sleep(1)
    return ""


def picture_url(data, size=1024):
    from PIL import Image, ImageOps
    im = ImageOps.exif_transpose(Image.open(io.BytesIO(data))).convert("RGB")
    im.thumbnail((size, size))
    b = io.BytesIO()
    im.save(b, "JPEG", quality=88)
    return "data:image/jpeg;base64," + base64.b64encode(b.getvalue()).decode()


def file_parts(name, data):
    """A file becomes what the model understands: a picture, or text."""
    ext = name.lower().rsplit(".", 1)[-1]
    limit = 24000
    if data[:3] == b"\xff\xd8\xff" or data[:4] in (b"\x89PNG", b"GIF8", b"RIFF") and data[8:12] != b"WAVE" or data[:2] == b"BM":
        return [{"type": "text", "text": f"(Picture: {name})"}, {"type": "image_url", "image_url": {"url": picture_url(data)}}]
    text = ""
    if data[:5] == b"%PDF-":
        from pypdf import PdfReader
        for p in PdfReader(io.BytesIO(data)).pages:
            text += (p.extract_text() or "") + "\n"
            if len(text) > limit:
                break
        if not text.strip():
            text = "(This PDF has no readable text, only pictures.)"
    elif data[:2] == b"PK" and ext in ("docx", "pptx", "odt"):
        z = zipfile.ZipFile(io.BytesIO(data))
        for n in sorted(z.namelist()):
            if n in ("word/document.xml", "content.xml") or n.startswith("ppt/slides/slide"):
                x = z.open(n).read(4_000_000).decode("utf8", "replace")
                text += re.sub(r"<[^>]+>", "", re.sub(r"</(w:p|a:p|text:p)>", "\n", x)) + "\n"
    elif b"\0" in data[:4000]:
        text = f"(The file {name} has {len(data)} bytes of data that can't be read as text or a picture.)"
    else:
        text = data.decode("utf8", "replace")
    if len(text) > limit:
        text = text[:limit] + "\n(... the rest of the file was cut off)"
    return [{"type": "text", "text": f"File {name}:\n---\n{text}\n---"}]


def chat(body, files, on_text, stopped):
    """body = {"system":..., "messages":[{"role","content"}]}; files = {question: [(name, data)]}, also of earlier questions."""
    r = lm_start()
    if r != "ok":
        raise RuntimeError("LM Studio wants its key: look at the window on the computer" if r else "LM Studio didn't start on the computer")
    msgs = [{"role": "system", "content": body.get("system", "")}] + body["messages"]
    for i, m in enumerate(msgs):
        if m["role"] == "user" and m["content"] in files:
            parts = [p for n, d in files[m["content"]] for p in file_parts(n, d)]
            msgs[i] = {"role": "user", "content": parts + [{"type": "text", "text": m["content"]}]}
    req = {"model": CONFIG["model"], "messages": msgs, "stream": True, "max_tokens": 3000, "temperature": 0.7, "ttl": 1800}
    r = urllib.request.Request(CONFIG["lm_studio"] + "/v1/chat/completions", json.dumps(req).encode(), {"Content-Type": "application/json", **lm_headers()})
    got = False
    try:
        with urllib.request.urlopen(r, timeout=180) as f:
            for line in f:
                if stopped():
                    return
                if not line.startswith(b"data:") or b"[DONE]" in line:
                    continue
                j = json.loads(line[5:])
                if "error" in j:
                    raise RuntimeError(str(j["error"])[:150])
                t = (j.get("choices") or [{}])[0].get("delta", {}).get("content")
                if t:
                    got = True
                    on_text(t)
    except urllib.error.HTTPError as e:
        raise RuntimeError("LM Studio: " + e.read().decode("utf8", "replace")[:150])
    if not got:
        raise RuntimeError("The model gave no answer")


# ------------------------------------------------------------------ the eyes

PEOPLE = "person"
TOOLS = """hammer, screwdriver, pliers, wrench, adjustable wrench, drill, saw, scissors, utility knife, tape measure, ruler, soldering iron, multimeter,
paint brush, broom, shovel, axe, ladder, flashlight, magnifying glass, tweezers, glue stick, tape roll, stapler, screw, level, hex key, clamp"""
THINGS = """dog, cat, bird, fish, horse, rabbit, hamster, turtle, spider, insect, butterfly, teddy bear, doll, toy car, lego brick, action figure, dice, playing card,
puzzle, soccer ball, basketball, tennis ball, balloon, skateboard, bicycle, scooter, car, bus, truck, motorcycle, train, airplane, boat, drone, helmet,
chair, gaming chair, couch, bed, table, desk, shelf, cabinet, door, window, curtain, lamp, light bulb, ceiling fan, mirror, clock, picture frame, poster, plant, flower, vase, rug, pillow, blanket,
television, computer monitor, laptop, keyboard, computer mouse, game controller, headphones, earbuds, microphone, speaker, smartphone, tablet computer, smartwatch, camera, webcam, remote control, printer, router,
circuit board, breadboard, electric cable, power plug, battery, usb stick, sd card, led strip, joystick, small screen, computer case, power strip,
book, notebook, paper, pen, pencil, marker, eraser, calculator, backpack, handbag, wallet, coin, banknote, key, umbrella, suitcase, box, plastic bag, trash can,
cup, mug, glass, bottle, can, plate, bowl, fork, knife, spoon, pan, pot, kettle, microwave, toaster, oven, refrigerator, sink, faucet, toilet, towel, toothbrush, toothpaste, soap, hairbrush, tissue box,
apple, banana, orange, lemon, strawberry, grapes, tomato, carrot, potato, broccoli, bread, sandwich, pizza, burger, french fries, hot dog, cake, cookie, donut, chocolate, ice cream, candy, egg, cheese,
hat, cap, glasses, sunglasses, shirt, hoodie, jacket, trousers, shoe, sneaker, sock, glove, scarf, tie, belt, necklace, ring, bracelet, guitar, piano, drum, violin, fire extinguisher, stairs, traffic light, stop sign"""


def names(s):
    return [x.strip() for x in s.replace("\n", " ").split(",") if x.strip()]


KIND_THING, KIND_PERSON, KIND_HAND, KIND_FACE, KIND_TOOL = range(5)
MP = "https://storage.googleapis.com/mediapipe-models/"


def model_file(name, url):
    f = HERE / "models" / name
    if not f.exists():
        f.parent.mkdir(exist_ok=True)
        log("downloading", name)
        tmp = f.with_suffix(".part")
        urllib.request.urlretrieve(url, tmp)
        tmp.rename(f)
    return str(f)


class Eyes:
    def __init__(self, status):
        import numpy as np, cv2, torch, mediapipe as mp
        self.np, self.cv2, self.mp = np, cv2, mp
        (HERE / "models").mkdir(exist_ok=True)
        os.chdir(HERE / "models")                      # (the YOLO files land here)
        status("Loading YOLO...")
        self.dev = 0 if torch.cuda.is_available() else "cpu"
        self.tools = set(names(TOOLS))
        self.labels = [PEOPLE] + names(TOOLS) + names(THINGS)
        from ultralytics import YOLOE
        self.yolo = YOLOE(CONFIG["yolo"])
        self.yolo.set_classes(self.labels)
        status("Loading fingers and faces...")
        from mediapipe.tasks import python as mpt
        from mediapipe.tasks.python import vision as v
        base = lambda f: mpt.BaseOptions(model_asset_buffer=Path(f).read_bytes())
        self.hands = v.GestureRecognizer.create_from_options(v.GestureRecognizerOptions(
            base_options=base(model_file("gesture_recognizer.task", MP + "gesture_recognizer/gesture_recognizer/float16/latest/gesture_recognizer.task")), num_hands=4))
        self.faces = cv2.FaceDetectorYN.create(model_file("face_detection_yunet_2023mar.onnx",
            "https://github.com/opencv/opencv_zoo/raw/main/models/face_detection_yunet/face_detection_yunet_2023mar.onnx"), "", (320, 240), 0.7)
        try:
            from hsemotion_onnx.facial_emotions import HSEmotionRecognizer
            self.mood = HSEmotionRecognizer(model_name="enet_b0_8_best_vgaf")
        except Exception as e:
            log("no emotions:", e)
            self.mood = None
        self.smooth = {}
        self.look(self._blank())                       # (the first picture takes longest)
        log("eyes ready on", "the graphics card" if self.dev == 0 else "the processor")

    def _blank(self):
        return self.cv2.imencode(".jpg", self.np.zeros((240, 320, 3), "uint8"))[1].tobytes()

    @staticmethod
    def fingers(lm):
        """Which fingers are stretched: far from the wrist compared to their middle joint."""
        d = lambda a, b: ((lm[a].x - lm[b].x) ** 2 + (lm[a].y - lm[b].y) ** 2 + (lm[a].z - lm[b].z) ** 2) ** 0.5
        up = []
        # the thumb: is its tip further from the little finger side than its joint?
        if d(4, 17) > d(3, 17) * 1.08 and d(4, 5) > d(2, 5) * 0.75:
            up.append("thumb")
        for n, tip, pip in (("index finger", 8, 6), ("middle finger", 12, 10), ("ring finger", 16, 14), ("little finger", 20, 18)):
            if d(tip, 0) > d(pip, 0) * 1.12:
                up.append(n)
        return up

    def hand_name(self, up, gesture):
        g = {"Thumb_Up": "Thumbs up", "Thumb_Down": "Thumbs down", "ILoveYou": "I love you sign"}.get(gesture)
        if g:
            return g
        if not up:
            return "Fist"
        if len(up) == 5:
            return "Open hand, 5 fingers"
        if up == ["index finger", "middle finger"]:
            return "Peace, 2 fingers"
        if up == ["thumb", "little finger"]:
            return "Call me sign"
        if up == ["index finger", "little finger"]:
            return "Rock sign"
        if len(up) == 1:
            return up[0].capitalize()
        short = [u.replace(" finger", "") for u in up]
        return f"{len(up)} fingers: " + ", ".join(short)

    def look(self, jpg):
        np, cv2 = self.np, self.cv2
        im = cv2.imdecode(np.frombuffer(jpg, np.uint8), cv2.IMREAD_COLOR)
        if im is None:
            return [], "", 0
        H, W = im.shape[:2]
        t0 = time.perf_counter()
        out = []                                       # (kind, x0, y0, x1, y1, percent, name)
        r = self.yolo.predict(im, imgsz=640, conf=0.3, iou=0.5, agnostic_nms=True, device=self.dev, verbose=False, max_det=12)[0]
        for b in r.boxes:
            n = self.labels[int(b.cls)]
            x0, y0, x1, y1 = (int(v) for v in b.xyxy[0].tolist())
            out.append([KIND_PERSON if n == PEOPLE else KIND_TOOL if n in self.tools else KIND_THING, x0, y0, x1, y1, int(float(b.conf) * 100), n.capitalize()])
        big = cv2.resize(im, (W * 2, H * 2), interpolation=cv2.INTER_LINEAR)
        rgb = cv2.cvtColor(big, cv2.COLOR_BGR2RGB)
        mi = self.mp.Image(image_format=self.mp.ImageFormat.SRGB, data=rgb)
        h = self.hands.recognize(mi)
        for i, lm in enumerate(h.hand_landmarks):
            xs, ys = [p.x * W for p in lm], [p.y * H for p in lm]
            up = self.fingers(h.hand_world_landmarks[i])
            g = h.gestures[i][0].category_name if i < len(h.gestures) and h.gestures[i] else ""
            c = int(h.handedness[i][0].score * 100) if i < len(h.handedness) and h.handedness[i] else 90
            out.append([KIND_HAND, int(min(xs)) - 6, int(min(ys)) - 6, int(max(xs)) + 6, int(max(ys)) + 6, c, self.hand_name(up, g)])
        self.faces.setInputSize((W * 2, H * 2))
        found = self.faces.detect(big)[1]
        for d in (found if found is not None else [])[:6]:
            x, y, w, hh = (int(q) for q in d[:4])
            name = "Face"
            x0, y0, x1, y1 = max(0, x - w // 10), max(0, y - hh // 12), min(W * 2, x + w + w // 10), min(H * 2, y + hh + hh // 12)
            if self.mood and x1 - x0 > 40 and y1 - y0 > 40:
                _, s = self.mood.predict_emotions(rgb[y0:y1, x0:x1], logits=False)
                key = round((x0 + x1) / 160)           # (a calm answer: mix it with the last ones of a face in that place)
                old = self.smooth.get(key)
                s = np.asarray(s) if old is None or time.time() - old[1] > 2 else old[0] * 0.6 + np.asarray(s) * 0.4
                self.smooth[key] = (s, time.time())
                k = int(np.argmax(s))
                emo = ["Angry", "Annoyed", "Disgusted", "Scared", "Happy", "Neutral", "Sad", "Surprised"][k]
                name = emo + " face"
            out.append([KIND_FACE, x0 // 2, y0 // 2, x1 // 2, y1 // 2, int(d[14] * 100), name])
        out.sort(key=lambda o: {KIND_PERSON: 0, KIND_THING: 1, KIND_TOOL: 1, KIND_HAND: 2, KIND_FACE: 3}[o[0]])
        return out, self.sentence(out), int((time.perf_counter() - t0) * 1000)

    @staticmethod
    def sentence(out):
        count = {}
        for o in out:
            n = o[6].lower()
            count[n] = count.get(n, 0) + 1
        if not count:
            return ""
        many = lambda n: "people" if n == "person" else n if n.endswith("s") or "," in n else n + "s"
        s = ", ".join(f"{c} {many(n)}" if c > 1 else n for n, c in list(count.items())[:6])
        return s[0].upper() + s[1:]


def pack_seen(objs, sentence, ms):
    b = struct.pack("<HH", len(objs[:20]), min(ms, 65535))
    for k, x0, y0, x1, y1, c, n in objs[:20]:
        nb = n.encode("ascii", "replace")[:39]
        b += struct.pack("<hhhhBBB", x0, y0, x1, y1, min(c, 100), k, len(nb)) + nb
    s = sentence.encode("ascii", "replace")[:150]
    return b + struct.pack("<B", len(s)) + s


# ------------------------------------------------------------------ the voice

def speak(text):
    """Windows reads the text: 22050 samples a second, 16 bit, mono."""
    import pythoncom, win32com.client
    pythoncom.CoInitialize()
    try:
        v = win32com.client.Dispatch("SAPI.SpVoice")
        m = win32com.client.Dispatch("SAPI.SpMemoryStream")
        m.Format.Type = 22
        v.AudioOutputStream = m
        v.Rate = 1
        v.Speak(text)
        return bytes(m.GetData())
    finally:
        pythoncom.CoUninitialize()


# ------------------------------------------------------------------ the connection

CHAT_OK = False


class Link:
    eyes = None
    eyes_lock = threading.Lock()

    def __init__(self, sock, who):
        self.s, self.who = sock, who
        self.wlock = threading.Lock()
        self.alive = True
        self.stop_id = -1
        self.files = {}
        self.chats, self.say = queue.Queue(), queue.Queue(maxsize=2)
        self.frame, self.new_frame = None, threading.Event()

    def send(self, typ, num=0, data=b"", flags=0):
        with self.wlock:
            self.s.sendall(b"BR" + struct.pack("<BBII", typ, flags, num, len(data)) + data)

    def status(self, t):
        log(t)
        try:
            self.send(STATUS, 0, t.encode())
        except OSError:
            pass

    def read(self, n):
        b = bytearray()
        while len(b) < n:
            p = self.s.recv(min(65536, n - len(b)))
            if not p:
                raise ConnectionError("the device went away")
            b += p
        return bytes(b)

    def run(self):
        self.s.settimeout(None)                        # (the device only speaks when it has something to say)
        self.s.ioctl(socket.SIO_KEEPALIVE_VALS, (1, 8000, 2000))   # ...but notice it when it's switched off
        hello = {"name": socket.gethostname(), "id": brain_id(), "model": CONFIG["model"].split("/")[-1], "chat": CHAT_OK}
        self.send(HELLO, 0, json.dumps(hello).encode())
        for f in (self.chat_worker, self.look_worker, self.say_worker, self.pinger):
            threading.Thread(target=f, daemon=True).start()
        try:
            while True:
                h = self.read(12)
                if h[:2] != b"BR":
                    raise ConnectionError("strange data")
                typ, flags, num, n = struct.unpack("<BBII", h[2:])
                if n > 40_000_000:
                    raise ConnectionError("too much data")
                data = self.read(n)
                if typ == CHAT:
                    self.chats.put((num, data))
                elif typ == LOOK:
                    self.frame = (num, data)           # only the newest picture counts
                    self.new_frame.set()
                elif typ == STOP:
                    self.stop_id = num
                elif typ == SAY:
                    try:
                        self.say.put_nowait(data.decode("utf8", "replace"))
                    except queue.Full:
                        pass
                elif typ == STATUS and data == b"no":
                    log("The device already has another brain. On the device: AI Chat > More > Forget the computer.")
                    time.sleep(20)
                    return
        finally:
            self.alive = False
            self.new_frame.set()
            self.chats.put(None)
            self.s.close()

    def pinger(self):
        while self.alive:
            time.sleep(4)
            try:
                self.send(PING)
            except OSError:
                return

    def chat_worker(self):
        while self.alive:
            job = self.chats.get()
            if not job:
                return
            num, data = job
            try:
                jl, nf = struct.unpack_from("<II", data)
                body, at, files = json.loads(data[8:8 + jl]), 8 + jl, []
                for _ in range(nf):
                    nl, dl = struct.unpack_from("<II", data, at)
                    at += 8
                    files.append((data[at:at + nl].decode("utf8", "replace"), data[at + nl:at + nl + dl]))
                    at += nl + dl
                log("question:", body["messages"][-1]["content"][:80], [f"{n} ({len(d)} bytes)" for n, d in files] or "")
                t0 = time.time()
                if files:                              # remember them: the next question may be about the same picture
                    self.files[body["messages"][-1]["content"]] = files
                    while len(self.files) > 3:
                        del self.files[next(iter(self.files))]
                chat(body, self.files, lambda t: self.send(TEXT, num, t.encode()), lambda: self.stop_id == num or not self.alive)
                self.send(DONE, num)
                log(f"answered in {time.time() - t0:.1f} s")
            except OSError:
                return
            except Exception as e:
                traceback.print_exc()
                try:
                    self.send(DONE, num, str(e)[:200].encode(), 1)
                except OSError:
                    return

    def look_worker(self):
        while self.alive:
            self.new_frame.wait()
            self.new_frame.clear()
            f, self.frame = self.frame, None
            if not f:
                continue
            try:
                with Link.eyes_lock:
                    if Link.eyes is None:
                        Link.eyes = Eyes(self.status)
                    objs, sentence, ms = Link.eyes.look(f[1])
                self.send(SEEN, f[0], pack_seen(objs, sentence, ms))
            except OSError:
                return
            except Exception as e:
                traceback.print_exc()
                self.status("Eyes: " + str(e)[:80])
                time.sleep(3)

    def say_worker(self):
        while self.alive:
            try:
                t = self.say.get(timeout=2)
            except queue.Empty:
                continue
            try:
                if CONFIG["voice"]:
                    self.send(VOICE, 0, speak(t[:700])[:3_900_000])
            except OSError:
                return
            except Exception as e:
                log("voice:", e)


def find_device():
    """Calls into every network of this computer. Returns the address of a device that answers."""
    last = HERE / "device.txt"
    mine = {a[4][0] for a in socket.getaddrinfo(socket.gethostname(), None, socket.AF_INET)}
    socks = []
    for ip in mine:
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        try:
            s.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
            s.bind((ip, 0))
            s.settimeout(0.4)
            to = [ip.rsplit(".", 1)[0] + ".255"]
            if last.exists():
                to.append(last.read_text().strip())
            for t in to:
                s.sendto(b"ESPBRAIN1?", (t, PORT_CALL))
            socks.append(s)
        except OSError:
            s.close()
    found = None
    for s in socks:
        try:
            d, a = s.recvfrom(64)
            if d.startswith(b"ESPBRAIN1!"):
                found = a[0]
        except OSError:
            pass
        s.close()
    if found:
        last.write_text(found)
    return found


def main():
    if len(sys.argv) > 1 and sys.argv[1] == "test":    # brain.py test picture.jpg : what do the eyes see?
        e = Eyes(log)
        for p in (str((START / a).resolve()) for a in sys.argv[2:]):
            for _ in range(3):
                objs, s, ms = e.look(Path(p).read_bytes())
            print(p, ms, "ms:", s)
            for o in objs:
                print("   ", o)
        return
    print("AI Brain for the ESP device. Keep this window open. Stop: close it.\n")
    global CHAT_OK
    r = lm_start()
    CHAT_OK = r == "ok"
    log("the chat (LM Studio) is ready" if CHAT_OK else "LM Studio didn't start: only the camera eyes work now" if not r else "only the camera eyes work now:")
    if r == "key":
        print(KEY_HELP)
    waiting = False
    while True:
        ip = find_device()
        if not ip:
            if not waiting:
                log("looking for the device... (it has to be on the same WiFi / network)")
            waiting = True
            time.sleep(1.5)
            continue
        waiting = False
        try:
            s = socket.create_connection((ip, PORT), 4)
            s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            log("connected to the device at", ip)
            Link(s, ip).run()
        except (OSError, ConnectionError) as e:
            log("connection closed:", e)
        time.sleep(1)


if __name__ == "__main__":
    main()
