import pyaudio
import json
import requests
import threading
from vosk import Model, KaldiRecognizer
from pynput import keyboard

# ─── Config ─────────────────────────────────────────────
ROBOT_IP   = "192.168.137.219"   # ← Update after checking Serial Monitor
ROBOT_PORT = 80
MODEL_PATH = r"C:\Users\user\PycharmProjects\PythonProject10\vosk-model-small-en-us-0.15"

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
    "speed up"       : "X" ,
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

# ─── Keyboard to Command Mapping ──────────────────────────────
# Arrow keys + WASD for movement, other keys for special commands
KEY_COMMANDS = {
    # Movement — Arrow keys
    "Key.up"    : ("F",   "↑  Forward"),
    "Key.down"  : ("B",   "↓  Backward"),
    "Key.left"  : ("L",   "←  Turn Left"),
    "Key.right" : ("R",   "→  Turn Right"),

    # Movement — WASD
    "w"         : ("F",   "W  Forward"),
    "s"         : ("B",   "S  Backward"),
    "a"         : ("L",   "A  Turn Left"),
    "d"         : ("R",   "D  Turn Right"),

    # Stop
    " "         : ("S",   "SPACE  Stop"),
    "Key.space" : ("S",   "SPACE  Stop"),

    # Speed
    "+"         : ("X",   "+  Speed Up"),
    "="         : ("X",   "=  Speed Up"),
    "-"         : ("x",   "-  Slow Down"),

    # Special maneuvers — number keys
    "1"         : ("T",   "1  Turn Around"),
    "2"         : ("C",   "2  Circle"),
    "3"         : ("D",   "3  Dance"),
    "4"         : ("Z",   "4  Zig Zag"),
    "5"         : ("SCN", "5  Scan"),
    "6"         : ("CHG", "6  Charge"),
    "7"         : ("SNK", "7  Sneak"),
    "8"         : ("PNC", "8  Panic"),
}

# ─── Focused Grammar ──────────────────────────────────────────
GRAMMAR_WORDS = list(set(
    word
    for phrase in COMMANDS.keys()
    for word in phrase.split()
))
GRAMMAR_JSON = json.dumps(GRAMMAR_WORDS + ["[unk]"])

# ─── Send HTTP Command to Arduino ─────────────────────────────
def send_command(cmd, source="?"):
    url = f"http://{ROBOT_IP}:{ROBOT_PORT}/{cmd}"
    try:
        response = requests.get(url, timeout=2)
        print(f"  [{source}] ✅ Sent: {cmd}  |  Robot: {response.text.strip()}")
    except requests.exceptions.Timeout:
        print(f"  [{source}] ⚠️  Timeout sending: {cmd}")
    except requests.exceptions.ConnectionError:
        print(f"  [{source}] ❌ Connection error — is robot on {ROBOT_IP}?")
    except Exception as e:
        print(f"  [{source}] ❌ Error: {e}")

# ─── Keyboard Handler ─────────────────────────────────────────
# Tracks held keys to avoid spamming the robot
held_keys = set()

def on_press(key):
    try:
        # Get key string — char for normal keys, name for special keys
        key_str = key.char if hasattr(key, 'char') and key.char else str(key)
    except AttributeError:
        key_str = str(key)

    if key_str in held_keys:
        return  # Already held, don't resend

    held_keys.add(key_str)

    if key_str in KEY_COMMANDS:
        cmd, label = KEY_COMMANDS[key_str]
        print(f"  [KEY] {label}")
        # Send in a thread so keyboard stays responsive
        threading.Thread(target=send_command, args=(cmd, "KEY"), daemon=True).start()

def on_release(key):
    try:
        key_str = key.char if hasattr(key, 'char') and key.char else str(key)
    except AttributeError:
        key_str = str(key)

    held_keys.discard(key_str)

    # Auto-stop when movement key is released
    movement_keys = {"Key.up", "Key.down", "Key.left", "Key.right", "w", "s", "a", "d"}
    if key_str in movement_keys:
        threading.Thread(target=send_command, args=("S", "KEY-RELEASE"), daemon=True).start()

# ─── Match Recognised Text to Command ─────────────────────────
def parse_command(text):
    text = text.lower().strip()
    print(f"  [MIC] 👂 Heard: '{text}'")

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

# ─── Voice Listener Thread ────────────────────────────────────
def voice_thread(stream, recognizer):
    print("  [MIC] Voice listening started.\n")
    while True:
        try:
            data = stream.read(4096, exception_on_overflow=False)

            if recognizer.AcceptWaveform(data):
                result = json.loads(recognizer.Result())
                text   = result.get("text", "").strip()

                if text:
                    cmd = parse_command(text)
                    if cmd:
                        print(f"  [MIC] ✅ Command : {cmd}")
                        send_command(cmd, "MIC")
                    else:
                        print(f"  [MIC] ❌ No match : '{text}'")
            else:
                partial      = json.loads(recognizer.PartialResult())
                partial_text = partial.get("partial", "")
                if partial_text:
                    print(f"  [MIC] ... {partial_text:<40}", end="\r")
        except Exception:
            break

# ─── Main ──────────────────────────────────────────────────────
def main():
    print("=" * 52)
    print("   VOICE + KEYBOARD ROBOT CONTROLLER")
    print("=" * 52)

    # ── Load Vosk model ──
    print("Loading Vosk model...")
    model = Model(MODEL_PATH)
    print("✅ Model loaded!\n")

    # ── PyAudio init ──
    p = pyaudio.PyAudio()

    print("Available Microphones:")
    print("-" * 42)
    for i in range(p.get_device_count()):
        dev = p.get_device_info_by_index(i)
        if dev['maxInputChannels'] > 0:
            print(f"  [{i}] {dev['name']}")
    print("-" * 42)

    MIC_INDEX = 2   # ← Change if needed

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

    print(f"\n🤖 Robot IP : http://{ROBOT_IP}:{ROBOT_PORT}")
    print("\n" + "=" * 52)
    print("  KEYBOARD CONTROLS")
    print("=" * 52)
    print("  W / ↑       Forward       1  Turn Around")
    print("  S / ↓       Backward      2  Circle")
    print("  A / ←       Turn Left     3  Dance")
    print("  D / →       Turn Right    4  Zig Zag")
    print("  SPACE       Stop          5  Scan")
    print("  + / =       Speed Up      6  Charge")
    print("  -           Slow Down     7  Sneak")
    print("                            8  Panic")
    print("=" * 52)
    print("  🎙️  Voice commands also active simultaneously")
    print("  Press Ctrl+C to quit")
    print("=" * 52 + "\n")

    # ── Start voice in background thread ──
    vt = threading.Thread(target=voice_thread, args=(stream, recognizer), daemon=True)
    vt.start()

    # ── Start keyboard listener ──
    listener = keyboard.Listener(on_press=on_press, on_release=on_release)
    listener.start()

    try:
        listener.join()  # Keep main thread alive
    except KeyboardInterrupt:
        print("\n\n🛑 Stopping robot and exiting...")
        send_command("S", "EXIT")
        stream.stop_stream()
        stream.close()
        p.terminate()
        listener.stop()
        print("✅ Done. Goodbye!")

if __name__ == "__main__":
    main()
