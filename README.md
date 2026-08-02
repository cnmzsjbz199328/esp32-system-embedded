# esp32-system-embedded

A multi-functional Cyber Desk Companion firmware for ESP32-S3 devices, integrating **AI Voice Assistant**, **Daily Utilities (News, Weather, Reminders)**, and **Interactive Science Simulations (Physics/Math) with Voice Explanations**.

Designed primarily for **Waveshare ESP32-S3-Touch-LCD-1.54** (240x240 touch display, ES8311 codec + ES7210 AEC mic array, 8MB PSRAM, 16MB Flash) and extensible to **M5Stack Cardputer**.

---

## Key Features & Modular Sub-Projects (`apps/`)

All sub-projects are **strictly isolated in independent subdirectories under `apps/`**, allowing you to add new applications effortlessly:

1. **`apps/dashboard/` (主控制台卡片)**
   - Status, clock, weather summary widget.
2. **`apps/voice_assistant/` (AI 语音助手)**
   - Real-time Audio Streaming (Opus/PCM over WebSocket) + Function Calling.
3. **`apps/reminder/` (备忘录与定时提醒)**
   - LittleFS/NVS persistence, RTC clock sync, and TTS voice alarms.
4. **`apps/science/` (科学实验室与语音讲解)**
   - `apps/science/solar_system/`: 2D line-art planetary solver (ported from `solar-system-embedded`).
   - `apps/science/fourier/`: Epicycle decomposition animation.
   - `apps/science/chaos_pendulum/`: 60 FPS Double pendulum solver.

---

## Directory Layout

```
apps/        Modular sub-projects (Each application lives in its OWN directory).
core/        Shared C++17 solvers & system utilities (Kepler, Fourier, Chaos, Timers).
data/        Static resources (CJK font subsets, planet datasets, default icons).
render/      Resolution-independent LovyanGFX renderer & Intent input abstraction.
audio/       Audio I2S pipeline (ES8311 Codec, ES7210 AEC Mic, Opus/PCM streaming).
platform/    Hardware display, touch, audio driver initialization & input mapping.
docs/        System design, architecture, hardware specs, audio-AI pipeline, and plan.
src/         Main application wiring and App Router switcher.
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

- [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md): System architecture, layer separation & `apps/` sub-project directory rules.
- [docs/PLAN.md](docs/PLAN.md): Detailed development roadmap & phase deliverables.
- [docs/HARDWARE.md](docs/HARDWARE.md): Target hardware specifications and pin mapping notes.
- [docs/AUDIO-AI-PIPELINE.md](docs/AUDIO-AI-PIPELINE.md): Voice AI, WebSocket streaming, and sync explainer design.

---

## License

MIT License.
