# 下一阶段开发文档：让"看起来能用"的功能真的能用

> 版本：2026-08-05
> 目标读者：接手实施的工程师
> 目标硬件：`env:lcd085`（Waveshare ESP32-S3-LCD-0.85，GC9107 128x128 / ES8311 / ES7210 / SD_MMC）
> 前置阅读：`CLAUDE.md`、`docs/ARCHITECTURE.md`、`docs/PLAN_RADIO.md`（电台是本项目"网络任务 + 主循环桥接"的范式，本文多次引用它）

---

## 0. 这份文档解决什么问题

最近两个提交把**网络电台**和**科学实验室**打通到了真机可用。但 `simulator/index.html` 里列出的六个应用中，其余四个在真机上的状态是：

| 应用 | 模拟器 | 真机 | 真实症状 |
|---|---|---|---|
| 🖥️ 桌面控制台 | 可用 | **部分假数据** | 时钟不准；天气永远 `SYNCING...`；CPU/内存/电量是正弦波和常量 |
| 🌌 科学实验室 | 可用 | 可用 | — |
| 📅 备忘提醒 | 可用（语音增删） | **硬编码** | 三条写死的条目，不能增删、不落盘、到点不响 |
| 🎙️ AI 语音助手 | 可用（浏览器 ASR/TTS） | **纯动画** | 按键只是循环切换四个状态，没有录音、没有识别、没有播报 |
| 📻 网络电台 | 可用 | 可用 | — |
| 🎵 音乐播放器 | 可用 | **无后端桥接** | UI 状态机完整，但 `src/main.cpp` 里没有任何一行代码驱动它 |

**核心判断：这四项不是 bug，是"缺整层"。** 每一项都缺同一类东西——把 `core/`+`apps/` 里已经写好的纯逻辑，接到真实的时间源、网络源和音频出口上。模拟器之所以能跑，是因为浏览器白送了 NTP 时钟、Web Speech 识别、Web Speech 合成和 `<audio>` 元素；这四样在 MCU 上都得自己造。

所以本文的组织方式是：先补三条**横切架构**（第 2 节），再按依赖顺序推进七个阶段（第 3 节），最后是逐项关键改动的验证测试（第 5 节）。

### 0.1 已拍板的两项决策

这两项在评审时定下来了，**不要在实施期间重开讨论**；如果实测发现前提不成立，走 0.2 的变更流程。

---

#### D-1：本轮不做 CJK 字体，语音助手以「声音为主输出通道」交付

**决定**：屏幕不显示中文。语音助手的对话卡本轮只显示 ASCII 状态与元信息，中文回复只走喇叭。CJK 字体缓存**单独立项**，不进本轮。

**理由**
- LovyanGFX / M5GFX 的默认字体不含 CJK 字形（`core/voice_state.h:41-47` 已经记录过这个坑：早期的中文种子对话在每个目标上都渲染成乱码）；
- `DialogMessage::text` 只有 64 字节，一个 CJK 码点 3 字节 → 最多 21 个汉字，而 LLM 回复被服务端限制在 80 字（`server/src/index.js:805`）——**光是缓冲就装不下，不只是字形问题**；
- 128x128 面板每行约 18 个 ASCII 字符位，换成 CJK 只剩 8-9 个字，一句话要滚 8 屏；
- 真做 CJK 需要：字体子集化工具链 + 放进 SPIFFS/SD + PSRAM 字形缓存 + `render::GfxCanvas` 的按码点测宽与换行改造。这是一个独立的、**跨全部六个应用**的渲染层工程，塞进语音链路里会同时拖垮两件事。

**本轮的具体交付形态**（实施时按这个写，不要自由发挥）

1. `VoiceAssistantEngine::addDialog()` 照常收 `text`（识别结果）和 `speech`（回复）——**数据要存**，因为字体一到位就能直接显示，且串口诊断要读它。`copyUtf8()`（`voice_state.h:92`）的码点边界截断逻辑保持不变，它现在就是对的。
2. 渲染侧 `app_voice_assistant.cpp` 的对话卡改为：先扫一遍该条 `text`，**若含任何非 ASCII 字节**（`(uint8_t)c > 0x7F`），则不画原文，改画一行摘要：
   ```
   USER  [ZH] 14 chars          <- 灰色
   AI    [ZH] 62 chars  ))      <- ")) " 表示这条正在播报
   ```
   纯 ASCII 的内容（英文提问、错误码、`action` 名）**照常原样显示**——它们是能读的，不该一并砍掉。
3. 状态行仍然显示 `LISTENING... / THINKING... / SPEAKING...`（`voice_state.h:74-83` 已有且是 ASCII）。用户靠状态知道系统在干什么，靠喇叭知道内容。
4. 失败路径**必须有 ASCII 可读文案**，不能只靠语音：`ASR FAILED` / `NO NETWORK` / `AI ERROR` / `TIMEOUT`。语音播报失败时这是唯一的反馈渠道。
5. `apps/net_diag`、串口 CLI 的输出**全部保持 ASCII**，不受此影响。
6. 串口留一条 `{"cmd":"dialog_dump"}`，把对话环形缓冲以 UTF-8 原样打出来——**这是本轮验证中文链路正确性的手段**（终端有中文字形，屏幕没有）。

**必须写进代码的注释**：在 `app_voice_assistant.cpp` 的对话卡渲染处，说明这里为什么要检测非 ASCII 并降级，以及"字体一到位就删掉这个分支"。不加注释的话，下一个人会以为这是 bug。

**验收线**：见 5.4 的对应勾选项——中文问答**听得到、听得对**，屏幕**不出现乱码方块**。这两条同时满足即算 D-1 达成。

---

#### D-2：录音的 I2S 端口/模式以实测为准，并回写 `bsp_pins.h`

**决定**：P4a 的**第一件事**是实测确认录音走的到底是哪条 I2S 通路，然后把 `platform/lcd085/bsp/bsp_pins.h` 改对。在这件事出结论之前，不写任何依赖录音的新代码。

**背景：两处注释互相矛盾**

| 出处 | 说法 |
|---|---|
| `bsp_pins.h:74-75` | 「放音：I2S0 标准模式（STD）；录音：I2S1 **TDM 模式**，4 个 slot（ES7210 四麦）—— 与放音**端口/模式都不同**」 |
| `bsp_mic.h:8-13` | 「ES7210 与 ES8311 共用 MCLK/BCLK/LRCK（GPIO 8/9/10），因此录音和放音**必须跑在同一个 I2S 端口的全双工模式**上，不能各占一个端口」，且当前实现是 MIC1+MIC2 标准 I2S 立体声 |

两者不可能同时成立。而 `bsp_pins.h` 的文件头自称是「全项目唯一的引脚真值来源。新写任何代码都从这里取值，不要再抄文档」——**一个自称真值来源的文件里躺着一条错的结论，比没有这个文件更危险**。

这不是洁癖：整个 2.1 节的采样率纪律（"切采样率会拆掉全双工，录音时不能调"）**完全建立在"同端口全双工"这个前提上**。如果实测发现是两个独立端口，那 2.1 的约束就是多余的，P4c 的播报流程可以简化（录音不必先停）；反过来如果确实是全双工，那 `bsp_pins.h` 的 TDM 说法会诱导后来人写出一个必然冲突的第二个 I2S 驱动。**两种结论导向完全不同的实现，所以必须先测。**

**实测方法**（按顺序，全部记录到 `docs/HARDWARE.md`）

1. 现状确认：`bsp_audio_init(16000)` → `bsp_mic_init(30)` 都返回 true 之后，读 `i2s_driver_install` 实际用了哪个端口——直接在 `bsp_audio.cpp` / `bsp_mic.cpp` 里打日志把 `i2s_port_t` 和 `i2s_config_t.mode` 打出来（`I2S_MODE_MASTER|TX|RX` 说明是全双工同端口）。**先读代码事实，再谈文档。**
2. 通路验证：`{"cmd":"mic_level"}` 安静 vs 说话，峰值必须有明显差异（安静 < 500，说话 > 3000）。同时确认此刻放音仍然正常（`{"cmd":"beep","freq":1000}` 能出声）——**这一步就是全双工与否的判据**：如果 `bsp_mic_init()` 之后放音哑了，说明第二次 `i2s_driver_install` 把第一个驱动挤掉了，即"两个端口"的说法是错的。
3. 边界验证：录音进行中调 `bsp_audio_set_rate(44100)`，观察是崩溃/哑音（→ 同端口，2.1 的纪律必须保留）还是无影响（→ 独立端口，可放宽）。
4. 声道数验证：`{"cmd":"mic_record","ms":3000}` 把 PCM 回传，看是 2 声道还是 4 声道（TDM 4 slot 会是四路交织），确认 `bsp_mic.h` 说的 MIC1+MIC2 是不是真的。

**回写要求**

- `bsp_pins.h` 的 I2S 段落改为实测结论，并按该文件自己的规矩打上 `[OK]` 标记（`bsp_pins.h:6-11` 定义了 `[OK]/[REF]/[DOC]` 三档，现在这条既不是 `[OK]` 也没标 `[DOC]`——**顺手把整个 I2S 段的标记补全**）；
- 同步更新 `docs/HARDWARE.md`，写清楚是怎么测出来的（`bsp_pins.h:11` 要求的就是这个流程）；
- 若结论是"独立端口"，则**回来修订本文 2.1 节的采样率纪律和 P4c 的播报顺序**，并在此处记一笔；若结论是"同端口全双工"，则删掉 `bsp_pins.h` 里的 TDM 说法，并在 `bsp_mic.h` 顶部加一行"已实测确认，2026-08-xx"。
- 无论哪种结论，**都不要保留"以后再说"的模糊注释**。

