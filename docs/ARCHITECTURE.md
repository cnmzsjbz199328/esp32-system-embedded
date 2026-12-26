# System Architecture: `esp32-system-embedded`

Four core system layers with strict single-direction dependency flow, and a **Modular Sub-App Architecture (`apps/`)** where **every sub-project is isolated in its own independent directory**.

```
                  ┌──────────┐
                  │ main.cpp │  (System Router & App Switcher)
                  └────┬─────┘
                       │
             ┌─────────┴─────────┐
             ▼                   ▼
    ┌─────────────────┐    ┌──────────┐
    │  apps/<target>/ │    │ platform │
    └────────┬────────┘    └────┬─────┘
             │                  │
    ┌────────┴────────┐         │
    ▼                 ▼         │
┌────────┐       ┌────────┐     │
│ render │       │ audio  │     │
└───┬────┘       └───┬────┘     │
    │                │          │
    └────────┬───────┴──────────┘
             ▼
        ┌────────┐
        │  core  │
        └────────┘
```

---

## 1. Modular Sub-Project Directory Pattern (`apps/`)

To support adding new sub-projects in the future without cluttering or breaking existing features, **each sub-app MUST reside in its own isolated subdirectory under `apps/`**.

### Directory Structure:
```
apps/
├── app_router.h                # Central router — polymorphic IApp* dispatch
├── iapp.h                      # IApp interface (onEnter/onUpdate/onRender/onIntent/onExit)
├── dashboard/                  # 1. 主控制台卡片 (时间、天气、概览)
│   ├── app_dashboard.h
│   └── app_dashboard.cpp
├── voice_assistant/            # 2. AI 语音助手与网络对话模块
│   ├── app_voice_assistant.h
│   └── app_voice_assistant.cpp
├── reminder/                   # 3. 备忘录与到期闹钟管理
│   ├── app_reminder.h
│   └── app_reminder.cpp
└── science/                    # 4. 科学实验室 (三种模式在同一 app 中切换)
    ├── app_science.h           #    ScienceMode: SOLAR_SYSTEM | FOURIER_EPICYCLE | DOUBLE_PENDULUM
    ├── app_science.cpp
    └── solar_system/
        └── app_solar.h         # (Reserved for future solar-specific expansion)
```

### Sub-Project Isolation Rules:
1. **Self-Contained Logic**: A sub-project under `apps/<sub_app>/` contains its own logic state, solver, and custom UI views.
2. **Standard Lifecycle Interface**: Every sub-project implements a unified lifecycle struct/interface:
   ```cpp
   class IApp {
   public:
       virtual void onEnter() = 0;
       virtual void onUpdate(float deltaTime) = 0;
       virtual void onRender(IGraphics& gfx, const Viewport& vp) = 0;
       virtual void onIntent(const InputEvent& event) = 0;
       virtual void onExit() = 0;
   };
   ```
3. **Pluggable Registration**: Adding a new sub-project is as simple as creating a new folder in `apps/<new_app>/` and registering it in `main.cpp` or the App Router.

---

## 2. Layer Responsibilities

### `core/` (Common Math & System Utils)
- Shared pure C++17 math, constants, timer queues, and HTTP/JSON data parsers. No hardware headers.

### `render/` (Common Graphics Engine)
- Viewport scaling `u = min(w, h) / GRID_DIVISIONS`, font manager, abstract `Intent` input events.

### `audio/` (Audio Pipeline)
- ES8311 Codec & ES7210 AEC mic drivers, I2S ring buffers, Opus/PCM streaming client.

### `platform/` (Hardware Adaptation)
- `platform/native/`: Host desktop simulator (PPM/Window).
- `platform/waveshare/`: Waveshare 1.54" ST7789 display + CST816 touch drivers.
- `platform/cardputer/`: M5Cardputer display & 56-key matrix driver.

---

## 3. Memory & Performance Allocation

| Memory Region | Allocation / Use Case |
| --- | --- |
| **Internal SRAM (512KB)** | 240x240 RGB565 Framebuffer (112.5 KB / 225 KB), Stack, Frame Loop. |
| **External PSRAM (8MB)** | Audio Streaming Ring Buffers, CJK Font Cache, Active Sub-App State Memory. |
| **External Flash (16MB)** | Program Binary (~4MB), LittleFS (~10MB for sub-app data, reminders, WAV files). |
