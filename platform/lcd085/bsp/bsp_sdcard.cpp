#include "bsp_sdcard.h"

static bool s_ready = false;

bool bsp_sdcard_init(void)
{
    if (s_ready) return true;

    // 顺序要紧：setPins 必须在 begin 之前，否则用的是这块板子没接的默认引脚。
    if (!SD_MMC.setPins(BSP_SD_CLK, BSP_SD_CMD,
                        BSP_SD_D0, BSP_SD_D1, BSP_SD_D2, BSP_SD_D3)) {
        Serial.println("[sd] setPins 失败（引脚不可用）");
        return false;
    }

    // mode1bit=false → 4-bit SDIO。format_if_empty 一律留 false：
    // 卡里已经有用户的文件，挂不上时格式化掉才是真正的灾难。
    if (!SD_MMC.begin("/sdcard", false, false)) {
        Serial.println("[sd] 挂载失败（未插卡/ 未格式化为 FAT / 接触不良）");
        return false;
    }

    if (SD_MMC.cardType() == CARD_NONE) {
        Serial.println("[sd] 已挂载但卡类型为 NONE");
        SD_MMC.end();
        return false;
    }

    s_ready = true;
    Serial.printf("[sd] ready: type=%d, size=%lluMB\n",
                  (int)SD_MMC.cardType(), SD_MMC.cardSize() / (1024ULL * 1024ULL));
    return true;
}

void bsp_sdcard_deinit(void)
{
    if (!s_ready) return;
    SD_MMC.end();
    s_ready = false;
}

bool bsp_sdcard_ready(void)
{
    return s_ready;
}

uint64_t bsp_sdcard_size_mb(void)
{
    return s_ready ? (SD_MMC.cardSize() / (1024ULL * 1024ULL)) : 0;
}

uint8_t bsp_sdcard_type(void)
{
    return s_ready ? (uint8_t)SD_MMC.cardType() : 0;
}