**验收线**：`bsp_pins.h` 与 `bsp_mic.h` 对同一件事的描述完全一致，且 `docs/HARDWARE.md` 有对应的实测记录。

---

### 0.2 后端契约：哪些是现成的，哪些要重新部署

**本轮七个阶段中，只有 P4（语音）需要改服务端并重新部署。其余全部对接已部署的现有端点，或根本不用后端。**

后端地址由 `RADIO_BACKEND_BASE` 决定，默认值写在 [net_esp32.h:29](../net/net_esp32.h)，指向 `https://esp32-cyber-backend.tj15982183241.workers.dev`。**设备侧不需要为天气和音乐改任何配置**——它已经指对了。

| 阶段 | 依赖的端点 | 部署状态 | 服务端要做的事 |
|---|---|---|---|
| P0 时钟 | 无（公共 NTP） | — | 无 |
| P1 天气 | `GET /api/weather` | ✅ 已部署 | **无。一行都不用改** |
| P2 遥测 | 无（本地 ADC / heap） | — | 无 |
| P3 备忘录 | 存储本地 NVS；语音增删走 `/api/chat` | ✅ 已部署 | 无（中文时间解析、增删意图已在 `index.js:600-787` 跑着） |
| P4 语音 | `POST /api/asr`、`POST /api/voice` | ❌ **不存在** | **新增两个路由 + 重新部署** |
| P4 播报 | `GET /api/tts` | ✅ 已部署 | 无 |
| P5 音乐 | `/api/music/search`、`/api/music/stream` | ✅ 已部署 | 可选：加 `?lean=1`（约 5 行，见 P5） |
| P6 收尾 | 无 | — | 无 |

**为什么 P4 躲不掉**：`/api/chat` 收的是**文本** `prompt`。模拟器之所以能用，是浏览器的 Web Speech Recognition 先把语音转成了文字再发上去的。设备上没有这个东西，也不可能在 ESP32 上跑识别，所以必须有一个收 PCM 的端点。这不是新需求，是模拟器一直在白嫖浏览器能力、掩盖了这个缺口。

**好消息**：`[ai]` 绑定（`wrangler.toml:6-7`）和 `DEFAULT_CITY = "Adelaide"`（`wrangler.toml:11`）都已经配好了。P4 **不需要新绑定、不需要新密钥、不需要改 `wrangler.toml`**，只是加两个路由然后 `wrangler deploy`。

#### 部署前置检查（第一天就做，不要等到 P1）

⚠️ **仓库里的 `server/src/index.js` 不等于线上跑着的版本。** 项目里已经有过这种漂移的痕迹——[simulator.js:265-267](../simulator/simulator.js) 专门写了一段处理逻辑，注释是「An old worker build answers /api/weather with its 200 root payload, so a missing `success` means "endpoint not deployed"」。也就是说，**曾经出现过"代码里有、线上没有"的情况**，并且当时是靠前端兜底掩盖过去的。

所以动手前先确认线上到底是什么版本：

```bash
BASE=https://esp32-cyber-backend.tj15982183241.workers.dev

curl -s $BASE/health | jq
# 期望 {"status":"online",...}

curl -s "$BASE/api/weather" | jq '.success, .weather.city'
# 期望 true / "ADELAIDE"
# 若返回的是根路径的 {"message":"...Backend Online"} → 线上是旧版本，P1 先重新部署

curl -s "$BASE/api/radio/resolve?id=bbc_world_live" | jq '.success, .url'
curl -s "$BASE/api/music/search?q=test" | jq '.success, (.tracks|length)'
curl -s "$BASE/api/tts?text=测试" -o /tmp/t.mp3 -w '%{http_code} %{size_download}\n'
# 期望 200 且 size > 1000
```

四条全绿 → P1/P3/P5 可以直接开工，服务端零改动。任何一条不对 → **先 `cd server && npx wrangler deploy` 把仓库版本推上去**，再重新验证。这一步花五分钟，能省掉"设备侧调半天发现是服务端旧版本"的整个下午。

同时建议：`cd server && npx wrangler tail` 挂着，设备端调试时服务端的 `console.error` 直接可见——`index.js` 里已经埋了不少（AI 绑定缺失、天气查询失败、TTS 超长），是白送的诊断信息。

### 0.3 决策变更流程

（本节原为 0.2，因插入后端契约一节而后移。）

D-1 / D-2 是基于当前代码事实做的判断。如果实施中发现前提不成立（例如 D-2 实测出第三种情况，或 D-1 发现某个现成的小字体子集能低成本塞进来），**不要默默改实现**：在本文件对应决策下追加一段"变更记录"，写清楚新事实、新决定、受影响的章节，再动手。这份文档是多人协作的契约，代码和文档不一致的代价比多花十分钟写字大得多。

---

## 1. 现状审计（带证据）

实施前请先自行复核这一节的每一条结论，它们是后面所有设计决策的依据。

### 1.1 时钟：一个从未被校准的自由计数器

`core/time_manager.h:17-25` 把 `DateTime` 的默认值写死为 `2026-08-02 10:38:00`，`update()` 只是按 `deltaTime` 累加。全仓库没有任何一处 `configTime` / `sntp` / `getLocalTime` 调用（已全局搜索确认）。

推论：
- 时间等于「编译期写死的时刻 + 本次上电后的秒数」，每次重启回到 8 月 2 日上午 10:38；
- 累加源是 `millis()` 差值，本身有晶振漂移，且渲染帧率抖动会让 `m_subSecondAcc` 长期偏移；
- 没有时区概念，更没有阿德莱德的 UTC+9:30 / 夏令时。

**这是最高优先级**：备忘录闹钟、天气"观测时间"、语音助手回答"现在几点"全都压在它上面。

### 1.2 天气：设备端根本没有客户端

`core/weather_data.h:14-15` 的注释已经把话说清楚了——"The firmware has no HTTP client wired yet, so on-device this currently stays false"。`apps/dashboard/app_dashboard.cpp:181-184` 因此永远走 `SYNCING...` 分支。

而服务端 `server/src/index.js:970` 的 `getWeather()` 是**完整可用**的：Open-Meteo 地理编码 + 实况 + PM2.5，默认城市就是 `env.DEFAULT_CITY || "Adelaide"`，并且已经做了 `toAscii()`（`server/src/index.js:966`），专门为了 ESP32 位图字体没有非 ASCII 字形。

推论：**服务端不用动，缺的只是设备侧的一个 `WeatherTask`**。这是投入产出比最高的一项。

### 1.3 遥测卡：全是模拟值

`core/system_status.h:22-27` 的 `updateSimulation()` 用 `sin/cos` 生成 CPU 占用，`batteryPercent{88}` 是常量，`freeRamBytes{2148000}` 是常量。而 `platform/lcd085/bsp/bsp_pins.h:51-53` 明确标注 `[OK]`：电池 ADC 在 GPIO1（分压比 3.0），充电状态在 GPIO3。也就是说真实数据触手可及，只是没人去读。

### 1.4 备忘录：数据结构、持久化、触发三样全缺

- `core/reminder.h:20-28`：构造函数塞了三条硬编码条目，`m_items` 是 `std::vector<ReminderItem>`，每个条目两个 `std::string`。
- `addReminder()` 会在运行期 `push_back` → 堆分配。**这直接违反 `CLAUDE.md` 的"零动态分配"约束**，虽然目前没人调用所以没暴露。
- 没有任何持久化：断电即失。
- `apps/reminder/app_reminder.cpp:9` 的 `onUpdate()` 是空的——**没有任何到点触发逻辑**，`enabled` 字段纯粹是个显示开关。
- 服务端**已经把语音解析做完了**：`server/src/index.js:600-787` 有完整的中文时间解析（`parseReminderTime`）、标题清洗（`parseReminderTitle`）、增删意图（`ADD_REMINDER_SUCCESS` / `DELETE_REMINDER`），并且刻意设计成"服务端给查询条件、客户端在自己的列表上匹配"（见 `index.js:735-737` 的注释）。

推论：**备忘录缺的是设备侧的存储层和闹钟层，NLU 已经在云上跑通了**，等语音链路（阶段 4）一通就能用。

### 1.5 语音助手：只有一个状态动画

`apps/voice_assistant/app_voice_assistant.cpp:17-23` 的 `onIntent()` 全部内容是「把状态 +1 取模 4」。`core/voice_state.h:36-49` 的构造函数塞了两条英文示例对话。

更关键的是**上下游都不存在**：
- 上行：`platform/lcd085/bsp/bsp_mic.cpp` 的 ES7210 驱动是写好的（`bsp_mic_read` / `bsp_mic_peak_level`），但**全仓库没有任何一处调用它**——`src/main.cpp:136` 只调了 `bsp_audio_init()`，从没调 `bsp_mic_init()`。麦克风从未上过电。
- 云端：Worker **没有 ASR 端点**。`/api/chat` 收的是文本 `prompt`；模拟器是靠浏览器 `Web Speech Recognition` 把语音转成文字再发的（`simulator/simulator.js`）。设备上没有这个东西。
- 下行：`/api/tts` 返回的是 MP3（`server/src/index.js:222-242`，Edge-TTS 输出 `audio-24khz-48kbitrate-mono-mp3`）。设备侧**有** MP3 解码器（`platform/lcd085/bsp/bsp_mp3.h`，libhelix + `Mp3Source` 抽象），但没人把 HTTP 响应接到它上面。

推论：语音助手是本轮工作量最大的一项，且**需要新增一个服务端端点**（ASR）。

### 1.6 音乐播放器：UI 完整，桥接为零

`apps/music/app_music.cpp` 是一个写得很完整的状态机（471 行，含搜索窗口、结果选择、播放进度、错误态）。服务端 `/api/music/search` 和 `/api/music/stream` 也是完整的（`server/src/index.js:71-144`）。

