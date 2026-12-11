#pragma once

#include <cstdint>

// TF 卡挂在 SDMMC 上（1-bit 模式），不是 SPI。
// 挂载失败不是错误——没插卡时程序照常运行，只是位图场景不可用。
bool startSdCard();
bool sdCardReady();
uint32_t sdTotalMb();
uint32_t sdUsedMb();
const char *sdCardType();
