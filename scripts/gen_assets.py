#!/usr/bin/env python3
"""Regenerate the small committed UI assets (alert sounds and app icon).

The generated files are committed so a normal build does not need Python or
Pillow. Run this script only when the assets need to change:

    python scripts/gen_assets.py

Alert sounds are 16-bit mono PCM WAV files (44.1 kHz). The icon is drawn at
256x256 with Pillow and written as PNG and multi-size ICO.
"""

from __future__ import annotations

import math
import struct
import wave
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SOUNDS = ROOT / "assets" / "sounds"
ICONS = ROOT / "assets" / "icons"
RATE = 44100


def write_wav(path: Path, samples: list[float]) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    with wave.open(str(path), "wb") as wav:
        wav.setnchannels(1)
        wav.setsampwidth(2)
        wav.setframerate(RATE)
        frames = bytearray()
        for value in samples:
            clamped = max(-1.0, min(1.0, value))
            frames += struct.pack("<h", int(round(clamped * 32767)))
        wav.writeframes(bytes(frames))


def envelope(t: float, duration: float, attack: float = 0.008) -> float:
    if t < 0 or t > duration:
        return 0.0
    a = min(1.0, t / attack) if attack > 0 else 1.0
    release = max(0.0, 1.0 - t / duration)
    return a * (release ** 2.2)


def tone(freq: float, duration: float, start: float = 0.0, gain: float = 0.35,
         overtone: float = 0.0) -> list[float]:
    total = int(round((start + duration) * RATE))
    out = [0.0] * total
    start_index = int(round(start * RATE))
    length = int(round(duration * RATE))
    for i in range(length):
        t = i / RATE
        env = envelope(t, duration)
        phase = 2.0 * math.pi * freq * t
        value = math.sin(phase) + overtone * math.sin(2.0 * phase)
        out[start_index + i] += gain * env * value
    return out


def mix(length_s: float, parts: list[list[float]]) -> list[float]:
    total = int(round(length_s * RATE))
    out = [0.0] * total
    for part in parts:
        for i, value in enumerate(part[:total]):
            out[i] += value
    # Short fade-out at the end so the file never clicks.
    fade = min(total, int(0.015 * RATE))
    for i in range(fade):
        out[total - 1 - i] *= i / fade
    return out


def make_sounds() -> None:
    chime = mix(0.62, [
        tone(1046.50, 0.42, 0.00, 0.30, 0.12),
        tone(1318.51, 0.46, 0.13, 0.28, 0.10),
        tone(1567.98, 0.36, 0.26, 0.20, 0.08),
    ])
    write_wav(SOUNDS / "chime.wav", chime)

    pop = mix(0.16, [
        tone(720.0, 0.11, 0.0, 0.46, 0.25),
        tone(1080.0, 0.05, 0.0, 0.22, 0.0),
    ])
    write_wav(SOUNDS / "pop.wav", pop)

    coin = mix(0.38, [
        tone(987.77, 0.16, 0.00, 0.30, 0.18),
        tone(1318.51, 0.30, 0.09, 0.34, 0.14),
    ])
    write_wav(SOUNDS / "coin.wav", coin)


def make_icon() -> None:
    try:
        from PIL import Image, ImageDraw
    except ImportError:
        print("Pillow is not installed; keeping existing icon files.")
        return

    size = 1024
    img = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    draw = ImageDraw.Draw(img)
    draw.rounded_rectangle((32, 32, size - 32, size - 32), radius=220, fill=(15, 17, 23, 255),
                           outline=(46, 54, 70, 255), width=18)

    # Dock bars: five rounded vertical bars, the middle one tallest.
    heights = [300, 450, 600, 450, 300]
    colors = [(37, 244, 238), (62, 226, 235), (255, 255, 255), (255, 93, 143), (254, 44, 85)]
    bar_w = 86
    gap = 48
    total_w = len(heights) * bar_w + (len(heights) - 1) * gap
    x = (size - total_w) // 2
    center_y = 540
    for h, color in zip(heights, colors):
        draw.rounded_rectangle((x, center_y - h // 2, x + bar_w, center_y + h // 2), radius=43,
                               fill=(*color, 255))
        x += bar_w + gap

    # Small live-status dot in the upper-right.
    draw.ellipse((735, 190, 825, 280), fill=(61, 220, 151, 255), outline=(15, 17, 23, 255), width=16)

    ICONS.mkdir(parents=True, exist_ok=True)
    png = img.resize((256, 256), Image.Resampling.LANCZOS)
    png.save(ICONS / "tiktok-live-dock.png")
    png.save(ICONS / "tiktok-live-dock.ico", format="ICO",
              sizes=[(16, 16), (24, 24), (32, 32), (48, 48), (64, 64), (128, 128), (256, 256)])


def main() -> None:
    make_sounds()
    make_icon()
    print("Assets generated in", ROOT / "assets")


if __name__ == "__main__":
    main()