但 `src/main.cpp` 里：有 `serviceRadioNetwork()`、有 `serviceNetDiag()`，**没有 `serviceMusicNetwork()`**。`appRouter.getMusicApp()` 这个访问器（`apps/app_router.h:110`）从来没被调用过。所以真机上进音乐应用只会看到一个 10 秒倒计时的麦克风动画，然后停在那里——`onUpdate()` 里注释写得很诚实：「Window closing does not advance the state. With nothing searched there is nothing to advance to, and pretending to play would be a lie.」

### 1.7 一个尚未爆发的架构冲突：音频出口只有一个

板上只有一路 I2S（`bsp_pins.h:74-75`：ES8311 与 ES7210 共用 MCLK/BCLK/LRCK，必须同端口全双工），只有一个 libhelix 解码任务（`bsp_mp3_start()`）。

目前的所有权管理是 `src/main.cpp:334` 的一个局部 `static bool radioOwnsDecoder`，注释里已经记录了它是怎么修出来的（"Calling stop on every frame the radio is idle killed any mp3_play the moment it began"）。

**一旦音乐、TTS 播报、SD 播放同时存在，这个 bool 必然不够用**。而且还有采样率问题：`bsp_audio_set_rate()` 的实现是 deinit+init（`bsp_audio.h:33-40`），会**短暂拆掉全双工 I2S**，正在录音时调用就是灾难。而语音链路恰恰是「16k 录音 → 24k 播 TTS → 切回 16k」。

**结论：必须先做音频所有权仲裁（第 2.1 节），再做语音和音乐。这是本文档里唯一一个不能跳过的前置项。**

---

## 2. 三条横切架构

这三条不属于任何单个应用，但后面每个阶段都依赖它们。请先落地这三项再开始做功能。

### 2.1 A：单一音频出口的所有权仲裁

**新增 `core/audio_arbiter.h`（纯 C++17，可主机测试，零分配）**

```cpp
namespace core {

enum class AudioOwner : uint8_t {
    NONE = 0,
    SD_TEST,     // 串口 CLI 的 mp3_play，最低优先级
    MUSIC,
    RADIO,
    VOICE_TTS    // 最高：助手要说话时，音乐/电台必须让位
};

// 谁在用喇叭，以及让位后要不要还回去。
// 纯状态机：不碰 I2S、不碰解码器，只回答"能不能抢""抢完之后谁该恢复"。
class AudioArbiter {
public:
    // 申请出口。允许则返回 true 并记下被抢占者。
    // 同级申请 = 顶掉自己（换一首歌），也返回 true。
    bool acquire(AudioOwner who);

    // 主动释放。若自己是抢占者，返回被挂起的一方（调用者据此恢复），否则 NONE。
    AudioOwner release(AudioOwner who);

    AudioOwner current() const;
    AudioOwner suspended() const;   // 被 VOICE_TTS 抢占、等待恢复的那一个
    bool holds(AudioOwner who) const { return current() == who; }
};

} // namespace core
```

规则（写成主机单测，见 5.1）：
1. `NONE` 状态下任何申请都成功；
2. 高优先级可抢占低优先级，被抢者进 `suspended`；
3. 低优先级申请不到高优先级持有的出口，返回 `false`（**调用方必须处理这个 false，不能假装播了**——这是 `b5a999b` 那个提交修掉的同一类错误）；
4. 只有 `VOICE_TTS` 会造成挂起；音乐↔电台之间是直接顶替，不恢复（用户显式换了应用）；
5. `release()` 时只有持有者能释放，别人调用是 no-op。

**接入点**：`src/main.cpp` 新增一个全局 `static core::AudioArbiter audioArbiter;`，把 `radioOwnsDecoder` 那个 bool 删掉，`serviceRadioNetwork()` 改走 `audioArbiter.acquire(RADIO)` / `release(RADIO)`。

**采样率纪律**（写进 `bsp_audio.h` 的注释，并在 `bsp_mp3.cpp` 里断言）：
- 切采样率前必须先 `bsp_mic_stop()`（阶段 4 新增），因为 `bsp_audio_set_rate` 会拆全双工；
- 录音结束、播 TTS 之前，让 `bsp_mp3` 按 MP3 文件头自己切（它已经这么做了）；
- 播完 TTS 后由仲裁器的 `release()` 路径统一切回 `16000`，否则下次录音会变调。

### 2.2 B：网络任务的统一模板

`net/radio_task.h` 和 `net/diag_task.h` 已经确立了一个很好的范式，**新任务照抄，不要发明新写法**：

```
net/xxx_task.h          # FreeRTOS 任务，pin 到 core 0（渲染在 core 1）
  ├─ request(...)       # 主循环调用，立即返回，只递增 m_requestSeq
  ├─ consume(out...)    # 主循环轮询，m_doneSeq != m_consumedSeq 时取走结果
  └─ run()              # 任务体，所有阻塞 I/O 在这里
src/main.cpp
  └─ serviceXxx()       # 每帧调用一次，负责 request/consume 与 app 的状态同步
```

三个必守的点（都是电台踩出来的坑，注释在 `radio_task.h:85-91` 和 `main.cpp:344-347`）：
1. **先占用状态，后发布结果**：否则主循环会在 `consume()` 到结果、任务却还没开始干活的窗口里，误判为"已经结束"；
2. **`request` 的触发条件要同时看 app 状态和任务忙闲**，否则每帧重发；
3. **状态是挣来的，不是宣布的**：UI 进入 `PLAYING` 必须以"解码器真的产出了帧"为准（`main.cpp:372`），不能一拿到 URL 就说在播。新任务同理——天气"已同步"必须以真的解析出温度为准。

本轮要新增三个任务：`net/weather_task.h`、`net/voice_task.h`、`net/music_task.h`。

**任务栈与核心分配**（8MB PSRAM / ~320KB SRAM，必须记账）：

| 任务 | 栈 | 核 | 优先级 | 备注 |
|---|---|---|---|---|
| `radio_net`（已存在） | 6144 | 0 | 2 | — |
| `diag_net`（已存在） | 6144 | 0 | 1 | 一次性，可低优先级 |
| `weather_net`（新） | 6144 | 0 | 1 | 10 分钟一次，可低 |
| `voice_net`（新） | 8192 | 0 | 2 | TLS + 大 body POST，栈要大 |
| `music_net`（新） | 6144 | 0 | 2 | 与 radio 互斥，不会同时活跃 |
| `mp3_dec`（已存在） | — | 0 | — | 解码 + 阻塞 `i2s_write` |
| Arduino `loop()` | — | 1 | — | 渲染，16ms 预算 |

⚠️ **一个 TLS 会话约 30-40KB SRAM**（`net_esp32.h:285-291` 已记录这个隐患）。语音任务上传录音时会同时存在「录音 PSRAM 缓冲 + TLS 会话 + MP3 解码工作集」，阶段 4 必须实测 `ESP.getFreeHeap()`，不合格就把上传改走 `http://`（Worker 侧同时监听即可）。

### 2.3 C：`core/` 去堆化 + 一个持久化门面

`core/reminder.h` 和 `core/weather_data.h` 现在用 `std::string` / `std::vector`。`WeatherData` 的字符串每帧被 `c_str()` 读（不分配，尚可），但 `ReminderManager::addReminder()` 会真的分配。既然这两处马上要动，就一并改成定容结构，与 `core/music_track.h:42-46`（`MusicTrackItem` 用 `char[32]`）和 `core/voice_state.h:21-24` 保持一致。

复用 `core::copyFixed()`（`core/music_track.h:71`），不要再写第四份 strncpy 包装。

**新增 `platform/lcd085/bsp/bsp_store.h/.cpp`** —— 基于 Arduino `Preferences`（NVS）的极薄门面，只暴露"存/取一个 POD blob"：

```cpp
bool bsp_store_put(const char* key, const void* data, size_t len);
size_t bsp_store_get(const char* key, void* data, size_t maxLen);  // 返回实际读到的字节数
bool bsp_store_erase(const char* key);
```

理由：`core/` 不能碰 Arduino，所以序列化（POD 数组 → 字节）放 `core/`（可主机测试），落盘放 `platform/`。不用 LittleFS——备忘录总量不到 1KB，NVS 更省事且不需要新分区表。

---

## 3. 阶段化实施

依赖关系：**P0 → P1 → P2 可并行**；**P0 → P3**；**P0+P4a → P4b→P4c→P4d**；**P4c → P5**（音乐复用 TTS 建立的解码/仲裁通路）。P6 收尾。

---

### P0：真实时间基准（NTP + 阿德莱德时区）

**目标**：上电联网后 5 秒内，桌面时钟显示正确的阿德莱德本地时间，重启不丢，且夏令时自动切换。

**交付物**

1. 修改 `core/time_manager.h`：
   - 新增 `bool m_synced{false}` 与 `bool isSynced() const`；
   - 新增 `void syncFrom(uint16_t y, uint8_t mo, uint8_t d, uint8_t h, uint8_t mi, uint8_t s)`，写入 `m_dt`、重算 `weekday`（`weekdayFromDate()` 已经有了）、`rebuildCache()`、置 `m_synced = true`、清零 `m_subSecondAcc`；
   - **保留**现有的累加 `update()` 作为两次同步之间的插值——它每秒都对，只是起点错了；
   - 默认值改成 `m_synced == false` 时对应的"未知"，让 UI 能区分。
