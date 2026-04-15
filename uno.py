import pyaudio
import json
import serial
import serial.tools.list_ports
import time
import threading
from vosk import Model, KaldiRecognizer

# ─── Config ────────────────────────────────────────────────────
MODEL_PATH  = r"C:\Users\user\PycharmProjects\PythonProject10\vosk-model-small-en-us-0.15"
BAUD_RATE   = 9600
AUTO_DETECT = True    # Auto-find Arduino port
SERIAL_PORT = "COM14" # Used only if AUTO_DETECT = False

# ─── Voice to Command Mapping ──────────────────────────────────
COMMANDS = {
    # Forward
    "forward"        : "F",
    "go forward"     : "F",
    "move forward"   : "F",
    "go"             : "F",
    "ahead"          : "F",

    # Backward
    "back"           : "B",
    "backward"       : "B",
    "move back"      : "B",
    "go back"        : "B",
    "reverse"        : "B",
    "retreat"        : "B",

    # Left
    "left"           : "L",
    "turn left"      : "L",
    "go left"        : "L",
    "move left"      : "L",

    # Right
    "right"          : "R",
    "turn right"     : "R",
    "go right"       : "R",
    "move right"     : "R",

    # Stop
    "stop"           : "S",
    "halt"           : "S",
    "freeze"         : "S",
    "brake"          : "S",
    "wait"           : "S",
    "pause"          : "S",

    # Speed
    "speed up"       : "X",
    "faster"         : "X",
    "turbo"          : "X",
    "boost"          : "X",
    "accelerate"     : "X",
    "slow down"      : "x",
    "slower"         : "x",
    "slow"           : "x",
    "decelerate"     : "x",

    # Special maneuvers
    "turn around"    : "T",
    "spin around"    : "T",
    "u turn"         : "T",
    "circle"         : "C",
    "spin"           : "C",
    "dance"          : "D",
    "zig zag"        : "Z",
    "scan"           : "SCN",
    "charge"         : "CHG",
    "sneak"          : "SNK",
    "panic"          : "PNC",
    "drift"          : "DFT",
    "fuck off"       : "DFT",
}

# ─── Focused Grammar ───────────────────────────────────────────
GRAMMAR_WORDS = list(set(
    word
    for phrase in COMMANDS.keys()
    for word in phrase.split()
))
GRAMMAR_JSON = json.dumps(GRAMMAR_WORDS + ["[unk]"])

# ─── Serial Connection ─────────────────────────────────────────
def find_arduino_port():
    ports = serial.tools.list_ports.comports()
    for port in ports:
        desc = (port.description or "").lower()
        if "arduino" in desc or "ch340" in desc or "usb serial" in desc \
                or "ttyACM" in port.device or "ttyUSB" in port.device:
            return port.device
    if ports:
        return ports[0].device
    return None

def connect_serial():
    port = find_arduino_port() if AUTO_DETECT else SERIAL_PORT
    if not port:
        raise SystemExit("❌ No Arduino found. Check USB cable.")

    print(f"[Serial] Connecting to {port} at {BAUD_RATE} baud...")
    print("         (Close Arduino IDE Serial Monitor if you see Access Denied)")

    try:
        ser = serial.Serial(port, BAUD_RATE, timeout=2)
    except serial.SerialException as e:
        if "Access is denied" in str(e) or "PermissionError" in str(e):
            raise SystemExit(f"❌ Port {port} is in use — close Arduino IDE Serial Monitor first.")
        raise SystemExit(f"❌ Could not open port: {e}")

    time.sleep(2)  # Wait for Arduino reset

    print("[Serial] Waiting for Arduino READY signal...")
    start = time.time()
    while time.time() - start < 10:
        if ser.in_waiting:
            line = ser.readline().decode("utf-8", errors="ignore").strip()
            if line == "READY":
                print(f"✅ Arduino ready on {port}\n")
                return ser
    raise SystemExit("❌ Arduino did not respond. Check upload & baud rate.")

# ─── Send Serial Command to Arduino ───────────────────────────
ser_lock = threading.Lock()

