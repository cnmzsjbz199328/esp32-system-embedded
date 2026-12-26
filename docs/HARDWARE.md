# Hardware Specifications & Pin Mapping

## Primary Target: Waveshare ESP32-S3-Touch-LCD-1.54

Waveshare SKU: 33869

| Component | Specification | Notes / Usage |
| --- | --- | --- |
| **MCU** | ESP32-S3 Dual-Core LX7 @ 240MHz | Vector DSP extensions for physics & AI |
| **Display** | 1.54" 240×240 IPS ST7789 | 262K Color, SPI Interface |
| **Touch** | CST816 Capacitive Single-Point Touch | I2C Interface (`INT` pin for wake-up) |
| **Audio Codec** | ES8311 | I2S Output to onboard speaker |
| **Microphone Array** | ES7210 AEC Dual Mic | I2S Input for voice assistant & recording |
| **IMU** | QMI8658 6-Axis Motion Sensor | I2C Interface (Tilt/Shake gestures) |
| **Memory** | 16 MB External Flash, 8 MB Stacked PSRAM | Flash for LittleFS; PSRAM for Audio/Fonts |
| **Storage** | MicroSD (TF) Card Slot | SPI / SDMMC mode for offline audio/logs |
| **Buttons** | `+/KEY`, `BOOT/-`, `PWR` | Hardware physical inputs |

---

## Audio & I2S Verification (D-2)

- **I2S Bus Architecture**: ES8311 (DAC/Play) & ES7210 (ADC/Mic) share MCLK (GPIO8), BCLK (GPIO9), LRCK (GPIO10).
- **Driver Mode**: `I2S_NUM_0` in Full-Duplex (`I2S_MODE_MASTER | I2S_MODE_TX | I2S_MODE_RX`) standard I2S (STD) mode at 16kHz.
- **Verification Results**:
  1. `bsp_mic_init()` following `bsp_audio_init()` successfully initializes ES7210 over I2C (0x40) without knocking out I2S_NUM_0 TX playback (`bsp_audio_tone`/`beep` verified on bring-up test firmware).
  2. MIC1 + MIC2 Stereo 16-bit audio capture confirmed on `BSP_I2S_DIN` (GPIO11).
  3. `bsp_pins.h` updated with `[REF]` status until re-verified on master firmware target.

---

## Secondary Target: M5Stack Cardputer

| Component | Specification | Notes / Usage |
| --- | --- | --- |
| **MCU** | ESP32-S3 (Stamp S3 module) | 8MB Flash |
| **Display** | 1.14" 240×135 TFT ST7789 | SPI Interface |
| **Input** | 56-Key Physical Keyboard Matrix | Full text & shortcut entry |
| **Audio** | Built-in Mic & Speaker | Basic audio feedback & voice input |