2. 新增 `platform/lcd085/bsp/bsp_time.h/.cpp`：
   ```cpp
   // POSIX TZ 串，注意 POSIX 的偏移符号与直觉相反（UTC+9:30 写作 -9:30）。
   // 阿德莱德：ACST = UTC+9:30，ACDT = UTC+10:30，
   // 十月第一个周日 02:00 进入夏令时，四月第一个周日 03:00 退出。
   #define BSP_TZ_ADELAIDE "ACST-9:30ACDT-10:30,M10.1.0/2,M4.1.0/3"

   void bsp_time_begin(const char* tz = BSP_TZ_ADELAIDE);  // configTzTime，非阻塞
   bool bsp_time_valid(void);          // tm_year > 2020 才算真的同步上了
   bool bsp_time_now(struct tm& out);  // getLocalTime(&out, 0)，0 超时=不阻塞
   ```
3. 修改 `src/main.cpp`：
   - WiFi 连上后（`network.isConnected()` 由假转真的那一帧）调用一次 `bsp_time_begin()`；
   - 新增 `serviceTimeSync()`：每秒最多查一次 `bsp_time_now()`，成功则调 `dashboard.getTimeManagerMutable().syncFrom(...)`；
   - `apps/dashboard/app_dashboard.h` 补一个 `core::TimeManager& getTimeManagerMutable()`。
4. 修改 `apps/dashboard/app_dashboard.cpp:renderClockCard()`：未同步时时间显示 `--:--:--` 并在下方标 `NO TIME SYNC`（与天气卡的 `SYNCING...` 处理保持一致——**不要显示一个看起来正常但其实是假的时间**，这正是当前 bug 的观感来源）。

**陷阱**
- `configTzTime()` 是异步的，调完立刻 `getLocalTime()` 会拿到 1970。用 `tm_year + 1900 > 2020` 判定，不要用返回值。
- SNTP 默认每小时重同步，不用自己写重试。
- 断网后 `getLocalTime()` 仍然返回系统 RTC 推进的时间，是对的——所以 `syncFrom` 可以每秒无脑调，`TimeManager` 的累加只在完全没同步过时才是唯一时间源。
- ESP32-S3 深睡/断电后 RTC 不保持，所以每次上电都必须重新 NTP。这就是为什么 P3 的闹钟必须等 P0。

**Commit**：`feat(core/platform): sync the clock from NTP with the Adelaide timezone`

---

### P1：天气卡接真实数据

**目标**：桌面控制台第三张卡显示阿德莱德实况温度、湿度、天气状况和 PM2.5，10 分钟自动刷新。

**服务端：不需要改动。** `GET /api/weather` 已经可用，字段与 `core::WeatherData` 一一对应（`weather_data.h:8-9` 的注释就是这么写的）。用 `curl` 先确认一遍（见 5.2）。

**交付物**

1. 改造 `core/weather_data.h`：`std::string` → `char city[24]`、`char condition[12]`、`char airQuality[12]`；新增 `uint32_t fetchedAtEpoch`。渲染侧 `app_dashboard.cpp:190-207` 的 `snprintf("%s")` 不用改（`char[]` 直接可用），去掉 `.c_str()` 即可。
2. 扩展 `net/http_stream.h`：新增 `detail::extractJsonInt(const char* json, const char* key, int32_t& out)`，与已有的 `extractJsonString` / `extractJsonBool` 同风格（跳过空白和冒号，`strtol`，允许负号——温度会是负的）。**放在 `net/` 而不是新建文件，因为它和 `parseResolveResponse` 是同一类工具，且主机可测。**
3. 新增 `inline bool parseWeatherResponse(const char* json, core::WeatherData& out)` 到 `net/http_stream.h`：
   - `success` 为 false → 返回 false；
   - 嵌套在 `"weather":{...}` 下，但因为扫描是按 key 找的，扁平扫描即可（**注意 `city` 和 `cityLabel` 前缀相同**，`extractJsonString` 用的是 `"city"` 带引号的精确匹配，`"cityLabel"` 不会误中——但要写测试锁住这一点）；
   - `pm25` 和 `airQuality` 可能是 `null`（`index.js:1008-1009`），必须容忍：解析失败就留 0 / 空串，**不能让整条记录失败**；
   - 全部成功才置 `out.synced = true`。
4. 新增 `net/weather_task.h`，照 `radio_task.h` 的模板写：
   - `request(const char* city)`（city 传 `nullptr` 用服务端默认的 Adelaide）；
   - `run()` 里 `m_http.fetchInto(".../api/weather", body, 1024)` → `parseWeatherResponse` → 发布；
   - 栈 6144，core 0，优先级 1。
5. `src/main.cpp` 新增 `serviceWeather()`：联网后立即请求一次，之后每 `WEATHER_REFRESH_MS = 600000` 一次；`consume()` 成功就 `appRouter.getDashboardApp().setWeather(w)`。
6. `apps/dashboard/app_dashboard.h` 补 `void setWeather(const core::WeatherData&)`。

**陷阱**
- Worker 侧已有 10 分钟内存缓存（`index.js:928`），设备端再刷更勤也拿不到新数，别把间隔调小。
- `toAscii()` 保证了 ASCII，但 `city` 仍可能超过 24 字节（比如长地名），用 `copyFixed` 截断而不是溢出。
- 天气卡在 `currentCardIndex == 2`，测试时记得按 BOOT 之外的键切卡（`input_lcd085.h:17`：KEY → `SWIPE_DOWN`，dashboard 的 `onIntent` 收 `SWIPE_DOWN` 切卡）。

**Commit**：`feat(net/dashboard): fetch live Adelaide weather into the environment card`

---

### P2：遥测卡说真话

**目标**：CPU/内存/电量/充电状态来自硬件，不是正弦波。

**交付物**

1. `core/system_status.h`：删掉 `updateSimulation()` 里的 `sin/cos`（**保留函数但改为空实现或直接删调用点**，`app_dashboard.cpp:17` 要同步改），改为由平台层每秒 push：
   ```cpp
   void setTelemetry(uint32_t freeRam, uint32_t totalRam, uint8_t batteryPct, bool charging, int8_t rssi);
   ```
   CPU 占用 ESP32 上没有便宜的取法——**建议直接把这一行换成"空闲帧余量"**：主循环已经算了 `elapsed`（`main.cpp:541`），用 `1 - elapsed/16ms` 的滑动平均作为"渲染负载 %"，这是个真实且有意义的指标，比假 CPU 强。字段改名 `renderLoadPercent`，UI 文案改成 `RENDER LOAD`。
2. **⚠️ 勘误（2026-08-05）：不要新建 `bsp_power.h`。本文档初版让你新建，那是错的——`bsp_board.h/.cpp` 里已经有一套更完整的实现了。**

   `platform/lcd085/bsp/bsp_board.h:29-43` 已经提供：
   ```cpp
   uint32_t bsp_battery_mv(void);    // 已乘 BSP_BAT_ADC_RATIO
   int      bsp_battery_level(void); // 0~100
   bool     bsp_is_charging(void);
   ```
   而且它比重写一份更好，三点都不是可有可无的：
   - `bsp_board.cpp:55` 会先 `analogSetPinAttenuation(BSP_BAT_ADC, ADC_11db)`。**漏掉这一句，ADC 量程默认约 0~1.1V 而不是 0~3.1V，电池电压会直接读饱和**——这是重写版最容易踩、又最难发现的坑；
   - 16 次采样（不是 8 次）；
   - `bsp_battery_level()` 用的是官方 `bsp_power_manager.c` 的分档曲线（<3.52V=1, <3.64=20, …）**外加 0.1V 迟滞**。锂电放电曲线不是线性的，简单线性映射会让百分比在档位边界来回跳。

   **所以 P2 这一项的正确做法是：直接调用 `bsp_board.h` 现有的三个函数，一行新驱动都不用写。** 若已经建了 `bsp_power.h`，删掉它——它与 `bsp_board.h` 的 `bsp_battery_mv` 返回类型不同（`uint16_t` vs `uint32_t`），会直接编译报 ambiguating declaration。
3. `src/main.cpp` 每秒调一次遥测推送，取值用 `bsp_board.h` 的现成函数：
   ```cpp
   status.setTelemetry(ESP.getFreeHeap(), ESP.getHeapSize(),
                       (uint8_t)bsp_battery_level(), bsp_is_charging(),
                       (int8_t)WiFi.RSSI(), renderLoadPercent);
   ```
   ⚠️ `SystemStatus` 是 `DashboardApp` 的成员，**不要给它加 `instance()` 单例**——那是把 app 私有状态变成全局可写。照 `setWeather()` / `setLinkState()` 的既有做法，在 `DashboardApp` 上加一个转发方法。
   ⚠️ 注意 `totalRamBytes{8388608}` 现在写的是 PSRAM 总量而 UI 显示的是"FREE RAM"——**要明确到底展示哪个**。建议展示 SRAM（`ESP.getFreeHeap()/getHeapSize()`），因为 SRAM 才是本项目的稀缺资源；PSRAM 另起一行或不显示。

**Commit**：`feat(dashboard): report real battery, heap and render load instead of simulated curves`

---

### P3：备忘录——定容、落盘、到点会响

**目标**：备忘录可增删、断电不丢、到点响铃并闪灯，且能被语音驱动（语音部分等 P4 打通后自动生效）。

**交付物**

