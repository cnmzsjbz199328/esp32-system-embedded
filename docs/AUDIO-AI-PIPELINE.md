# Audio AI Pipeline & Science Explainer Sync Design

## 1. Daily Voice Assistant & Function Calling

```
[User Speaks] 
      │
      ▼ (ES7210 AEC Mic)
[ESP32 Opus Encoder] 
      │
      ▼ (WebSocket Stream)
[Cloud Voice LLM / ESP-Xiaozhi] 
      │
      ├──> Function Calling: get_weather() ──> [Weather API] ──┐
      ├──> Function Calling: add_reminder() ──> [ESP32 Local] ──┼──> [LLM Response Text]
      └──> General Query ──────────────────────────────────────┘          │
                                                                         ▼
                                                                [TTS Audio Generator]
                                                                         │
                                                                         ▼ (WebSocket Audio Stream)
                                                                [ES8311 Speaker Output]
```

### Protocol Flow:
1. **Wake-up**: Single-tap touch on CST816 screen or local Espressif WakeNet keyword ("Hi ESP").
2. **Audio Upload**: ES7210 records 16kHz PCM -> Opus compressed -> streamed via WebSocket.
3. **Response & Execution**:
   - For **Weather / News**: Response payload contains text summary and JSON card for rendering.
   - For **Reminder / Alarm**: Response returns `{ "action": "set_reminder", "timestamp": 1785648000, "text": "Meeting" }`. ESP32 writes this to `LittleFS` / `NVS` and sets `esp_timer`.

---

## 2. Science Simulation & Voice Explainer Synchronization

To achieve a "讲解+演示" (Talk & Show) experience:

### Sync Architecture:
- **Audio Stream**: TTS audio stream delivered over WebSocket.
- **Timeline Queue**: JSON payload containing synchronized visual cues:
  ```json
  {
    "topic": "double_pendulum",
    "timeline": [
      { "time_ms": 0, "action": "init_pendulum", "angle1": 1.57, "angle2": 0.0 },
      { "time_ms": 3200, "action": "highlight_chaos_divergence" },
      { "time_ms": 8500, "action": "show_energy_conservation_plot" }
    ]
  }
  ```
- **Execution**: The ESP32 `explainer_sync.h` engine matches the audio playback timestamp with the timeline queue, updating physics simulation state and parameters dynamically at 60 FPS.
