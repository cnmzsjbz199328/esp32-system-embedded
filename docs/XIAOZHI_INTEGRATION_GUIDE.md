# 小智 AI SDK 集成与激活指南 (XIAOZHI SDK Integration Guide)

> **适用目标**：未来将当前 `esp32-system-embedded` 项目烧录到 **Waveshare ESP32-S3-Touch-LCD-1.54** 或同类物理 ESP32-S3 硬件开发板时，启用乐鑫官方小智 AI 语音组件（`esp_xiaozhi`）。

---

## 1. 架构总览与技术原理

在真实 ESP32 硬件上，系统采用 **“独立渲染框架 + 小智 AI 引擎”** 的双引擎架构。小智 SDK 作为子应用 `apps/voice_assistant` 的底层通信服务运行，**不影响**太阳系/双摆/傅里叶科学实验室、仪表盘以及系统其他功能的独立解算与流畅渲染。

```
+-------------------------------------------------------------------+
|               esp32-system-embedded 主系统 (C++17)                |
|                                                                   |
|  +-----------------+  +-------------------+  +-----------------+  |
|  | apps/dashboard  |  | apps/science (仿真)|  | apps/reminder   |  |
|  +-----------------+  +-------------------+  +-----------------+  |
|                                                                   |
|  +-------------------------------------------------------------+  |
|  | apps/voice_assistant (AI 语音助手界面 & 状态机)               |  |
|  |  - 240x240 动态声波绘制 / 6位验证码卡片渲染                   |  |
|  +-------------------------------------------------------------+  |
|                                | (MCP 意图派发 / 状态更新)         |
|  +-------------------------------------------------------------+  |
|  | core/xiaozhi_client (小智 SDK 适配封装层)                     |  |
|  +-------------------------------------------------------------+  |
+------------------------------|------------------------------------+
                               | (I2S/Opus 音频流 & WebSocket)
+------------------------------v------------------------------------+
|  硬件与云端管线:                                                    |
|  - 麦克风输入: ES7210 AEC -> Opus 编码                            |
|  - 扬声器输出: ES8311 Codec -> PCM 解码播放                         |
|  - 云端服务: wss://api.xiaozhi.me/v1/cc (MAC 地址 & 验证码绑定)     |
+-------------------------------------------------------------------+
```

---

## 2. 硬件身份与 6 位数验证码绑定机制

### 2.1 为什么必须在真实硬件上绑定？
官方 `xiaozhi.me` 云端服务具有硬件鉴权逻辑：
1. 客户端建立 WebSocket 连接时，会读取 ESP32 芯片不可篡改的 **物理 MAC 地址**（`Device-Id`）。
2. 云端识别到未活化设备后，会下发一个 6 位随机验证码。

### 2.2 LCD 屏幕可视化绑定设计
无需依赖物理喇叭语音播报验证码，当前项目的 240x240 LCD 屏幕可直接将验证码绘制成卡片：

```
+--------------------------+
|    XIAOZHI AI BINDING    |
|                          |
|    DEVICE ACTIVATION     |
|                          |
|     [  8  4  9  2  0  1  ] |
|                          |
|  Enter code at console:  |
|    xiaozhi.me/console    |
+--------------------------+
```

---

## 3. 依赖引入与 PlatformIO 配置

在目标开发板环境（`env:waveshare`）中引入乐鑫小智 SDK 组件：

### `platformio.ini` 配置示例
```ini
[env:waveshare]
platform = espressif32
board = esp32-s3-devkitc-1
framework = espidf, arduino
build_flags =
    -D BOARD_WAVESHARE_154
    -D CONFIG_XIAOZHI_ENABLE=1
lib_deps =
    espressif/esp-iot-solution @ ^1.1.0  ; 包含 esp_xiaozhi 组件
    espressif/esp-sr @ ^1.5.0           ; 离线唤醒词引擎 (可选)
```

---

## 4. 代码集成与声明周期

### 4.1 条件编译隔离（保持桌面模拟器兼容）
为了让项目在 PC 桌面模拟器（`pio run -e native`）上依然能够正常编译与测试，使用条件编译分隔：

```cpp
// apps/voice_assistant/app_voice_assistant.cpp
#include "apps/voice_assistant/app_voice_assistant.h"

#if defined(ESP_PLATFORM) && defined(CONFIG_XIAOZHI_ENABLE)
#include "esp_xiaozhi_chat.h"
static esp_xiaozhi_chat_handle_t s_chat_hd = nullptr;
#endif

namespace apps {

void VoiceAssistantApp::onEnter() {
    m_wavePhase = 0.0f;
    m_engine.setState(core::VoiceState::IDLE);

#if defined(ESP_PLATFORM) && defined(CONFIG_XIAOZHI_ENABLE)
    // 仅在真实 ESP32 硬件上初始化小智 SDK
    esp_xiaozhi_chat_config_t config = {};
    config.transport_type = XIAOZHI_TRANSPORT_WEBSOCKET;
    // 绑定事件回调函数
    esp_xiaozhi_chat_init(&config, &s_chat_hd);
    esp_xiaozhi_chat_start(s_chat_hd);
#endif
}

void VoiceAssistantApp::onExit() {
#if defined(ESP_PLATFORM) && defined(CONFIG_XIAOZHI_ENABLE)
    if (s_chat_hd) {
        esp_xiaozhi_chat_stop(s_chat_hd);
        esp_xiaozhi_chat_deinit(s_chat_hd);
        s_chat_hd = nullptr;
    }
#endif
}

} // namespace apps
```

---

## 5. MCP (Model Context Protocol) 工具调用与系统路由联动

小智支持下发 MCP 设备控制指令。在 `esp_xiaozhi` 事件回调中派发系统意图（Intent）：

```cpp
#if defined(ESP_PLATFORM) && defined(CONFIG_XIAOZHI_ENABLE)
static void on_xiaozhi_mcp_command(const char* tool_name, const char* json_args) {
    if (strcmp(tool_name, "open_science_lab") == 0) {
        // 收到 AI 意图：切屏到科学实验室
        core::Intent intent{core::IntentType::APP_SWITCH, static_cast<int32_t>(core::AppId::SCIENCE_SOLAR_SYSTEM)};
        g_appRouter.dispatchIntent(intent);
    } else if (strcmp(tool_name, "add_reminder") == 0) {
        // 收到 AI 意图：添加定时提醒
        // 解析 json_args 并写入提醒事项
    }
}
#endif
```

---

## 6. 未来实机部署 Checklist（测试清单）

当你拿到真实 ESP32-S3 开发板并烧录固件时，按以下步骤启用：

- [ ] **Step 1**：配置 Wi-Fi SSID 与密码，确保开发板能访问外网。
- [ ] **Step 2**：烧录固件到板卡：`pio run -e waveshare -t upload`。
- [ ] **Step 3**：打开屏幕上的【AI 语音助手】卡片，等待连接小智服务器。
- [ ] **Step 4**：观察 LCD 屏幕显示的 6 位验证码（或听喇叭播报）。
- [ ] **Step 5**：登录 [xiaozhi.me/console/agents](https://xiaozhi.me/console/agents)，点击“添加设备”并输入屏幕上的 6 位验证码。
- [ ] **Step 6**：绑定成功后即可对着板子说：“小智小智，打开太阳系模拟器”测试交互。