1. **重写 `core/reminder.h`**（纯逻辑，零分配，主机可测）：
   ```cpp
   struct ReminderItem {
       uint32_t id;
       uint8_t  hour;      // 0-23，取代 timeStr，便于比较
       uint8_t  minute;
       char     title[24];
       char     category[8];
       bool     enabled;
       bool     firedToday;  // 防止同一分钟内反复触发
   };

   class ReminderManager {
   public:
       static constexpr size_t MAX_ITEMS = 8;   // 128x128 屏一页 4 行，8 条足够

       bool add(uint8_t h, uint8_t m, const char* title, const char* category = "VOICE");
       bool removeById(uint32_t id);
       // 服务端给的是查询条件（时间和/或关键词），匹配在这里做——见 index.js:735 的设计说明
       int  findByQuery(const char* timeStr /*"HH:MM" 或 nullptr*/, const char* keyword /*或 nullptr*/) const;
       void toggle(uint32_t id);

       // 到点检测。每秒调一次；返回刚刚触发的条目下标，无则 -1。
       // 跨过午夜时清空所有 firedToday。
       int  tick(uint8_t hour, uint8_t minute, uint8_t second);

       size_t count() const;
       const ReminderItem& at(size_t i) const;

       // 序列化：整个数组当 POD blob 落 NVS。版本号在前，改结构时能识别旧数据。
       size_t serialize(uint8_t* dst, size_t cap) const;
       bool   deserialize(const uint8_t* src, size_t len);
   };
   ```
   **默认条目改为空**——硬编码的三条正是用户看到的 bug。首次启动显示 `NO REMINDERS / SAY "提醒我..."`。
2. `apps/reminder/app_reminder.cpp`：
   - `onUpdate()` 接入 `tick()`（时间从 dashboard 的 `TimeManager` 拿，通过 `AppRouter` 转发一个 `setClock(h,m,s)`，**不要让 reminder app 自己持有第二个时钟**）；
   - 触发时置一个 `m_ringingIndex` 和 3 秒计时，渲染上高亮该行并闪，同时通过一个回调让平台层响铃；
   - `timeStr` 显示改为 `snprintf("%02u:%02u", hour, minute)`。
3. `src/main.cpp`：
   - 启动时 `bsp_store_get("rem", buf, sizeof buf)` → `deserialize()`；
   - 任何增删/toggle 后 `serialize()` → `bsp_store_put()`（**不要每帧写**，NVS 有擦写寿命；用一个 dirty 标志，且延迟 2 秒合并写）；
   - 响铃回调：`audioArbiter.acquire(VOICE_TTS)` 成功则 `bsp_audio_tone(880, 200)` 三声 + `bsp_led` 闪红，然后 `release()`。**必须走仲裁器**，否则会打断正在播的电台且不恢复。
4. `platform/lcd085/bsp/bsp_led.h` 已存在，直接用。

**陷阱**
- `tick()` 必须容忍时间跳变（NTP 首次同步会让时间从 1970 跳到现在）：跳变超过 1 小时就重置所有 `firedToday` 且**不触发**中间跨过的闹钟——否则首次同步会瞬间响一串。
- `findByQuery` 的关键词匹配用 `strstr`，大小写不敏感（服务端会 `toUpperCase()`，见 `index.js:783`，但语音识别结果大小写不可控）。
- NVS key 长度上限 15 字符，用 `"rem"` 这种短名。

**Commit**：`feat(core/apps): make reminders persistent, fixed-capacity and actually alarm`

---

### P4：语音助手——真正的听、想、说

这是最大的一块，拆成四个可独立验收的子阶段。**每个子阶段结束都要能单独跑串口自检**。

#### P4a：麦克风上电与自检

**问题**：`bsp_mic_init()` 从未被调用。

**交付物**（严格按此顺序，第 0 项是 D-2 的门禁）

0. **【D-2 门禁】先做 0.1 节 D-2 的四步实测，回写 `bsp_pins.h` 和 `docs/HARDWARE.md`。**
   这一步单独提交、单独验收，**结论出来之前不写 1-4 项的任何代码**。理由见 D-2：结论是"同端口全双工"还是"独立端口"，会决定 2.1 的采样率纪律和 P4c 的播报顺序要不要保留。
   门禁通过的标志：`bsp_pins.h` 的 I2S 段每一行都有 `[OK]` 标记且与 `bsp_mic.h` 描述一致；若结论推翻了"同端口"前提，本文 2.1 与 P4c 已同步修订。
   Commit：`fix(platform/lcd085): record the measured I2S recording path and drop the contradictory TDM note`
1. `src/main.cpp` 的 `boardInit()` 在 `bsp_audio_init()` 之后加 `bsp_mic_init(30)`，失败打日志但不阻断（与 SD 卡的处理一致）。
   ⚠️ 加完这一行**立刻重测放音**（`{"cmd":"beep"}`）：如果开机提示音没了，就是第 0 步该抓到而没抓到的驱动冲突。
2. 新增串口命令 `{"cmd":"mic_level"}` → 调 `bsp_mic_peak_level()`，返回 `{"status":"ok","peak":N}`。
3. 新增 `{"cmd":"mic_record","ms":3000}` → 录音到 PSRAM，返回实际样点数、峰值和**声道数**（声道数是 D-2 第 4 步的判据，别省）。
4. `apps/net_diag` 增加一行 `6. Microphone`，由 `bsp_mic_ready()` 填。

#### P4b：上行——录音送云端识别

**服务端要新增端点**（这是本轮唯一的服务端改动）：

```js
// server/src/index.js
// POST /api/asr  body = 原始 16kHz 单声道 16-bit PCM（不带 WAV 头，长度即样点数*2）
// 设备发裸 PCM 而不是 WAV：省掉设备端拼头，也省 44 字节。
if (url.pathname === "/api/asr" && request.method === "POST") {
  const pcm = new Uint8Array(await request.arrayBuffer());
  if (pcm.byteLength < 3200) {            // < 0.1s，多半是误触
    return json({ success: false, error: "too short" }, 400);
  }
  if (pcm.byteLength > ASR_MAX_BYTES) {   // 16000*2*15 = 480KB 上限
    return json({ success: false, error: "too long" }, 413);
  }
  const wav = pcmToWav(pcm, 16000, 1);    // 在 Worker 里拼 44 字节头
  const r = await env.AI.run("@cf/openai/whisper-large-v3-turbo", {
    audio: base64(wav),   // ⚠️ 见下方"模型入参"说明，不要照抄老 whisper 的字节数组写法
    language: "zh",       // 明确语种，中文准确率和延迟都会改善
    task: "transcribe",
    vad_filter: true      // 服务端再做一次静音裁剪，容忍设备端 VAD 的误判
  });
  return json({ success: true, text: (r.text || "").trim() });
}
```

**⚠️ 模型入参（实施前必须自己再核一遍）**

Workers AI 的两个 whisper 变体**入参格式不同**，抄错会得到一个语焉不详的 400：

| 模型 | `audio` 入参 | 备注 |
|---|---|---|
| `@cf/openai/whisper` | 二进制字符串 / 字节数组 | 老模型，便宜（$0.00045/音频分钟） |
| `@cf/openai/whisper-large-v3-turbo` | union 类型（base64 为主） | 更快更准，$0.00051/音频分钟，支持 `language` / `vad_filter` / `task` |

推荐用 `-turbo`：`language: "zh"` 和 `vad_filter` 这两个参数对本项目是实打实的收益，差价可以忽略（一次 5 秒问话约 0.00004 美元）。**但落地前请对着 `https://developers.cloudflare.com/workers-ai/models/whisper-large-v3-turbo/` 的 Input Schema 确认 `audio` 的确切形态**——文档页把 union 折叠了，本文档不复述可能过期的细节。先用 `wrangler dev` 本地跑通再部署。

如果 `-turbo` 的入参调不通，**退回 `@cf/openai/whisper` 是完全可接受的**：牺牲 `vad_filter`（设备端 VAD 已经做了）和 `language` 提示，识别质量对"打开科学实验室""提醒我下午三点开会"这类短指令足够。不要在这上面卡住整个 P4。

- 复用现有的 `env.AI` 绑定（[wrangler.toml:6-7](../server/wrangler.toml) 的 `[ai]` 块已经有了，`/api/chat` 在用）。**不需要新增任何绑定或密钥。**
- **同时提供一个"一步到位"的 `POST /api/voice`**：内部串 ASR → `processIntentAndLLM()` → `buildAudioUrl()`，一次往返返回 `{text, speech, audioUrl, action, targetApp, ...}`。设备侧强烈建议走这个——MCU 上每省一次 TLS 握手就是省 1-2 秒和 40KB 峰值内存。`/api/asr` 单独保留只为调试。

**设备侧交付物**
1. `platform/lcd085/bsp/bsp_mic.h` 新增流式接口：
   ```cpp
   bool   bsp_mic_start_capture(int16_t* psramBuf, size_t maxSamples);
   size_t bsp_mic_capture_samples(void);   // 已录到的样点数
   void   bsp_mic_stop_capture(void);
   ```
   录音缓冲 **必须在 PSRAM**：15 秒 × 16000 × 2B = 480KB，SRAM 装不下。`ps_malloc` 一次，常驻，与 `radioBuffer` 同样在 `setup()` 里分配（照抄 `main.cpp:304-314` 的写法，包括分配失败时的诚实日志）。
2. **端点检测（VAD）**：`core/vad.h`，纯逻辑可主机测：
   - 短时能量 + 过零率，滑动窗口 20ms；
   - 状态机：`WAITING`（等到第一个超过阈值的窗）→ `SPEAKING` → 连续 800ms 低于阈值则 `DONE`；
   - 硬上限 15 秒；
   - 阈值要能从串口调（`{"cmd":"vad_thresh","v":N}`），因为 ES7210 增益和环境噪声都不确定。
3. `net/voice_task.h`：`request(pcm, bytes)` → POST 到 `/api/voice` → `consume(VoiceResult&)`。
   - `HTTPClient::POST(uint8_t*, size_t)` 直接发内存块即可，不用分块;
   - **超时给足 20 秒**（ASR + LLM + TTS 串行），`setTimeout(20000)`；
   - 解析响应复用 `extractJsonString`，字段：`text`（用户说的）、`speech`（要播报的）、`audioUrl`、`action`、`targetApp`、`mode`、`cardIndex`、`reminderItem`、`reminderQuery`。
