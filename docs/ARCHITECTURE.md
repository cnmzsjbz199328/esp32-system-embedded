# System Architecture: `esp32-system-embedded`

Four core layers, strict single-direction dependency flow.

```
                  ┌──────────┐
                  │ main.cpp │  (Wiring & Mode State Machine)
                  └────┬─────┘
       ┌───────────────┼───────────────┬───────────────┐
       ▼               ▼               ▼               ▼
 ┌──────────┐    ┌──────────┐    ┌──────────┐    ┌──────────┐
 │  render  │    │  audio   │    │   core   │    │ platform │
 └─────┬────┘    └─────┬────┘    └──────────┘    └─────┬────┘
       │               │              ▲                │
       └───────────────┴──────────────┴────────────────┘
             render/ and audio/ may consume core/;
             render/ never talks to platform/ or audio/ directly.
```

---

## Layer Responsibilities

### 1. `core/` (Pure C++17 Logic & Physics Engine)
- **Zero Hardware Headers**: Compiles on host with `g++ -std=c++17`.
- **Physics Solvers**:
  - `kepler.h`: Newton-Raphson Kepler orbital solver ($E_0 = M + e \sin M$).
  - `fourier.h`: Discrete Fourier Transform (DFT) & Epicycle calculation.
  - `chaos.h`: Double Pendulum RK4 (Runge-Kutta 4th Order) differential equation solver.
- **State & Reminders**:
  - `reminder.h`: Data structures and timestamp matchers for alarm triggers.
  - `clock.h`: Virtual simulation clock & SNTP epoch offset sync.

### 2. `render/` (Resolution-Independent UI & Layout)
- **Viewport System**:
  - All UI elements scaled dynamically using `u = min(w, h) / GRID_DIVISIONS`.
- **Abstract Intent Inputs**:
  - `Intent` enum (`Pan`, `Zoom`, `Select`, `VoiceWake`, `TabSwitch`, `PauseToggle`).
  - Separates physical touch/keyboard inputs from UI behavior.
- **UI Components**:
  - `Dashboard`: Clock, weather widget, news summary, next alarm countdown.
  - `ScienceCanvas`: 60 FPS line-art & vector physics renderer.

### 3. `audio/` (Audio Hardware & Voice Pipeline)
- **Codec & Mic Drivers**:
  - `es8311.h`: DAC & I2S output controller.
  - `es7210.h`: AEC Dual Microphone array driver.
- **Streaming & Voice AI**:
  - Opus/PCM WebSocket stream client.
  - Ring buffer for real-time TTS playback without buffer underrun.

### 4. `platform/` (Hardware Target Support)
- `platform/native/`: Host desktop simulator (PPM rendering / native window).
- `platform/waveshare/`: Waveshare 1.54" ST7789 display + CST816 touch + ES8311/ES7210 pins.
- `platform/cardputer/`: M5Cardputer display & 56-key matrix driver.

---

## Memory & Performance Allocation

| Memory Region | Allocation / Use Case |
| --- | --- |
| **Internal SRAM (512KB)** | 240x240 RGB565 Framebuffer (112.5 KB single / 225 KB double buffered), Stack, Execution Code. |
| **External PSRAM (8MB)** | WebSocket Audio Streaming Ring Buffers, CJK Vector Font Subset, Audio-Visual Sync Event Queue. |
| **External Flash (16MB)** | Program Binary (~4MB), LittleFS File System (~10MB for offline reminders, icons, wav ringtones). |
