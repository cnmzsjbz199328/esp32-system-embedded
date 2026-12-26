# 烧录到真机前必须处理的问题

> 记录时间:2026-08-02
> 状态:**本仓库的固件从未在真实硬件上验证过**。目前所有验证都来自宿主机单元测试(`pio test -e native`)、编译产物符号检查,以及浏览器模拟器。
> 当前开发重点是本地链路(模拟器 + Cloudflare Worker),硬件相关工作暂缓。本文档是恢复硬件工作时的检查清单。

目标板:Waveshare **ESP32-S3-Touch-LCD-1.54**(SKU 33869)

---

## 1. 【阻塞】GPIO 7 引脚冲突 —— 动手前必须先解决

微雪官方 Arduino 示例与本仓库的屏幕配置在三个引脚上直接冲突:

| GPIO | 微雪示例的用途 | 本仓库 [`platform/waveshare/gfx_lovyan.h`](../platform/waveshare/gfx_lovyan.h) 的用途 |
|---|---|---|
| **7** | `PA_CTRL` — NS4150B 功放使能 | 屏幕 SPI `MOSI` |
| **14** | SD 卡 `D3` | 屏幕 `DC` |
| **15** | SD 卡 `CMD` | 屏幕 `CS` |

**后果**:如果微雪的数字是对的,那么屏幕每刷新一个字节,都在同时翻转功放的使能脚。写音频驱动之前必须先定下来到底谁对。

**倾向性判断**:微雪的数字来自它自己板子的示例代码,而仓库里这组 `6/7/14/15/21` 没有任何出处注释,更像是猜的或从别的板子抄来的。但这只是推测,**没有原理图级别的交叉验证**。

**如何定论**(按可靠性排序):

1. 查文档站 Resources 里的原理图 `ESP32-S3-Touch-LCD-1.54.pdf` —— 最权威。
2. 烧一个 I2C 扫描小程序(见第 6 节),在你手上这块板子上实测。
3. 参考官方示例仓库 <https://github.com/waveshareteam/ESP32-S3-Touch-LCD-1.54> 的 `examples/` 源码。

---

## 2. 音频引脚(来源可信,但未在硬件上验证)

两个不同的官方示例(`01_audio_out` 与 `10_esp_sr`)独立给出一致的数值,可信度较高:

| 功能 | GPIO |
|---|---|
| I2C SDA(ES8311 控制总线) | 42 |
| I2C SCL | 41 |
| I2S MCLK | 8 |
| I2S BCLK | 9 |
| I2S LRCK / WS | 10 |
| I2S DIN(ES7210 麦克风输入) | 11 |
| I2S DOUT(ES8311 喇叭输出) | 12 |
| PA_CTRL(功放使能) | 7 ← 见第 1 节冲突 |

**不要采信的数据**:同一次资料抓取里还夹带了 IMU 引脚(`SENSOR_SDA=8`、`SENSOR_SCL=7`、`SENSOR_IRQ=10`)和屏幕引脚(写成"GPIO 6 或 46"这种带"或"的形式)。这些与 I2S 的 8/10 直接矛盾,且"或"字说明抓取时混入了多块不同板子的示例。**一律不可用**。

来源:
- <https://docs.waveshare.com/ESP32-S3-Touch-LCD-1.54/Development-Environment-Setup-Arduino>
- <https://docs.waveshare.com/ESP32-S3-Touch-LCD-1.54/Resources-And-Documents>

(注:`waveshare.com/wiki/` 主站对本环境返回 403;文档站主页的引脚图是图片,无法提取文字编号。)

---

## 3. 【代码缺陷】跨核数据竞争 —— 已知,待修

位置:[`net/radio_task.h`](../net/radio_task.h)

解析任务跑在 core 0,主循环跑在 core 1,两者通过 `volatile` 计数器交接结果。**`volatile` 在 C++ 中不提供跨核内存序保证**:

- 任务先写 `m_resolvedUrl`(普通写),再写 `m_doneSeq`(volatile 写)。编译器在 `-O2` 下可以把普通写重排到 volatile 写之后,主循环因此可能读到只写了一半的 URL。
- 用户快速连按切台时,主循环写 `m_wantId` 与任务读 `m_wantId` 并发,字符串可能被撕裂。

在 ESP32 的共享 SRAM 上这类代码"通常能跑",但不是正确写法,**在真机上长时间运行才可能暴露**。

**修法**:改用 `std::atomic` 的 release/acquire 语义,或直接换成 FreeRTOS 队列(推荐,更符合这个场景)。