4. 触发方式：设备只有三个按键，**用 PWR 键按下开始录音、松开结束**（"按住说话"，与模拟器一致）。这需要改 `platform/lcd085/input_lcd085.h`：目前 PWR 是"松开时发 `BUTTON_CLICK`，长按 2 秒关机"。方案：**只在语音助手应用激活时**，把 PWR 的按下/松开映射为 `VOICE_WAKE` / `VOICE_END` 两个新 Intent（`core/types.h` 加枚举），其他应用维持原样。长按关机保留（2 秒 > 正常说话的按压时长，但要在录音期间禁用，否则说长句会关机——**这是个必须处理的冲突**，建议语音应用内长按关机改为 5 秒）。

#### P4c：下行——播报 TTS

**交付物**
1. `net/voice_task.h` 拿到 `audioUrl` 后，**不要下载完再播**——复用电台那条路：`ArduinoHttpStream` 打开 URL，`StreamPump` 填 `StreamBuffer`，`bsp_mp3_play_source()` 解码。
   - TTS 音频只有几十 KB，**可以复用 `radioBuffer`**（64KB，`main.cpp:18`），前提是仲裁器保证同一时刻只有一个使用者。这省掉一块 PSRAM，也强制了互斥。
   - 预缓冲比例：`StreamPump` 现在等 35%（`main.cpp:14`），对 TTS 太慢（~3 秒延迟）。给 `StreamPump` 加一个 `setPrebufferRatio(float)`，TTS 用 0.08（约 5KB，24kbps 下 ~1.7 秒）。
2. 播报流程（写在 `serviceVoice()` 里，严格按顺序）：
   ```
   audioArbiter.acquire(VOICE_TTS)   // 抢占电台/音乐，被抢者进 suspended
   bsp_mic_stop_capture()            // 必须先停录音
   → 打开 audioUrl → 泵 → bsp_mp3_play_source()
   → 等 bsp_mp3_state() 变 DONE
   → bsp_audio_set_rate(16000)       // 切回录音采样率
   → auto resume = audioArbiter.release(VOICE_TTS)
   → if (resume == RADIO) 重新起电台；if (resume == MUSIC) 重新起音乐
   ```
3. `feedback: "beep"` 的响应（`index.js:708`，启动类指令走这条）**不播 TTS**，只 `bsp_audio_tone(1200, 80)`。这是服务端刻意的设计（"the screen switching *is* the acknowledgement"），照做能省掉一整次往返。
4. `speechTemplate` 的处理（`index.js:548-553`）：模板里的 `{cpu}` `{freeRam}` `{uptime}` 要设备自己填，然后**再单独请求一次 `/api/tts?text=...`**。第一版可以直接跳过 TTS、只切到遥测卡（`feedback` 降级为 beep），把这条记为已知限制。

#### P4d：意图落地

服务端返回的 `action`/`targetApp` 要真的驱动 UI。在 `serviceVoice()` 里写一张分发表：

| action | 设备动作 |
|---|---|
| `LAUNCH_*` | `appRouter.switchApp(...)`，`mode`/`cardIndex` 透传给对应 app |
| `ADD_REMINDER_SUCCESS` | 解析 `reminderItem.time`（"HH:MM"）与 `title` → `ReminderManager::add()` → 落盘 |
| `DELETE_REMINDER` | `findByQuery(reminderQuery.time, reminderQuery.keyword)` → 命中则删并用 `speechTemplate` 填 `{target}` 播报；未命中播 `noMatchSpeech` |
| `SHOW_WEATHER` | 切到 dashboard card 2，`weather` 字段直接填进 `WeatherData`（服务端已经查好了，不用再请求 P1 的端点） |
| `SHOW_TELEMETRY` | 切到 card 1 |
| `LAUNCH_MUSIC` + `activeListening` | 切到音乐应用并调 `startActiveListening(listeningTimeout)` |
| `DESCRIBE_*` / `GENERAL_CHAT` | 只播报，不切屏 |
| `AI_UNAVAILABLE` / `AI_ERROR` / `WEATHER_UNAVAILABLE` | 播报错误语音，并在对话卡上显示红色错误行 |

同时把 `text`（识别结果）和 `speech`（回复）写进 `VoiceAssistantEngine::addDialog()`，对话卡就活了。

**显示形态按 D-1 执行**（见 0.1）：数据照存，渲染时检测非 ASCII 并降级为 `[ZH] N chars` 摘要行，纯 ASCII 内容原样显示，失败态必须有 ASCII 文案，中文内容的正确性靠 `{"cmd":"dialog_dump"}` 在终端验证。不要在本阶段引入任何字体工作。

**Commit（四个）**：
- `feat(platform/lcd085): power up the ES7210 mic and expose capture diagnostics`
- `feat(server): add whisper ASR and a one-round-trip /api/voice endpoint`
- `feat(net/audio): record, recognise and speak through the shared decoder`
- `feat(apps/voice): route assistant actions into the real sub-apps`

---

### P5：音乐播放器接后端

**目标**：进音乐应用 → 按住说话说歌名 → 列出 4 条结果 → 选中 → 出声。

前置：P4c 已经把「HTTP → StreamPump → 解码器 → 仲裁器」这条路走通了，音乐只是换个 URL 来源。

**交付物**
1. **JSON 数组扫描**：`/api/music/search` 返回 `tracks: [{...}, ...]`，现有的 `extractJsonString` 只能扫扁平对象。新增 `net/json_scan.h`（主机可测，零分配）：
   ```cpp
   // 在 json 里定位 "key":[ ... ]，把第 i 个对象的起止指针交出来。
   // 不做完整 JSON 解析，只做括号配对 + 字符串内的括号忽略 + 转义处理。
   bool jsonArrayElement(const char* json, const char* key, size_t index,
                         const char*& begin, const char*& end);
   ```
   然后对每个元素调 `extractJsonString(elem, "name"/"artist"/"streamUrl")`、`extractJsonInt(elem, "durationSec")`。
   ⚠️ **响应体可能超过 1KB**（4 条 track，每条含图片 URL 和长 CDN 链接）。缓冲开 4KB，且放静态/PSRAM 而不是栈。或者更好：**在 Worker 侧给 `/api/music/search` 加一个 `?lean=1`**，只回 `name/artist/durationSec/streamUrl` 四个字段，把响应压到 ~600 字节。推荐后者，改动 5 行，收益很大。
2. `net/music_task.h`：`requestSearch(query)` / `requestStream(streamUrl)` / `consume(...)`。`streamUrl` 是相对路径（`index.js:341` 明确写了始终代理），要拼 `RADIO_BACKEND_BASE`——`parseResolveResponse` 里已经有这段逻辑（`http_stream.h:139-150`），抽成 `joinBackendUrl()` 复用。
3. `src/main.cpp` 新增 `serviceMusicNetwork()`，结构与 `serviceRadioNetwork()` 完全对称：
   - `MusicState::SEARCHING` → `requestSearch(m_query)`；结果 → `setSearchResults()` 或 `setSearchFailed()`；
   - `MusicState::PLAYING` 且当前没在播 → `audioArbiter.acquire(MUSIC)` → 开流 → 解码；
   - **`onPlaybackProgress()` 必须真的被调用**：用 `bsp_mp3_frames_decoded() * 1152 / sampleRate` 算已播秒数（1152 是 MPEG1 Layer3 每帧样点数），每秒推一次。现在进度条恒为 0 就是因为没人调它；
   - 离开应用/暂停 → `release(MUSIC)`。
4. 语音搜歌：`MusicApp::startActiveListening()` 已经在 `VOICE_WAKE` 上挂好了（`app_music.cpp:408`）。P4 的录音链路在音乐应用内触发时，把识别到的 `text` 直接喂 `beginSearch(text)` 而不是发给 `/api/voice`——**省掉 LLM 那一跳**。
5. 选择结果的语音"说数字"：服务端没有这个意图。第一版用按键选（`SWIPE_DOWN` 移动 + `BUTTON_CLICK` 确认，`stepSelection`/`contextAction` 都已实现），语音选号留待后续。

**Commit**：`feat(net/apps): wire music search and streaming playback to the backend`

---

### P6：收尾——诊断、CLI、模拟器对齐

1. `apps/net_diag` 补齐新增依赖：`6. Microphone`、`7. NTP`、`8. Weather API`、`9. ASR API`。`net/diag_task.h` 相应扩展 `DiagReport::ITEMS`。
2. 串口 CLI 新增命令（`core/serial_cli.h` + `src/main.cpp` 的 switch），用于自动化测试（见 5.3）：
   `time_status`、`weather_now`、`mic_level`、`mic_record`、`vad_thresh`、`asr_test`、`tts`、`music_search`、`reminder_list`、`reminder_add`、`reminder_del`、`audio_owner`。
3. `simulator/index.html` / `simulator.js` 与设备的差异要**显式标注**而不是假装一致。建议在模拟器控制面板加一行"设备端差异"说明：浏览器用 Web Speech，设备用 Whisper；浏览器有中文字形，设备暂无。
4. 更新 `docs/ARCHITECTURE.md` 的模块图，加入 `AudioArbiter` 和三个新任务。
5. `bsp_pins.h` 里录音相关注释的矛盾（见 P4a）修正。

**Commit**：`chore(diag/docs): extend diagnostics and serial CLI for the new subsystems`

---

## 4. 资源预算与风险

### 4.1 SRAM 账本（总量约 320KB，这是本项目最紧的资源）

| 占用方 | 大小 | 说明 |
|---|---|---|
| LCD 帧缓冲 sprite | 32KB | `main.cpp:111` 明确不放 PSRAM，放了会掉帧 |
| libhelix 解码工作集 | ~30KB | 常驻 |
| TLS 会话（mbedtls） | 30-40KB | **每个并发 HTTPS 连接一份** |
| 五个 FreeRTOS 任务栈 | ~32KB | 见 2.2 表 |
| WiFi/LwIP | ~50KB | 固定开销 |
| Arduino 运行时 + 其他 | 余量 | |

