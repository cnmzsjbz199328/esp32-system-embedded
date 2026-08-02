# Development & Implementation Plan: `esp32-system-embedded`

## 1. Project Goal
Develop a multi-functional Cyber Desk Companion on ESP32-S3 (Waveshare 1.54" Touch LCD & M5Stack Cardputer). The system seamlessly integrates **Daily AI Voice Interaction (News, Weather, Voice Reminders)** and **Interactive Science Lab Simulations (Solar System, Fourier, Chaos Physics) with Voice Explanations**.

---

## 2. Architecture & Core Constraints (Non-Negotiables)
1. **Strict Layering**:
   - `core/`: Pure C++17 (solvers, math, state, reminder logic). Host testable.
   - `render/`: Board-agnostic visual UI rendering (`Viewport::u` scaling).
   - `audio/`: Audio codec & microphone pipeline (ES8311, ES7210, Opus/PCM WebSocket stream).
   - `platform/`: Hardware-specific hardware wiring and event translation.
2. **Resource Strategy**:
   - Framebuffer in SRAM (RGB565).
   - 8MB PSRAM for audio stream buffer & CJK font cache.
   - 16MB Flash (LittleFS for reminders/storage, NVS for WiFi config).
3. **Traceable Version Control**:
   - Clean git commits corresponding to each phase deliverable.

---

## 3. Execution Phases & Milestones

### Phase 1: Environment Setup & Project Skeleton
- **Deliverables**:
  - `platformio.ini` configured for `native`, `waveshare`, and `cardputer`.
  - Directory structure: `core/`, `render/`, `audio/`, `platform/`, `data/`, `docs/`, `src/`, `test/`.
- **Verification**: Base PlatformIO build validation for `native`.
- **Git Commit**: `feat: initialize PlatformIO project skeleton and environment config`

### Phase 2: Core Solvers & Math Engine (`core/`)
- **Deliverables**:
  - `core/kepler.h`: Solar system orbit solver (ported from `solar-system-embedded`).
  - `core/fourier.h`: Epicycle Fourier series solver for 2D curve decomposition.
  - `core/chaos.h`: Double pendulum RK4 4th-order differential equation solver.
  - `core/reminder.h`: Alarm & timer manager with Unix timestamp comparison.
  - `test/`: Unit tests for Kepler, Fourier, Chaos, and Reminder logic.
- **Verification**: `pio test -e native` passes all mathematical identity and timer tests.
- **Git Commit**: `feat(core): implement physics solvers, fourier engine, chaos mechanics, and unit tests`

### Phase 3: Resolution-Independent GUI & Intent Engine (`render/`)
- **Deliverables**:
  - `render/viewport.h`: Base scaling unit `u = min(w,h) / GRID_DIVISIONS`.
  - `render/intent.h`: Abstract `Intent` (Pan, Zoom, Select, VoiceWake, TabSwitch).
  - `render/ui_dashboard.h`: Daily status, weather card, upcoming reminder widget.
  - `render/ui_science.h`: Real-time rendering for solar system, Fourier curves, and double pendulum.
- **Verification**: Render engine compiles cleanly on `native` target.
- **Git Commit**: `feat(render): implement resolution-independent UI components and intent mapper`

### Phase 4: Audio Hardware Driver & WebSocket Streaming (`audio/`)
- **Deliverables**:
  - `audio/es8311.h` & `audio/es7210.h`: I2C/I2S drivers for Waveshare Codec & AEC Mic array.
  - `audio/stream_buffer.h`: Ring-buffer for PCM/Opus audio streaming.
  - `audio/voice_assistant.h`: ESP-Xiaozhi / WebSocket client protocol implementation for LLM & TTS.
- **Verification**: Audio pipeline compiles; test tone & microphone loopback verified on hardware.
- **Git Commit**: `feat(audio): implement ES8311/ES7210 I2S audio pipeline and WebSocket stream buffer`

### Phase 5: Voice Assistant & Daily Utilities (Weather, News, Reminders)
- **Deliverables**:
  - Function calling integration for weather, news, and alarm creation.
  - LittleFS / NVS persistence for offline reminders and alarm RTC trigger.
- **Verification**: Voice command "提醒我下午3点开会" correctly parses and saves reminder to LittleFS.
- **Git Commit**: `feat(assistant): integrate voice LLM function calling and local reminder manager`

### Phase 6: Science Simulation + Audio Explainer Synchronization
- **Deliverables**:
  - `core/explainer_sync.h`: Timeline synchronization engine between TTS audio playback and physics state animation.
  - Preset science tours: Solar system overview, Fourier analysis, Chaos butterfly effect.
- **Verification**: Visual simulation updates parameters in sync with audio timeline triggers.
- **Git Commit**: `feat(science): add audio-visual synchronized science explainer tours`

### Phase 7: Hardware Integration & Desktop Simulator
- **Deliverables**:
  - `platform/native/`: PPM / Native preview application.
  - `platform/waveshare/`: CST816 touch driver & button mappings.
  - `platform/cardputer/`: M5Cardputer keyboard matrix mapping.
- **Verification**: Firmware verified on Waveshare 1.54" LCD and Cardputer.
- **Git Commit**: `feat(platform): finalize Waveshare and Cardputer target integration`
