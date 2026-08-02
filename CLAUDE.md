# Project Guidelines for esp32-system-embedded

## Architecture & Directory Principles
1. **Modular Sub-App Isolation (`apps/`)**:
   - Every sub-application/sub-project MUST be placed in its own independent directory under `apps/` (e.g. `apps/dashboard/`, `apps/voice_assistant/`, `apps/science/solar_system/`).
   - Every sub-app implements a standardized lifecycle (`onEnter`, `onUpdate`, `onRender`, `onIntent`, `onExit`).
2. **Layer Separation**:
   - `core/`: Pure C++17 logic (solvers, math, state, timers). ZERO hardware/Arduino dependencies.
   - `render/`: Board-agnostic graphics drawing through `Viewport` base unit `u` and `Intent` input events.
   - `audio/`: I2S driver interface, Opus/PCM streaming, ES8311 Codec / ES7210 AEC mic controllers.
   - `platform/`: Target-specific initialization (`native`, `waveshare`, `cardputer`).
3. **Memory Constraints**:
   - Framebuffers inside SRAM. PSRAM reserved for audio stream buffering and font caches.
   - Zero dynamic memory allocations (`new`/`malloc`) inside the main 60 FPS rendering loop.
4. **Desktop First**:
   - Always verify logic, math, and rendering on `env:native` before flashing to real hardware.

## Build & Test Commands
```bash
pio run -e native         # Build desktop simulator
pio test -e native        # Run host unit tests
pio run -e waveshare      # Build Waveshare ESP32-S3 firmware
pio run -e cardputer      # Build Cardputer firmware
```

## Commit Guidelines
- Commit after completing each milestone phase specified in `docs/PLAN.md`.
- Keep commit messages descriptive, e.g., `feat(apps/science): implement Fourier epicycle physics solver`.
