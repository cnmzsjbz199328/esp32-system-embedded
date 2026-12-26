# ESP32 Cyber Desk Companion — 用户操作与开发测试手册

本手册涵盖智能桌面终端 (ESP32-S3 Cyber Desk Companion) 的五大核心功能操作、语音交互指令、串口 CLI 自动化测试指令，以及常见问题排查。

---

## 1. 硬件交互与按键指南

设备搭载 **128x128 1.47" GC9107 LCD**、**ES8311 音频 Codec + ES7210 麦克风**、**GPIO2 软件电源锁** 与 **GPIO21 PWR 键**。

| 操作按键/姿态 | 触发动作 | 说明 |
| :--- | :--- | :--- |
| **短按 PWR 键** | 切换下一个 App | 在 Dashboard → Science → Reminder → Radio → Music 之间循环 |
| **长按 PWR 键** | 唤醒 AI 语音助手 | 屏幕进入 `LISTENING` 状态，开启 16kHz 16bit PCM 录音 (支持 VAD 自动断句) |
| **触控/摇杆** | 界面交互 | 点击控制台卡片切换显示；在科学实验室中切换实验模式；在电台/音乐中选歌 |

---

## 2. 语音助手交互指令集

系统已通过 Cloudflare Worker 端点与 Cloudflare Workers AI (`@cf/openai/whisper-large-v3-turbo` + Llama 3.1) 完成融合贯通。

### 常用语音指令示例：
- **桌面与环境**：
  - *"查询天气"* / *"阿德莱德今天天气怎么样"*
  - *"查看系统状态"* / *"现在 CPU 占用多少"*
- **科学实验室**：
  - *"打开科学实验室"*
  - *"进入太阳系轨道模拟"*
  - *"切换到傅里叶分解"*
  - *"启动双摆混沌物理实验"*
- **备忘提醒 (本地 NVS 持久化)**：
  - *"提醒我下午三点开会"*
  - *"删掉开会的提醒"*
- **网络电台与音乐**：
  - *"打开网络电台"* / *"收听 BBC 新闻"*
  - *"播放音乐"*

> **注 (D-1 渲染决策)**：屏幕收到中文对话时会显示 `[ZH] N chars` 摘要，中文原文将通过 Speaker 进行高清 TTS 语音播报，并在串口输出 UTF-8 文本完整记录。

---

## 3. 串口 CLI 自动化与调试指令

串口波特率：`115200`。系统内置零内存分配的 JSON CLI 解析器，支持自动化测试与真机调适。

| JSON 命令字符串 | 作用描述 | 期望输出示例 |
| :--- | :--- | :--- |
| `{"cmd":"ping"}` | 硬件保活与内存查询 | `{"status":"ok","uptime":120,"free_ram":235}` |
| `{"cmd":"net_status"}` | 检查 Wi-Fi 连接状态与 IP | `{"status":"ok","connected":true,"ip":"192.168.1.100","rssi":-55}` |
| `{"cmd":"switch_app","id":0}` | 切换子应用 (0=Dashboard, 1=Science, 2=Reminder, 3=Radio, 4=Music) | `{"status":"ok","app":0}` |
| `{"cmd":"mic_level"}` | 读取麦克风实时 Peak 电平 (0~32767) | `{"status":"ok","peak_level":4520}` |
| `{"cmd":"mic_record","ms":3000}` | 录制 N 毫秒 PCM 到 PSRAM 并检测 | `{"status":"ok","captured_samples":48000}` |
| `{"cmd":"sim_voice","text":"提醒我三点开会"}` | 注入模拟语音文本测试意图解析 | `{"status":"ok","injected":"提醒我三点开会"}` |
| `{"cmd":"dialog_dump"}` | 打印当前对话记录的完整 UTF-8 原文 | `{"status":"ok","msg":"dialog_dump_start"}...` |
| `{"cmd":"mp3_status"}` | 检查 MP3 解码器与环形缓冲区状态 | `{"status":"ok","state":1,"frames":1200,"fill":0.85}` |

---

## 4. 本地自动化单测验证

在开发机命令行中运行 PlatformIO 本地 Native 测试：
```bash
pio test -e native
```
目前包含 **127 项单元测试**，涵盖：
- `AudioArbiter` 优先级与所有权抢占
- `TimeManager` 朴素日历与 Sakamoto 算法
- `ReminderManager` NVS POD 序列化/反序列化与午夜重置
- `Vad` 短时能量与 15 秒硬上限
- `GfxCanvas` 零堆分配渲染与 UTF-8 边界截断

---

## 5. 常见问题与排查 (Troubleshooting)

1. **上电屏幕无显示/闪烁**：
   - 检查 GPIO2 电源锁电平，确保已成功初始化 `bsp_board_init()`。
2. **麦克风无声音或识别超时**：
   - 使用 `{"cmd":"mic_level"}` 确认对麦克风说话时数值有明显跳动。
   - 检查 Wi-Fi 是否已成功连接以及 Cloudflare Worker 端点可达性。
3. **音乐/电台无声**：
   - 确认 ES8311 Codec 与 NS4150 功放是否由 `bsp_audio_init()` 正确配置。