**最危险的时刻**：语音播报时 = TLS(TTS 下载) + 解码器 + 帧缓冲同时在。**P4c 完成后第一件事就是在播报中途打 `{"cmd":"ping"}` 看 `free_ram`**，低于 40KB 就要动手（优先把 `/api/voice` 改走明文 http，Worker 侧同时监听 80）。

### 4.2 PSRAM 账本（8MB，宽裕）

| 占用方 | 大小 |
|---|---|
| 电台/TTS 共用环形缓冲 | 64KB（已有） |
| 录音缓冲 | 480KB（新） |
| 未来 CJK 字体缓存 | 预留 2MB |

### 4.3 已识别风险

| 风险 | 影响 | 缓解 |
|---|---|---|
| 采样率切换拆全双工 I2S | 录音中切率 → 崩溃或哑音 | 仲裁器强制顺序；`bsp_audio_set_rate` 里加断言：`bsp_mic_capturing()` 为真时直接返回 false 并打日志 |
| Whisper 延迟不可控 | 用户按完键等 5-10 秒 | UI 必须有 `THINKING` 动画 + 超时（20s）后的明确失败提示，不能白屏 |
| `music-api.albatross0071.workers.dev` 是无契约的第三方镜像（`index.js:268`） | 音乐随时全挂 | 已可通过 `MUSIC_SEARCH_API` 环境变量替换；失败必须显示 `SEARCH FAILED` 而不是空列表 |
| PWR 键长按关机 vs 按住说话 | 说长句触发关机 | 语音应用内长按阈值改 5 秒；且录音期间禁用 |
| 中文无字形 | 屏上乱码 | **已按 D-1 处理**：非 ASCII 降级为 `[ZH] N chars`，声音为主输出，失败态保证 ASCII 可读 |
| `bsp_pins.h` 与 `bsp_mic.h` 对录音 I2S 通路的描述矛盾 | 后来人照"真值来源"写出必然冲突的第二个 I2S 驱动；2.1 的采样率纪律建立在未经证实的前提上 | **已按 D-2 处理**：P4a 第 0 步实测 + 回写，未出结论前不写依赖录音的代码 |
| NVS 擦写寿命 | 频繁写坏 flash | dirty 标志 + 2 秒合并写；禁止每帧写 |

---

## 5. 验证测试

**总原则：每一项改动必须有一条能自动跑的证据，人工观察只作补充。** 三层：主机单测（快、无硬件）→ 服务端脚本（快、无硬件）→ 真机串口自动化（慢、需硬件）。

### 5.1 主机层：`pio test -e native`

在 `test/test_main.cpp` 新增以下用例。**这些必须全部通过才允许烧录。**

| # | 用例 | 覆盖的改动 | 断言 |
|---|---|---|---|
| T1 | `test_time_sync_sets_synced_flag` | P0 | `syncFrom(2026,8,5,14,30,0)` 后 `isSynced()==true`，`getFormattedTime()=="14:30:00"` |
| T2 | `test_time_sync_recomputes_weekday` | P0 | 2026-08-05 → `WED`（用 `weekdayFromDate` 独立算一遍对照） |
| T3 | `test_time_unsynced_reports_unsynced` | P0 | 构造后 `isSynced()==false` |
| T4 | `test_time_ticks_across_midnight_after_sync` | P0 | 同步到 23:59:59 后 `update(1.0f)` → 日期 +1、weekday +1 |
| T5 | `test_extract_json_int_negative` | P1 | `{"tempC":-3}` → `-3`（阿德莱德不会零下，但墨尔本山区会，且这是纯逻辑） |
| T6 | `test_extract_json_city_not_confused_by_citylabel` | P1 | `{"cityLabel":"阿德莱德","city":"ADELAIDE"}` → 取到 `ADELAIDE` |
| T7 | `test_parse_weather_null_pm25_still_succeeds` | P1 | `pm25:null, airQuality:null` → `synced==true`，`pm25==0` |
| T8 | `test_parse_weather_failure_leaves_unsynced` | P1 | `{"success":false,...}` → `synced==false` |
| T9 | `test_arbiter_tts_preempts_radio` | 2.1 | `acquire(RADIO)` → `acquire(VOICE_TTS)==true` → `suspended()==RADIO` |
| T10 | `test_arbiter_release_returns_suspended` | 2.1 | 承上，`release(VOICE_TTS)==RADIO` |
| T11 | `test_arbiter_low_priority_denied` | 2.1 | `acquire(VOICE_TTS)` 后 `acquire(MUSIC)==false` |
| T12 | `test_arbiter_same_owner_reacquire_ok` | 2.1 | `acquire(MUSIC)` 两次都 true，`suspended()==NONE` |
| T13 | `test_arbiter_non_holder_release_is_noop` | 2.1 | `acquire(RADIO)` 后 `release(MUSIC)` → `current()` 仍是 RADIO |
| T14 | `test_reminder_add_respects_capacity` | P3 | 加 9 条，第 9 条返回 false，`count()==8` |
| T15 | `test_reminder_find_by_time_and_keyword` | P3 | 覆盖「只给时间」「只给关键词」「都给」「都不给→ -1」四种 |
| T16 | `test_reminder_tick_fires_once_per_day` | P3 | 14:30:00 触发返回下标，14:30:01 返回 -1 |
| T17 | `test_reminder_tick_resets_after_midnight` | P3 | 触发后跨 00:00 再到 14:30 → 再次触发 |
| T18 | `test_reminder_tick_ignores_large_jump` | P3 | 从 1970 跳到 2026 那一次不触发任何闹钟（防 NTP 首同步炸铃） |
| T19 | `test_reminder_serialize_roundtrip` | P3 | 8 条 → `serialize` → `deserialize` → 逐字段相等 |
| T20 | `test_reminder_deserialize_rejects_bad_version` | P3 | 版本号改一位 → 返回 false 且不破坏现有数据 |
| T21 | `test_reminder_disabled_never_fires` | P3 | `enabled==false` 的条目到点返回 -1 |
| T22 | `test_vad_detects_speech_then_silence` | P4b | 喂「静音-噪声-静音」合成 PCM，状态走 `WAITING→SPEAKING→DONE` |
| T23 | `test_vad_hard_caps_at_15s` | P4b | 持续噪声 → 15 秒处 `DONE` |
| T24 | `test_vad_ignores_short_blip` | P4b | 50ms 脉冲不进 `SPEAKING` |
| T25 | `test_json_array_element_extracts_nth` | P5 | 4 元素数组取第 0/2/3 个，边界外返回 false |
| T26 | `test_json_array_handles_braces_in_strings` | P5 | 歌名含 `}` 或 `\"` 时括号配对不错位 |
| T27 | `test_join_backend_url` | P5 | `/api/music/stream?url=x` + base → 绝对 URL；已是绝对 URL 则原样 |
| T28 | `test_music_progress_from_frames` | P5 | 帧数×1152/44100 → 秒数，进度比例正确且封顶 1.0 |
| T29 | `test_dialog_detects_non_ascii` | D-1 | 纯 ASCII 串判为可显示；含任一 `>0x7F` 字节判为需降级；空串按可显示处理 |
| T30 | `test_dialog_counts_utf8_codepoints` | D-1 | `[ZH] N chars` 的 N 数的是**码点**不是字节：3 个汉字 → 3，中英混排 `"AI你好"` → 4 |
| T31 | `test_dialog_copyutf8_truncates_on_boundary` | D-1 | 64 字节缓冲塞 30 个汉字，结果长度 ≤63 且末尾不是半个码点（守住 `voice_state.h:92` 的既有逻辑不被本轮改动破坏） |

另外**保留现有的布局回归**（新增/改动任何渲染文案后必跑）：
```bash
pio run -e probe && .pio/build/probe/program 128 128   # 不得报告任何文字越界
```

### 5.2 服务端层

**先跑 0.2 的部署前置检查**——确认线上版本与仓库一致，再跑下面的功能断言。否则你测的是一个不知道哪一版的后端。

```bash
# 天气（P1 依赖，服务端未改，只做回归确认）
curl -s "https://esp32-cyber-backend.tj15982183241.workers.dev/api/weather" | jq
# 期望：success=true；weather.city 为纯 ASCII 大写；tempC/humidity 为整数；
#      observedAt 为近一小时内的 ISO 时间
curl -s ".../api/weather?city=Adelaide" | jq -r '.weather.city'   # → ADELAIDE

# 精简版音乐搜索（P5 新增 ?lean=1）
curl -s ".../api/music/search?q=hotel%20california&lean=1" | wc -c   # 期望 < 800
curl -s ".../api/music/search?q=hotel%20california&lean=1" | jq '.tracks | length'  # 1..4

# ASR（P4b 新增）
sox -n -r 16000 -c 1 -b 16 -t raw test.pcm synth 3 sine 440   # 占位；真实测试用录音
curl -s -X POST --data-binary @sample16k.pcm ".../api/asr" | jq
# 期望：success=true，text 非空且与录音内容相符
curl -s -X POST --data-binary @tiny.pcm ".../api/asr" -o /dev/null -w '%{http_code}'  # → 400
head -c 600000 /dev/urandom > big.pcm
curl -s -X POST --data-binary @big.pcm ".../api/asr" -o /dev/null -w '%{http_code}'   # → 413

# 一次往返的语音端点（P4b 新增）
curl -s -X POST --data-binary @sample16k.pcm ".../api/voice" | jq '{text,action,targetApp,audioUrl}'
# 期望：说"打开科学实验室" → action=LAUNCH_SCIENCE_LAB, targetApp=science, audioUrl=null(beep)
# 期望：说"提醒我下午三点开会" → action=ADD_REMINDER_SUCCESS, reminderItem={time:"15:00",title:"开会"}

# 现有路由回归（务必跑，P4d 的分发表以它为契约）
node scripts/test-router.mjs
node scripts/test-radio-resolve.mjs
```

