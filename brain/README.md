# AI Brain

Your computer thinks for the device: no waiting time, free, and nothing leaves your house.

1. Double-click **Start AI Brain.bat** and leave the window open. The device finds it by itself (same WiFi).
2. On the device:
   - **Studio > AI Vision**: YOLO looks through the camera and says what it sees: people, about 200 things and tools,
     which fingers are up, and the emotion of a face.
   - **AI Chat > Add**: show a photo of the camera, a file of the SD card, or something from your phone
     (web page of the device > AI). Pictures, texts, code, PDF, Word.

**The chat needs a key, one time.** LM Studio asks every program for a key (API token):
LM Studio > Developer > Server Settings > Manage Tokens > Create Token. Put it in `lmstudio_key.txt` in this folder
(only the key) and start the brain again. The camera eyes work without it.

- Other words for YOLO: change the lists `TOOLS` and `THINGS` in `brain.py`.
- Another chat model: `model` in `settings.json` (it has to be able to look at pictures).
- Test a photo without the device: `venv\Scripts\python.exe brain.py test photo.jpg`
- New computer? On the device: AI Chat > More > Forget the computer. Then install Python 3.12 and run:
  `py -3.12 -m venv venv`, `venv\Scripts\pip install torch torchvision --index-url https://download.pytorch.org/whl/cu132`,
  `venv\Scripts\pip install ultralytics mediapipe opencv-python onnxruntime hsemotion-onnx pypdf pywin32 pillow`
- It only talks in your own network. The connection isn't encrypted, so use it at home, not on public WiFi.