相关但风险较低:[`audio/stream_buffer.h`](../audio/stream_buffer.h) 的读写索引也用了 `volatile`。单生产者单消费者环形缓冲用 volatile 是嵌入式界的常见做法,在缓存一致的 SRAM 上一般没问题,但严格来说同样不符合 C++ 内存模型。若要彻底干净,一并改成 `std::atomic`。

---

## 4. 安全性:设备端全程明文 HTTP(有意为之,但解码器落地时要重新评估)

设计上让 Cloudflare Worker 终结 TLS,设备只走明文 HTTP。**理由**:ESP32 上一个 TLS 会话要占三四十 KB RAM,会和音频解码缓冲抢内存。

**代价**:同一局域网内的人可以看到在听什么,更重要的是**可以篡改音频流内容**。

**为什么现在不是问题**:还没有 MP3 解码器,没有任何东西消费这些字节。

**解码器落地时必须重新评估**:Helix 这类 MP3 解码器是 C 写的,喂入攻击者构造的畸形码流是内存安全问题的经典入口。届时至少要考虑:
- 解码器跑在独立任务、限制其可写内存范围;
- 对 `Content-Type` 做校验,拒绝非 `audio/*`;
- 评估是否值得为音频流单独启用 TLS。

---

## 5. 其他烧录前须知

**WiFi 凭据**:通过编译标志传入,没有提交进版本库(用法见 [`platformio.ini`](../platformio.ini) 顶部注释)。但它们会以明文形式**烧进 flash**,任何人 dump 固件即可读出。个人项目可接受,量产不可。不传凭据时固件会打印一次提示并跳过联网,不会反复重试。

**触摸屏未启用**:`platformio.ini` 里 `INPUT_TOUCH` 是**有意不定义**的,`gfx_lovyan.h` 也没有配置任何 `lgfx::Touch_*` 实例。因此:
- 板子上虽有 CST816 触摸芯片,但固件目前收不到触摸事件;
- 所有按键/按钮产生的 `Intent` 的 `x/y` 恒为 0;
- `RadioApp` 已针对此做了处理:把坐标 `(0,0)` 当作"无坐标",走上下文动作而非命中测试。坐标命中测试目前**只在模拟器里有效**。
- 若之后启用触摸,需要同时配置 CST816 驱动并定义 `INPUT_TOUCH`。

**音量控制无处可接**:Waveshare 板上只有一个可用按键(BOOT),没有旋钮。在启用触摸或增加输入设备之前,画音量 UI 没有意义。

**当前设备行为**:解析出电台地址后会报 `RadioError::NO_DECODER`(屏幕显示 `NO DECODER`),而不是假装在播放。**这个字符串就是剩余工作的标记 —— 删掉它是 Phase 2 的最后一步。**

---

## 6. 建议的第一步:I2C 扫描,而不是直接写驱动

在对着可能有误的引脚写几百行 ES8311 驱动之前,先烧一个几十行的诊断程序:

1. 在 **GPIO 42 (SDA) / 41 (SCL)** 上扫描 I2C 总线,打印所有应答的地址。
   - 预期:ES8311 在 `0x18`,ES7210 在 `0x40` 或 `0x41`。
   - 若两者都应答 → 音频 I2C 引脚在**你手上这块板子**上坐实,不再依赖网页资料。
2. 同时观察屏幕是否点亮 → 顺带验证第 1 节的屏幕引脚之争。

这个测试安全、可逆、几分钟出结果,能把第 1、2 节的所有不确定性一次性消掉。

---

## 7. 恢复硬件工作时的顺序

1. 用原理图或 I2C 扫描定下引脚,更新 [`docs/HARDWARE.md`](HARDWARE.md)(那里目前只有芯片型号,**一个 GPIO 编号都没有**)。
2. 修正 `gfx_lovyan.h` 的屏幕引脚(如确认有误)。
3. 修掉第 3 节的跨核竞争。
4. 写 ES8311 I2C 初始化 + I2S 输出驱动。
5. 接入 Helix MP3 解码任务(pin 到 core 1 之外的核),消费 `audio/stream_buffer.h`。
6. 把 `audio/spectrum_analyzer.h` 接到真实 PCM 上,替换 `RadioManager` 里合成的频谱。
7. 删除 `RadioError::NO_DECODER`。

验收标准见 [`docs/PLAN_RADIO.md`](PLAN_RADIO.md) 第 6.7 节。
