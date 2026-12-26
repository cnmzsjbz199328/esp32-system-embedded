# Implementation Plan: Web Radio & BBC News App (`apps/radio/`)

## 1. Overview & Objectives
Integrate a dedicated **Cyber Radio & News Player** application into `esp32-system-embedded` for ESP32-S3 (Waveshare 1.54" Touch LCD & M5Stack Cardputer).

The app supports:
1. **BBC World Service Live Stream** (24/7 continuous news radio).
2. **BBC Global News Podcast / NPR News Flash** (Hourly 5-minute news updates).
3. **Curated Internet Radios** (Radio Paradise, FIP France, Chillhop).
4. **Resolution-independent 240x240 LCD UI** with audio visualizer spectrum animation, playback state indicators, station switching touch controls, and zero dynamic heap allocation during runtime.

---

## 2. Architectural Blueprint

```
apps/radio/
├── app_radio.h        # RadioApp header implementing apps::IApp interface
└── app_radio.cpp      # Radio UI rendering (Viewport::u), intent mapping & state handlers

core/
└── radio_preset.h     # Radio preset definitions, playback states, audio spectrum math

test/
└── test_main.cpp      # Unit tests for radio presets, state machine, and zero-allocation assertions
```

---

## 3. Detailed Component Specification

### A. `core/radio_preset.h`
- **Data Structures**:
  - `RadioPreset`: `id`, `name`, `category` (LIVE_NEWS, PODCAST, MUSIC), `url`, `bitrateKbps`, `description`.
  - `PlaybackState`: `STOPPED`, `CONNECTING`, `PLAYING`, `PAUSED`, `ERROR`.
  - `RadioState`: active preset index, playback status, volume level (0-100), audio spectrum heights (8-band bar array).
- **Functions**:
  - `getPresetCount()`, `getPreset(index)`
  - `nextPreset()`, `prevPreset()`
  - `updateSpectrumAnimation(deltaTime)` - deterministic zero-heap 60FPS visualizer calculation.

### B. `apps/radio/app_radio.h` & `app_radio.cpp`
- **UI Components**:
  - Top Bar: Signal strength badge, "CYBER RADIO" title, status LED (Green for Playing, Yellow for Connecting).
  - Main Card: Active Station logo/badge, Station name (e.g. "BBC World Service"), Category badge ("LIVE 24/7" / "NEWS RSS").
  - Visualizer: 8-band jumping spectrum bar chart with gradient colors (Cyan -> Amber -> Magenta).
  - Control Bar: Touch targets for `[PREV] [PLAY/PAUSE] [NEXT] [VOL]`.
- **Intent Mapping**:
  - `IntentType::SELECT` / `TAP` on controls -> Switch station / Toggle Playback.
  - `SWIPE_LEFT` / `SWIPE_RIGHT` -> Next / Prev station.

### C. `apps/app_router.h` Integration
- Add `AppID::RADIO` to enum.
- Instantiate `RadioApp m_radioApp`.
- Register in `switchApp()`.

---

## 4. Verification & Testing Strategy
1. **Unit Testing (`test/test_main.cpp`)**:
   - Verify preset index wrapping logic.
   - Verify spectrum animation bounds (0.0f - 1.0f).
   - Assert **zero dynamic memory allocations** (`new`/`malloc`) inside `RadioApp::onUpdate` and `RadioApp::onRender`.
2. **Build Validation**:
   - `pio test -e native`
   - `pio run -e native`

---

## 5. Version Control & Deliverables
Commit with message: `feat(apps/radio): implement Cyber Radio & BBC News Player with zero-allocation spectrum UI`

---

## 6. Phase 2 — Actual Audio Playback (NOT YET IMPLEMENTED)

### 6.1 Current state, stated plainly
Phase 1 shipped a **player shell with no audio**. Specifically:

- There is **no `audio/` directory**, despite `-Iaudio` in `platformio.ini` and the
  layer being described in `CLAUDE.md`. No I2S driver, no codec, no decoder.
- `RadioManager::update()` synthesises the 8 spectrum bands from `sinf()`. The bars
  are an animation; they are not derived from any audio signal.
- `togglePlayPause()` only mutates `m_state`. Nothing is connected to it.
- `RadioPreset::url` is defined but **read by no code**.

So "playback doesn't work" is not a bug to fix — the feature was never built.

### 6.2 Verified stream facts
`scripts/test_audio_streams.py` was run against every preset. Results:

| Preset | Endpoint kind | Result |
|---|---|---|
| BBC World Service | direct stream | **200, `audio/mpeg`, live** — endpoint is alive |
| BBC Global News | RSS feed | 200; `<enclosure>` resolves to an MP3 (`audio/mpeg`, ~5 MB) |
| NPR News Now | RSS feed | 200; `<enclosure>` resolves to an MP3 |
| NHK World English | RSS feed | 200; `<enclosure>` resolves to an MP3 |
| Radio Paradise (`mp3-128`) | direct stream | 200, `audio/mpeg`, live |
| FIP Radio France (`fip-midfi.mp3`) | direct stream | 200, `audio/mpeg`, live |

Consequences for the firmware:

1. **3 of 6 presets are RSS feeds, not audio.** Feeding `preset.url` straight to a
   decoder yields XML. The `<enclosure url=...>` must be resolved first.
2. **3 of 6 presets are HTTPS.** On ESP32 that means TLS: a root-cert bundle plus
   ~30-45 KB of session RAM, competing with the decode buffers.
3. The test ran from a desktop with certificate verification **disabled**. It proves
   the endpoints are alive and serving audio; it does **not** prove the TLS chains
   validate on-device, and it does not cover geo-restriction from other regions.

### 6.3 Blocking hardware constraint
Neither board currently has a touch driver:

- `platform/waveshare/input_waveshare.h` emits only `BUTTON_CLICK` from the BOOT pin;
  `platformio.ini` notes `INPUT_TOUCH` is deliberately absent.
- `platform/cardputer/input_cardputer.h` maps keys to intents.

Both leave `Intent::x/y` at 0, so the coordinate hit-testing in `RadioApp::handleTap`
is **simulator-only** today. `RadioApp` therefore treats `(0,0)` as "no coordinates"
and runs `contextAction()` instead. Volume control has no input to bind to on the
Waveshare board (one button) — it needs either a touch driver or a rotary encoder
before a volume UI is worth drawing.

### 6.4 Two candidate architectures

#### Option A — On-device decode
```
HTTP(S) client -> PSRAM ring buffer -> Helix MP3 decoder -> I2S -> ES8311 -> speaker
```
- **Libraries**: `ESP8266Audio` (bundles Helix; already vendored under
  `.pio/libdeps/cardputer/M5Unified/examples/.../WebRadio_with_ESP8266Audio`) or
  Espressif's `esp-adf`.
- **RAM**: Helix MP3 needs ~30 KB SRAM working set; the ring buffer wants 64-128 KB
  in PSRAM. Per `CLAUDE.md` this is exactly what PSRAM is reserved for, so it fits
  the stated memory policy.
- **CPU**: 128 kbps MP3 decode is roughly 25-40% of one ESP32-S3 core. It must run on
  a **separate FreeRTOS task pinned to the other core**, or it will destroy the 60 FPS
  render loop. This is the main integration risk.
- **Still needs**: a minimal RSS `<enclosure>` extractor on-device (streaming regex or
  a bounded substring scan — do not pull the whole feed into RAM), and TLS for the
  HTTPS presets.
- **Pros**: no server dependency, no running cost, works on any network.
- **Cons**: largest firmware effort; TLS + decode + framebuffer contention is the
  hard part; per-station format quirks land on the device.

#### Option B — Cloudflare Worker transcode proxy
```
device -> GET worker/stream?id=bbc_world_live -> worker resolves RSS + fetches origin
       -> normalises to one fixed format -> plain HTTP chunked -> device -> I2S
```
- The `server/` Worker already exists and is deployed, so the deployment path is free.
- The Worker absorbs every messy part: RSS `<enclosure>` resolution, TLS to the origin,
  redirects, geo-routing, and format normalisation to a single codec/bitrate.
- The device then only speaks **plain HTTP to one known host** — no cert bundle, no
  per-station special-casing.
- **Cons**: Workers cannot transcode audio (no ffmpeg/WASM audio pipeline within CPU
  limits) — it can *proxy and remux* but not re-encode. So the device still needs an
  MP3 decoder. Also adds a bandwidth cost and a hard dependency: the radio dies if the
  Worker is down or over quota.

### 6.4b Second blocking constraint: there is no network layer on the device
Grepping the firmware for `WiFi`, `HTTPClient` or `WebSocket` returns nothing outside
a WiFi *icon* drawn on the dashboard. The Cloudflare Worker is currently reached only
by the browser simulator. So "device fetches a stream" is not a small addition to an
existing client — the client does not exist yet. Phase 2 needs, in order:

1. WiFi provisioning + connection management (credentials, reconnect, status for the
   dashboard icon that already pretends to show it).
2. An HTTP streaming client that can hold a socket open for hours.
3. I2S output + ES8311 init (blocked on the pinout, see 6.3).
4. The Helix decoder task.

### 6.5 Recommendation
**A hybrid, in this order:**

1. **Worker resolves, device decodes.** Add a `GET /api/radio/resolve?id=<preset_id>`
   endpoint to the existing Worker that returns the *final* playable HTTP MP3 URL for a
   preset (resolving RSS enclosures and redirects server-side). This kills problems 1
   and 2 above for ~40 lines of JS and needs no audio processing in the Worker.
2. **Device plays plain HTTP MP3** via Helix on a dedicated core-1 task, feeding a
   PSRAM ring buffer. No TLS needed on-device.
3. **Wire the real state machine**: `CONNECTING` while the socket opens, `ERROR_STATE`
   on failure with a retry/backoff — both enum values already exist and are currently
   unreachable.
4. **Replace the fake spectrum last.** Once PCM is flowing, run a small (64-point)
   FFT over the decoded buffer and feed the real 8 bands into `RadioManager`. The UI
   already reads `getSpectrumBand()`, so this is a data-source swap with no UI change.

Rationale: the Worker is already deployed and removes the two constraints that would
otherwise dominate the firmware effort, while decoding stays on-device so playback does
not depend on Worker bandwidth per listening-hour.

### 6.6 Phase 2 status

**Done and verified (host-side):**

| Piece | Where | Verification |
|---|---|---|
| Worker preset resolver | `GET /api/radio/resolve?id=` | `scripts/test-radio-resolve.mjs`, 29 checks incl. a live pass |
| Worker TLS/stream proxy | `GET /api/radio/stream?id=` | same suite; only NPR + NHK need it |
| SPSC byte ring buffer | `audio/stream_buffer.h` | wraparound, overrun/underrun, peek/discard |
| Real 8-band analyser | `audio/spectrum_analyzer.h` | Goertzel; a tone lights its own band, output stays 0..1 |
| Playback state machine | `core/radio_preset.h` | connect/ready/error, timeout, capped backoff |
| State-aware UI | `apps/radio/`, `simulator/` | CONNECTING / ON AIR / PAUSED / error all render |

Resolver output as measured: BBC World Service, Radio Paradise and FIP resolve to a
**direct** plain-HTTP origin (no Worker bandwidth for the always-on case); the three
podcasts go through the **proxy**, because their signed CDN URLs are HTTPS and, in the
BBC's case, over 2700 characters.

**Network layer — done (resolves 6.4b):**

| Piece | Where | Notes |
|---|---|---|
| Link state + capped backoff | `core/network_state.h`, `core/retry_policy.h` | Host-tested; `RetryPolicy` is shared with the radio |
| WiFi driver | `net/net_esp32.h` (`WiFiLink`) | Non-blocking, polled from `loop()`; credentials come from build flags |
| HTTP streaming client | `net/net_esp32.h` (`ArduinoHttpStream`) | Incremental body reads for an endless stream, plus `fetchInto` for small bodies |
| Scriptable fake | `net/net_fake.h` | Stalls, mid-stream drops, short reads — none reproducible against a real station |
| Resolve-response parser | `net/http_stream.h` | Bounded, allocation-free; refuses to truncate a URL |
| Producer pump | `audio/stream_pump.h` | Prebuffer threshold, stall timeout, honours ring-buffer backpressure |
| On-device resolve | `net/radio_task.h` | FreeRTOS task pinned to core 0, so HTTP never blocks the render loop |
| Real WiFi status in UI | `apps/dashboard/` | Replaces a boolean nothing ever set; now shows signal bars and connecting/failed |

Confirmed linked into the Waveshare image: flash went 387 KB → 511 KB when the HTTP
client became reachable, and `ArduinoHttpStream::open/read/close` are present in the ELF.

**Still not started, and why:**

- **ES8311 / I2S driver** — needs the board pinout (6.3). No pin map is in `docs/HARDWARE.md`.
- **Helix decode task** — nowhere to send its output until the I2S driver exists.
- `SpectrumAnalyzer` is written and tested but **not yet wired into `RadioManager`**,
  which still synthesises its bars. The swap is deliberately left until real PCM exists,
  so the UI does not depend on a code path that cannot run.

Because of this the device resolves a station successfully and then reports
`RadioError::NO_DECODER` ("NO DECODER" on screen) rather than claiming to play. That
string is the marker for the remaining work: deleting it is the last step of Phase 2.

### 6.6b 本地开发:让电台在浏览器里真的响

模拟器现在**真的播放音频**,频谱也是真实的 Web Audio 分析结果,不再是 `sinf()` 动画。
浏览器自带 MP3 解码器和音频输出,所以这条链路不需要等硬件。

```bash
# 1. 起本地 Worker
cd server && npx wrangler dev --port 8799

# 2. 打开模拟器,用 ?api= 指向本地后端
#    simulator/index.html?api=http://127.0.0.1:8799
#    不带 ?api= 时走已部署的 Worker

# 3. 端到端冒烟测试(需要 npm i -D playwright)
node scripts/test-radio-playback.mjs
```

冒烟测试读的是 `<audio>` 的 `currentTime` 和分析器输出,而不是截图——
**一个画面正确但在播静音的前端仍然会失败**。

已验证:三个电台(直连的 BBC / Radio Paradise,经代理的 NPR)全部真实播放,
播放时钟推进,频谱八个频段都有能量,播客能带出当期节目标题。

两个在这一步暴露出来的真实缺陷:

1. `/api/radio/stream` 缺 `Access-Control-Allow-Origin`。音频**能播但分析不了**——
   `createMediaElementSource` 对无 CORS 的跨域流只会给出静音,频谱会全零。
2. 更隐蔽的一个:代理返回 **206 Partial Content 却没有 `Content-Range`**。
   媒体元素总是以 `Range: bytes=0-` 打开,而缺 `Content-Range` 的 206 是非法响应,
   浏览器直接拒绝(`NotSupportedError`)。**curl 不会报错**,所以只有真拿浏览器
   播一次才会发现。

### 6.7 Phase 2 acceptance criteria
- `pio test -e native` still green, including the zero-allocation render-loop budget
  (the audio task must not allocate per-frame either).
- Audio survives 30 minutes of continuous playback with no buffer underrun.
- Frame rate stays at 60 FPS with decode running — assert in a bench build.
- Switching stations mid-playback tears down the old stream and does not leak.
- The three RSS presets play without any RSS-specific code on the device.