`scripts/` 下新增 `test-asr.mjs` 和 `test-voice.mjs`，把上面的 curl 断言脚本化，纳入提交前检查。

### 5.3 真机层：串口自动化

扩展 `scripts/test_device_automation.py`，每条命令给出期望。**串口是 115200，USB CDC，`monitor_filters = esp32_exception_decoder`。**

| 阶段 | 命令 | 期望响应 | 失败诊断 |
|---|---|---|---|
| P0 | `{"cmd":"time_status"}` | `{"status":"ok","synced":true,"local":"2026-08-05 14:32:10","tz":"ACST-9:30..."}`，与本机 `TZ=Australia/Adelaide date` 比对，误差 < 2s | `synced:false` → 查 WiFi；时间差 9:30 → TZ 串符号写反了 |
| P0 | 重启后 10 秒再查 | 仍然正确 | 一直是 1970 → `configTzTime` 没被调用或 DNS 不通 |
| P1 | `{"cmd":"weather_now"}` | `{"status":"ok","synced":true,"city":"ADELAIDE","tempC":N,...}` | `synced:false` → 对比 5.2 的 curl 结果，区分服务端问题和解析问题 |
| P1 | 屏幕第 3 卡 | 显示城市/温度/湿度/AQI，不再是 `SYNCING...` | — |
| P2 | `{"cmd":"ping"}` | `free_ram` 在 100-250KB 之间且随负载变化 | 恒定值 → 还在读常量 |
| P2 | 拔掉 USB 用电池 | `battery` 百分比随时间缓慢下降；插上 USB 后 `charging:true` | — |
| **D-2** | `bsp_mic_init()` 之后立刻 `{"cmd":"beep","freq":1000}` | **仍然出声** | 哑了 → 第二次 `i2s_driver_install` 挤掉了第一个，"独立端口"说法证伪 |
| **D-2** | 启动日志中的 I2S 端口/mode 打印 | 端口号与 mode 位与 `bsp_pins.h` 回写后的描述一致 | 不一致 → 回写写错了，重做 |
| **D-2** | 录音中调 `bsp_audio_set_rate(44100)` | 与 `bsp_pins.h` 结论一致（同端口→哑音/报错；独立端口→无影响） | 与结论相反 → 2.1 的采样率纪律需重新评估，走 0.2 变更流程 |
| **D-2** | `{"cmd":"mic_record","ms":3000}` 的 `channels` 字段 | 与 `bsp_mic.h` 声明一致（2 或 4） | 不一致 → `bsp_mic.h` 的 MIC1+MIC2 说法也要改 |
| P4a | `{"cmd":"mic_level"}` 安静 vs 对着说话 | 安静 < 500；说话 > 3000 | 恒 0 → `bsp_mic_init` 失败或 DIN 引脚错；恒满值 → 增益过高 |
| P4a | `{"cmd":"mic_record","ms":3000}` | 返回 `samples≈48000` | 明显偏少 → I2S 读超时 |
| P4b | `{"cmd":"asr_test"}`（录 3 秒后上传） | `{"status":"ok","text":"..."}`，与实际说的话一致 | 空 text → 音量太低或采样率错（听录回来的文件是不是变调） |
| P4c | `{"cmd":"tts","text":"测试"}` | 喇叭出声；`{"status":"ok","frames":N}` 且 N>0 | frames=0 → 解码器没拿到数据，查 `mp3_status` 的 `starve` |
| P4c | 电台播放中触发 TTS | 电台暂停 → 播报 → **电台自动恢复** | 不恢复 → 仲裁器 `release` 的返回值没被处理 |
| P4c | `{"cmd":"audio_owner"}` | 各阶段分别返回 `RADIO`/`VOICE_TTS`/`RADIO` | — |
| P4c | 播报中 `{"cmd":"ping"}` | `free_ram` > 40960 | 低于 → 见 4.1 的缓解措施 |
| **D-1** | 中文问答后 `{"cmd":"dialog_dump"}` | 终端打出正确的 UTF-8 中文原文（识别结果与回复都对） | 乱码 → 是数据链路问题，与字体无关，必须查 |
| **D-1** | 同时看屏幕 | 对话卡显示 `USER [ZH] N chars` / `AI [ZH] N chars`，**无方块无乱码**；N 与实际字数相符 | 出现方块 → 降级分支没生效 |
| **D-1** | 英文提问（如 "what can you do"） | 屏上**原样显示英文**，不走 `[ZH]` 降级 | 英文也被降级 → 非 ASCII 检测写反了 |
| **D-1** | 拔网线后触发语音 | 屏上显示 `NO NETWORK`（ASCII 可读），不只依赖语音 | 只有语音或空白 → 失败态文案缺失 |
| P4d | 说"打开科学实验室" | 屏幕切到科学实验室，只有提示音无播报 | 有播报 → `feedback:beep` 分支没生效 |
| P4d | 说"今天天气怎么样" | 语音播报当前阿德莱德天气 + 切到天气卡 | — |
| P4d | 说"提醒我下午三点开会" | 播报确认 + 备忘录出现 `15:00 开会` | — |
| P3 | `{"cmd":"reminder_list"}` | 列出刚加的条目 | — |
| P3 | 断电重启后 `{"cmd":"reminder_list"}` | **条目仍在** | 丢失 → NVS 写入没触发或 key 冲突 |
| P3 | `{"cmd":"reminder_add","h":H,"m":M,"title":"TEST"}` 设成 1 分钟后 | 到点响三声 + LED 闪 + 该行高亮 | 不响 → 查 `tick()` 是否被调用、时间是否已同步 |
| P3 | 说"删掉开会的提醒" | 播报"已为您删除【开会】的提醒"，列表少一条 | 删错条目 → `findByQuery` 匹配逻辑 |
| P5 | `{"cmd":"music_search","q":"hotel california"}` | 返回 1-4 条，标题非空 | 空 → 先跑 5.2 的 curl 区分上游死活 |
| P5 | 选中一条后按确认 | 出声；进度条**在走**；时间显示递增 | 进度恒 0 → `onPlaybackProgress` 没被调用 |
| P5 | 音乐播放中说话触发助手 | 音乐让位 → 播报 → 音乐恢复 | — |
| P6 | 进 net_diag 应用跑一次全量 | 9 行全 OK（无 SD 卡时第 SD 行可为 FAILED） | — |

### 5.4 人工验收清单（交付前逐条勾选）

- [ ] 冷启动到时钟正确 < 15 秒；重启后仍正确
- [ ] 天气卡显示 ADELAIDE 且温度与 Bureau of Meteorology 网页读数相差 ≤ 2℃
- [ ] 电量百分比与实际充放电趋势一致，插拔 USB 有反应
- [ ] 备忘录为空时显示引导文案，不是三条假数据
- [ ] 语音加一条备忘 → 断电 → 上电仍在 → 到点响铃
- [ ] 按住 PWR 说话不会误触发关机
- [ ] 语音助手完整链路（听→识别→回答→播报）端到端 < 8 秒
- [ ] 语音助手打断电台后能恢复电台
- [ ] **D-1**：中文问答听得到且听得对；屏幕全程无乱码方块；`dialog_dump` 中文原文正确；英文内容仍原样显示；断网时屏上有 ASCII 错误文案
- [ ] **D-2**：`bsp_pins.h` 的 I2S 段全部 `[OK]` 标记且与 `bsp_mic.h` 描述一致；`docs/HARDWARE.md` 有实测记录；`bsp_mic_init()` 之后放音仍正常
- [ ] 音乐搜索出结果、能播、进度条走、能暂停恢复
- [ ] 连续运行 30 分钟：无重启、`free_ram` 无单调下降（内存泄漏）
- [ ] 断网 60 秒再恢复：天气/电台/语音都能自愈，无死锁
- [ ] `pio run -e native`、`pio test -e native`、`pio run -e probe`（128x128）全绿
- [ ] `pio run -e waveshare` 和 `pio run -e cardputer` 仍能编译（新代码都在 `#if defined(TARGET_LCD085)` 或平台无关层内）

---

## 6. 交付顺序建议

如果人手有限，按这个顺序切：

0. **第一天**：跑 0.2 的部署前置检查（五分钟），确认线上 Worker 与仓库一致。四条不全绿就先 `wrangler deploy`。**这一步不做，后面每一个网络问题都要多花半天区分"是设备的错还是后端旧版本"。**
1. **第一周**：2.1 仲裁器 + P0 时钟 + P1 天气 + P2 遥测。
   工作量最小，用户可感知的"不准/不对"当场消失，且不碰音频这块最险的地方。
   **同期插入 D-2 实测**——它只需要半天，且不依赖前面任何一项。**越早做越好**：万一实测推翻了"同端口全双工"的前提，2.1 的采样率纪律要改，而那时仲裁器刚写完，改起来最便宜。
2. **第二周**：P3 备忘录（存储与闹钟，先用串口 CLI 增删验证，不依赖语音）。
3. **第三、四周**：P4 语音（四个子阶段逐个验收；D-2 已在第一周出结论，P4a 剩下的部分一天即可）。
4. **第五周**：P5 音乐 + P6 收尾。

**D-1 不占独立工期**——它是 P4d 渲染代码的写法约定，不是一个待办任务。它省下来的是 CJK 字体那一整个工程（预计 1-2 周），本轮不领这个工作量。

每个阶段结束都必须能独立烧录、独立验收——**不要攒到最后一起测**，音频这条链路上任何两个改动叠在一起都会让定位成本翻倍。
