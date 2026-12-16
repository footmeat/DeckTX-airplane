#!/usr/bin/env python3
"""Makes the spoken alerts embedded in DeckTX (src/audio/voice_clips.cpp and .h).

The voice is Kokoro-82M (Apache License 2.0), run offline with kokoro-onnx:

    pip install kokoro-onnx soundfile
    # kokoro-v1.0.int8.onnx and voices-v1.0.bin from https://github.com/thewh1teagle/kokoro-onnx/releases
    tools/make_voice_clips.py --model kokoro-v1.0.int8.onnx --voices voices-v1.0.bin --out src/audio

Each clip is trimmed, normalised and stored as 22,050 Hz mono IMA ADPCM (4 bits a sample) in base64. To add a phrase, add it to PHRASES and
run this again; the C++ name is Voice::<Name>.
"""
import argparse, base64, os
import numpy as np

# IMA ADPCM: 4 bits a sample, so the clips take an eighth of the space as base64 text.
STEPS = [7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107,
         118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963,
         1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894,
         6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767]
INDEX_CHANGE = [-1, -1, -1, -1, 2, 4, 6, 8]

def adpcm_step(predictor, index, code):
    step = STEPS[index]
    diff = step >> 3
    if code & 4: diff += step
    if code & 2: diff += step >> 1
    if code & 1: diff += step >> 2
    predictor = predictor - diff if code & 8 else predictor + diff
    predictor = max(-32768, min(32767, predictor))
    index = max(0, min(88, index + INDEX_CHANGE[code & 7]))
    return predictor, index

def adpcm_encode(pcm):
    predictor, index, nibbles = 0, 0, []
    for sample in pcm:
        step, diff, code = STEPS[index], int(sample) - predictor, 0
        if diff < 0: code, diff = 8, -diff
        if diff >= step: code |= 4; diff -= step
        if diff >= step >> 1: code |= 2; diff -= step >> 1
        if diff >= step >> 2: code |= 1
        predictor, index = adpcm_step(predictor, index, code)
        nibbles.append(code)
    if len(nibbles) % 2: nibbles.append(0)
    return bytes(nibbles[i] | (nibbles[i + 1] << 4) for i in range(0, len(nibbles), 2))

def adpcm_decode(data, count):
    predictor, index, out = 0, 0, []
    for byte in data:
        for code in (byte & 15, byte >> 4):
            if len(out) == count: break
            predictor, index = adpcm_step(predictor, index, code)
            out.append(predictor)
    return np.array(out, dtype=np.int16)

DECODER = """int Base64Value(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    return c == '+' ? 62 : c == '/' ? 63 : -1;
}

std::vector<int16_t> Decode(const Clip& clip) {
    constexpr std::array<int, 89> Steps{""" + ", ".join(str(x) for x in STEPS) + """};
    constexpr std::array<int, 8> IndexChange{-1, -1, -1, -1, 2, 4, 6, 8};
    std::vector<int16_t> samples;
    samples.reserve(static_cast<size_t>(clip.samples));
    int predictor{}, index{}, bits{}, buffer{};
    auto decodeNibble{[&](int code) {
        const int step{Steps[static_cast<size_t>(index)]};
        int diff{step >> 3};
        if (code & 4) diff += step;
        if (code & 2) diff += step >> 1;
        if (code & 1) diff += step >> 2;
        predictor = std::clamp(code & 8 ? predictor - diff : predictor + diff, -32768, 32767);
        index = std::clamp(index + IndexChange[static_cast<size_t>(code & 7)], 0, 88);
        if (static_cast<int>(samples.size()) < clip.samples)
            samples.push_back(static_cast<int16_t>(predictor));
    }};
    for (char c : clip.adpcm) {
        const int value{Base64Value(c)};
        if (value < 0)
            continue; // Padding.
        buffer = (buffer << 6) | value;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            const int byte{(buffer >> bits) & 0xFF};
            decodeNibble(byte & 15);
            decodeNibble(byte >> 4);
        }
    }
    return samples;
}

std::vector<std::vector<int16_t>> DecodeAll() {
    std::vector<std::vector<int16_t>> all;
    for (const Clip& clip : Clips)
        all.push_back(Decode(clip));
    return all;
}

"""

