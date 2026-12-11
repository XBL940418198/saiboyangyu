#include "sdcard.h"

#include <Arduino.h>
#include <SD_MMC.h>

namespace
{
// 25.4mm 棱镜 ESP32-S3 主控的 TF-014-H16 卡座：
//   SDMMC_SCK = GPIO2    SDMMC_CMD = GPIO38    SDMMC_D0 = GPIO1
// D1/D2/D3 没有引出，所以只能走 1-bit 模式。
constexpr int SdClock = 2;
constexpr int SdCommand = 38;
constexpr int SdData0 = 1;
constexpr int SdFrequencyKhz = 20000; // 20 MHz，排线不长时比 40 MHz 稳

bool mounted = false;
uint32_t totalMb = 0;
uint32_t usedMb = 0;
const char *typeName = "none";
} // namespace

bool startSdCard()
{
    SD_MMC.setPins(SdClock, SdCommand, SdData0);

    // mode1bit=true；format_if_mount_failed=false —— 绝不替用户格式化卡
    if (!SD_MMC.begin("/sdcard", true, false, SdFrequencyKhz))
    {
        Serial.println("[SD] mount failed");
        return false;
    }

    const uint8_t type = SD_MMC.cardType();
    if (type == CARD_NONE)
    {
        Serial.println("[SD] no card inserted");
        SD_MMC.end();
        return false;
    }

    switch (type)
    {
    case CARD_MMC:
        typeName = "MMC";
        break;
    case CARD_SD:
        typeName = "SDSC";
        break;
    case CARD_SDHC:
        typeName = "SDHC";
        break;
    default:
        typeName = "unknown";
        break;
    }

    mounted = true;
    totalMb = static_cast<uint32_t>(SD_MMC.totalBytes() / (1024ULL * 1024ULL));
    usedMb = static_cast<uint32_t>(SD_MMC.usedBytes() / (1024ULL * 1024ULL));
    Serial.printf("[SD] mounted %s, %u MB total, %u MB used\n", typeName, totalMb, usedMb);
    return true;
}

bool sdCardReady()
{
    return mounted;
}

uint32_t sdTotalMb()
{
    return totalMb;
}

uint32_t sdUsedMb()
{
    return usedMb;
}

const char *sdCardType()
{
    return typeName;
}
