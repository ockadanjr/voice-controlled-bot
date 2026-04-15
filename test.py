import pyaudio

p = pyaudio.PyAudio()

print("Available Microphones:")
print("-" * 50)

for i in range(p.get_device_count()):
    device = p.get_device_info_by_index(i)
    if device['maxInputChannels'] > 0:  # only show input devices
        print(f"Index {i}: {device['name']}")

p.terminate()