NUMBERS = ["One", "Two", "Three", "Four", "Five", "Six", "Seven", "Eight", "Nine", "Ten", "Eleven", "Twelve", "Thirteen",
           "Fourteen", "Fifteen", "Sixteen", "Seventeen", "Eighteen", "Nineteen", "Twenty"]
PHRASES = [
    ("Armed", "Armed."),
    ("Disarmed", "Disarmed."),
    ("LowRates", "Low rates."),
    ("HighRates", "High rates."),
    ("BatteryLow", "Battery low."),
    ("BatteryCritical", "Battery critical. Land now."),
    ("Cells1", "One cell battery."),
    ("Cells2", "Two cell battery."),
    ("Cells3", "Three cell battery."),
    ("Cells4", "Four cell battery."),
    ("Cells5", "Five cell battery."),
    ("Cells6", "Six cell battery."),
    ("SignalWeak", "Signal weak."),
    ("SignalLost", "Signal lost."),
    ("SignalBack", "Signal restored."),
    ("VideoLost", "Video lost."),
    ("VideoBack", "Video back."),
    ("ControllerLost", "Controller disconnected."),
    ("ControllerBack", "Controller connected."),
    ("TransmitterLost", "Transmitter disconnected."),
    ("CountThree", "Three."),
    ("CountTwo", "Two."),
    ("CountOne", "One."),
    ("Launch", "Launch!"),
    ("LaunchCancelled", "Launch cancelled."),
    ("YourThrottle", "Your throttle."),
    ("ArmFirst", "Arm first."),
    ("ChecklistFirst", "Checklist first."),
    ("ChecklistDone", "Checklist complete."),
    ("Recording", "Recording."),
    ("RecordingStopped", "Recording stopped."),
    ("RecordingFailed", "Recording failed."),
    ("OneMinuteLeft", "One minute left."),
    ("TimeToLand", "Time to land."),
    ("DeckBatteryLow", "Deck battery low."),
    ("DeckBatteryCritical", "Deck battery critical. Land the plane."),
    ("ComputerBatteryLow", "Computer battery low."),
    ("ComputerBatteryCritical", "Computer battery critical. Land the plane."),
    ("TakeThrottle", "Take the throttle."),
    ("FailsafeTest", "Failsafe test. Signal off."),
    ("PauseDisarmed", "Disarmed after a pause."),
] + [(f"Minutes{i + 1}", f"{name} minute{'s' if i else ''}.") for i, name in enumerate(NUMBERS)]

RATE = 22050

