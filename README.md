# esp32-system-embedded

A multi-functional Cyber Desk Companion firmware for ESP32-S3 devices, integrating **AI Voice Assistant**, **Daily Utilities (News, Weather, Reminders)**, and **Interactive Science Simulations (Physics/Math) with Voice Explanations**.

Designed primarily for **Waveshare ESP32-S3-Touch-LCD-1.54** (240x240 touch display, ES8311 codec + ES7210 AEC mic array, 8MB PSRAM, 16MB Flash) and extensible to **M5Stack Cardputer**.

---

## Key Features

1. **AI Voice Interaction (日用语音助手)**
   - Voice & Touch wake-up.
   - Real-time Audio Streaming (Opus/PCM over WebSocket).
   - Weather inquiries, hot news summaries, and voice memo recording.
   - Local NVS/LittleFS alarm & reminder scheduling with RTC time sync and TTS voice alarms.

2. **Interactive Science Lab & Voice Explainer (科学模拟与语音讲解)**
   - **Solar System Orbit Atlas**: 2D line-art planetary solver (ported from `solar-system-embedded`).
   - **Fourier Series Curve Drawing**: Epicycle decomposition animation.
   - **Double Pendulum Chaos**: 60 FPS Runge-Kutta 4th order physical solver.
   - **Lorenz Attractor & Harmonic Oscillators**: 3D projection on 240x240 screen.
   - **Audio-Visual Sync**: Voice narration playback aligned with simulation state changes.

3. **High-Performance Architecture (高能高效架构)**
   - Strict layer separation: `core/`, `render/`, `audio/`, `platform/`.
   - Host `native` simulator target for rapid desktop preview and unit testing without hardware flashing.

---

## Hardware Targets

| Env | Board | Display | Audio | Input | Memory |
| --- | --- | --- | --- | --- | --- |
| `native` | Host PC | PPM output / Native Window | Mock Audio | Mouse/Keyboard | Host System |
| `waveshare` | Waveshare ESP32-S3-Touch-LCD-1.54 | 1.54" 240×240 ST7789 | ES8311 Codec + ES7210 AEC Dual Mic | CST816 Touch + 2 Buttons | 16MB Flash, 8MB PSRAM |
| `cardputer` | M5Stack Cardputer | 1.14" 240×135 ST7789 | Built-in Mic & Speaker | 56-Key Physical Keyboard | 8MB Flash |

---

## Directory Layout

```
core/        Pure C++17 physics/math solvers (Kepler, Fourier, Chaos, Timers). No hardware headers.
data/        Static resources (CJK font subsets, planet datasets, default icons).
render/      Resolution-independent LovyanGFX renderer & Intent input abstraction.
audio/       Audio I2S pipeline (ES8311 Codec, ES7210 AEC Mic, Opus/PCM streaming, TTS buffer).
platform/    Hardware display, touch, audio driver initialization & input mapping.
docs/        System design, architecture, hardware specs, audio-AI pipeline, and plan.
src/         Main application wiring and state machine.
test/        Host unit tests running under native environment.
```

---

## Quick Start

### Build Desktop Simulator
```bash
pio run -e native
pio test -e native
```

### Upload to Waveshare Board
```bash
pio run -e waveshare -t upload
```

---

## Documentation

- [docs/PLAN.md](docs/PLAN.md): Detailed development roadmap & phase deliverables.
- [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md): System architecture and layer separation design.
- [docs/HARDWARE.md](docs/HARDWARE.md): Target hardware specifications and pin mapping notes.
- [docs/AUDIO-AI-PIPELINE.md](docs/AUDIO-AI-PIPELINE.md): Voice AI, WebSocket streaming, and sync explainer design.

---

## License

MIT License.