def send_command(ser, cmd):
    with ser_lock:
        try:
            ser.write((cmd + "\n").encode("utf-8"))
            ser.flush()

            # Read response with timeout
            start = time.time()
            while time.time() - start < 2:
                if ser.in_waiting:
                    line = ser.readline().decode("utf-8", errors="ignore").strip()
                    if line.startswith("CMD:"):
                        parts = {k: v for k, v in (p.split(":") for p in line.split() if ":" in p)}
                        dist  = parts.get("DIST",  "?")
                        speed = parts.get("SPEED", "?")
                        print(f"  ✅ Sent: {cmd}  |  Dist: {dist}cm  Speed: {speed}")
                        return
                    elif line in ("BLOCKED", "AUTO-STOP"):
                        print(f"  ⚠️  Arduino: {line}")
        except serial.SerialException as e:
            print(f"  ❌ Serial error: {e}")

# ─── Background listener (prints AUTO-STOP etc in real time) ──
def start_listener(ser):
    def _listen():
        while True:
            try:
                if ser.in_waiting:
                    line = ser.readline().decode("utf-8", errors="ignore").strip()
                    if line and not line.startswith("CMD:"):
                        print(f"\n  [Arduino] {line}")
            except:
                break
    threading.Thread(target=_listen, daemon=True).start()

# ─── Match Recognised Text to Command ─────────────────────────
def parse_command(text):
    text = text.lower().strip()
    print(f"  👂 Heard: '{text}'")

    if text in COMMANDS:
        return COMMANDS[text]

    best_match = None
    best_len   = 0
    for phrase, cmd in COMMANDS.items():
        if phrase in text and len(phrase) > best_len:
            best_match = cmd
            best_len   = len(phrase)

    return best_match

# ─── Mic Setup Helper ─────────────────────────────────────────
def open_stream(p, model, mic_index, rate=16000):
    recognizer = KaldiRecognizer(model, rate, GRAMMAR_JSON)
    stream = p.open(
        format=pyaudio.paInt16,
        channels=1,
        rate=rate,
        input=True,
        input_device_index=mic_index,
        frames_per_buffer=8192
    )
    return stream, recognizer

# ─── Main ──────────────────────────────────────────────────────
def main():
    print("=" * 52)
    print("   OFFLINE VOICE CONTROLLED ROBOT  (Vosk + USB)")
    print("=" * 52)

    # Connect to Arduino first
    ser = connect_serial()
    start_listener(ser)

    # Load Vosk model
    print("Loading Vosk model...")
    model = Model(MODEL_PATH)
    print("✅ Model loaded!\n")

    p = pyaudio.PyAudio()

    print("Available Microphones:")
    print("-" * 42)
    for i in range(p.get_device_count()):
        dev = p.get_device_info_by_index(i)
        if dev['maxInputChannels'] > 0:
            print(f"  [{i}] {dev['name']}")
    print("-" * 42)

    MIC_INDEX = 2  # ← Change if needed

    try:
        stream, recognizer = open_stream(p, model, MIC_INDEX, rate=16000)
        print(f"\n✅ Mic [{MIC_INDEX}]: {p.get_device_info_by_index(MIC_INDEX)['name']} @ 16000Hz")
    except Exception as e:
        print(f"\n⚠️  16000Hz failed: {e}")
        print("   Trying 8000Hz fallback...")
        try:
            stream, recognizer = open_stream(p, model, MIC_INDEX, rate=8000)
            print(f"✅ Mic [{MIC_INDEX}] @ 8000Hz")
        except Exception as e2:
            print(f"❌ Could not open mic: {e2}")
            p.terminate()
            return

    stream.start_stream()

    print(f"\n🤖 Mode     : USB Serial")
    print("🎙️  Listening : (Ctrl+C to quit)\n")
    print("-" * 52)
    print(" Commands: forward, back, left, right, stop")
    print("           circle, dance, zig zag, scan,")
    print("           charge, sneak, panic, turn around")
    print("-" * 52 + "\n")

    try:
        while True:
            data = stream.read(4096, exception_on_overflow=False)

            if recognizer.AcceptWaveform(data):
                result = json.loads(recognizer.Result())
                text   = result.get("text", "").strip()

                if text:
                    cmd = parse_command(text)
                    if cmd:
                        print(f"  ✅ Command : {cmd}")
                        send_command(ser, cmd)
                    else:
                        print(f"  ❌ No match : '{text}'")
            else:
                partial      = json.loads(recognizer.PartialResult())
                partial_text = partial.get("partial", "")
                if partial_text:
                    print(f"  ... {partial_text:<40}", end="\r")

    except KeyboardInterrupt:
        print("\n\n🛑 Stopping robot and exiting...")
        send_command(ser, "S")
        stream.stop_stream()
        stream.close()
        p.terminate()
        ser.close()
        print("✅ Done. Goodbye!")

if __name__ == "__main__":
    main()