def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--model", required=True)
    parser.add_argument("--voices", required=True)
    parser.add_argument("--voice", default="af_heart")
    parser.add_argument("--speed", type=float, default=1.1)
    parser.add_argument("--out", required=True)
    parser.add_argument("--wav", help="Also write each clip as a WAV file into this folder, to listen to them")
    args = parser.parse_args()
    from kokoro_onnx import Kokoro
    kokoro = Kokoro(args.model, args.voices)

    clips = []
    for name, text in PHRASES:
        samples, rate = kokoro.create(text, voice=args.voice, speed=args.speed, lang="en-us")
        samples = np.asarray(samples, dtype=np.float64)
        # Trim the quiet start and end, keeping a few milliseconds so words aren't clipped.
        loud = np.nonzero(np.abs(samples) > 0.01)[0]
        if len(loud):
            pad = int(rate * 0.02)
            samples = samples[max(loud[0] - pad, 0):min(loud[-1] + pad, len(samples))]
        # Resample to 22,050 Hz by linear interpolation (the voice has little above 10 kHz).
        count = int(round(len(samples) * RATE / rate))
        samples = np.interp(np.arange(count) * rate / RATE, np.arange(len(samples)), samples)
        samples *= 0.89 / max(np.max(np.abs(samples)), 1e-6)  # Peak at -1 dB.
        fade = min(int(RATE * 0.01), len(samples) // 2)
        samples[:fade] *= np.linspace(0, 1, fade)
        samples[len(samples) - fade:] *= np.linspace(1, 0, fade)
        pcm = np.clip(np.round(samples * 32767), -32768, 32767).astype(np.int16)
        clips.append((name, text, pcm))
        print(f"{name:18} {len(pcm) / RATE:5.2f} s  {text}")
        if args.wav:  # As DeckTX will play them, after ADPCM.
            import soundfile
            os.makedirs(args.wav, exist_ok=True)
            soundfile.write(os.path.join(args.wav, f"{name}.wav"), adpcm_decode(adpcm_encode(pcm), len(pcm)), RATE)

    with open(os.path.join(args.out, "voice_clips.h"), "w", newline="\n") as f:
        f.write("/* Spoken alerts, generated by tools/make_voice_clips.py with the Kokoro-82M voice (Apache License 2.0). */\n")
        f.write("#pragma once\n\n#include <cstdint>\n#include <span>\n\nnamespace audio {\n\n")
        f.write(f"inline constexpr int VoiceSampleRate{{{RATE}}};\n\n")
        f.write("enum class Voice : int {\n")
        for name, text, _ in clips:
            f.write(f"    {name}, //!< \"{text}\"\n")
        f.write("    Count,\n};\n\n")
        f.write("/**\n * @return A clip's samples: mono, 16-bit, at VoiceSampleRate. The clips are unpacked the first time this is\n * called; it's safe from any thread.\n */\n")
        f.write("std::span<const int16_t> VoiceSamples(Voice voice);\n\n")
        f.write("/**\n * @return The spoken words of a clip, for logs and tests.\n */\n")
        f.write("const char* VoiceText(Voice voice);\n\n} // namespace audio\n")
    with open(os.path.join(args.out, "voice_clips.cpp"), "w", newline="\n") as f:
        f.write("/* Spoken alerts, generated by tools/make_voice_clips.py with the Kokoro-82M voice (Apache License 2.0).\n")
        f.write(" * Each clip is IMA ADPCM (4 bits a sample, low nibble first), written in base64. */\n")
        f.write("#include \"voice_clips.h\"\n\n#include <algorithm>\n#include <array>\n#include <string_view>\n#include <vector>\n\nnamespace audio {\nnamespace {\n\n")
        f.write("struct Clip {\n    const char* text;\n    int samples;\n    std::string_view adpcm; //!< Base64.\n};\n\n")
        f.write("const std::array<Clip, static_cast<size_t>(Voice::Count)> Clips{{\n")
        for name, text, pcm in clips:
            data = base64.b64encode(adpcm_encode(pcm)).decode()
            f.write(f"    {{\"{text}\", {len(pcm)},\n")
            for i in range(0, len(data), 116):
                f.write(f"        \"{data[i:i + 116]}\"\n")
            f.write("    },\n")
        f.write("}};\n\n")
        f.write(DECODER)
        f.write("} // namespace\n\n")
        f.write("std::span<const int16_t> VoiceSamples(Voice voice) {\n    static const std::vector<std::vector<int16_t>> decoded{DecodeAll()};\n    return decoded[static_cast<size_t>(voice)];\n}\n\n")
        f.write("const char* VoiceText(Voice voice) {\n    return Clips[static_cast<size_t>(voice)].text;\n}\n\n} // namespace audio\n")
    total = sum(len(pcm) for _, _, pcm in clips)
    print(f"{len(clips)} clips, {total / RATE:.1f} s, {total * 2 / 1e6:.2f} MB")

main()
