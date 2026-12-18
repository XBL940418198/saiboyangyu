# 硬件

基于 **HoloCubic S3**（透明小电视）。下面是实际焊接与实测确认的参数。

## 主控

| 项 | 值 |
|---|---|
| 模组 | ESP32-S3-WROOM-1 **N8R8** |
| 主控型号 | ESP32-S3R8（片内 8 MB Octal PSRAM） |
| 外挂 Flash | W25Q64JVXGIQ，XSON-8，64 Mbit = **8 MB** |
| MAC（本机示例） | `68:EE:8F:47:3F:24` |
| USB | 原生 USB-Serial-JTAG（VID `303A` / PID `1001`），不是 CH340 |
| 串口波特率 | 115200 |

## 屏幕

| 项 | 值 |
|---|---|
| 驱动 IC | **ST7789** |
| 分辨率 | 240 × 240 |
| 尺寸 | 1.33" 裸屏焊接，12 pin |
| 接口 | SPI，80 MHz |
| SCK | GPIO **41** |
| MOSI | GPIO **42** |
| DC | GPIO **40** |
| RST | GPIO **45** |
| 背光 BL | GPIO **46**，**低电平点亮** |
| MADCTL | `ST7789_MADCTL_MX \| ST7789_MADCTL_RGB`（水平镜像 + RGB 顺序，匹配贴膜方向） |
| 显存策略 | LVGL 单缓冲，240 × 30 行在内部 RAM（不是整屏，省内存） |

背光时序：初始化时先拉**高**保持熄灭，首帧渲染完成后再拉低，避免上电白屏闪一下。

## 六轴 IMU

| 项 | 值 |
|---|---|
| 型号 | **QMI8658A**（LGA-14） |
| 总线 | I2C，SDA GPIO **17**，SCL GPIO **18**，400 kHz |
| 地址 | `0x6A` 或 `0x6B`（两个都试，读 WHO_AM_I == `0x05` 判定） |
| 量程 | 加速度 ±4 g（8192 LSB/g）、陀螺 ±512 °/s（64 LSB/°/s） |
| 输出速率 | 125 Hz |
| 初始化 | `0x02=0x60`（CTRL1）、`0x03=0x16`（CTRL2）、`0x04=0x46`（CTRL3）、`0x08=0x03`（CTRL8 使能） |
| 读取 | 从 `0x35` 连续读 12 字节（acc XYZ + gyro XYZ，小端 int16） |

## 麦克风

| 项 | 值 |
|---|---|
| 型号 | **ICS-43434**（I2S MEMS） |
| 接口 | I2S，**I2S_NUM_1**，仅接收 |
| 采样率 | 22050 Hz |
| 位宽 | 32 bit（实际取高 16 位） |
| BCLK | GPIO **21** |
| WS / LRCLK | GPIO **47** |
| DIN | GPIO **48** |
| 缓冲 | 8 个 DMA buffer × 128 帧 |

## 其它

| 部件 | 引脚 / 说明 |
|---|---|
| WS2812B-4020 | GPIO **39**，上电第一件事写 RGB(0,0,0)（软复位后它会保留上次颜色） |
| TF 卡座 | TF-014-H16，**SDMMC 1-bit**：SCK=GPIO2 / CMD=GPIO38 / D0=GPIO1 |
| 天线 | AN2051-245 |

## SD 卡

| 项 | 值 |
|---|---|
| 卡座 | TF-014-H16 |
| 总线 | **SDMMC**（不是 SPI） |
| 模式 | 1-bit（D1/D2/D3 未引出） |
| SCK | GPIO **2** |
| CMD | GPIO **38** |
| D0 | GPIO **1** |
| 频率 | 20 MHz |
| 文件系统 | **FAT32**（exFAT / NTFS 挂不上） |

用途：存放位图场景 `/scenes/*.bin`。没插卡时程序照常运行，只是位图场景显示黑底。

> 注意：AIO 固件里那套 `SD_SCK=14 / MISO=26 / MOSI=13 / SS=15` 是**另一版硬件**的 SPI 接法，
> 和这块 25.4mm S3 板完全不同，不要照抄。

## 分区表

`default_8MB.csv`：

| 分区 | 偏移 | 大小 |
|---|---|---|
| nvs | 0x009000 | 20 KB |
| otadata | 0x00E000 | 8 KB |
| app0 | 0x010000 | 3 MB |
| app1 | 0x340000 | 3 MB |
| spiffs | 0x670000 | 1.5 MB |
| coredump | 0x7F0000 | 64 KB |

app0 / app1 各 3 MB，当前固件约 1.26 MB（v2.7.1），OTA 余量充足。

## 编译开关与硬件的对应关系

PlatformIO `platformio.ini` 里的设置和 arduino-cli 的 FQBN 是等价的两套写法：

| 硬件事实 | PlatformIO | arduino-cli FQBN |
|---|---|---|
| 8 MB flash + default_8MB 分区 | `board_build.partitions = default_8MB.csv` | `PartitionScheme=default_8MB` |
| Octal PSRAM | `board_build.arduino.memory_type = qio_opi` | `PSRAM=opi` |
| QIO flash | `board_build.flash_mode = qio` | `FlashMode=qio` |
| 原生 USB CDC | `-D ARDUINO_USB_MODE=1` / `ARDUINO_USB_CDC_ON_BOOT=1` | `USBMode=hwcdc` / `CDCOnBoot=cdc` |
| 240 MHz | — | `CPUFreq=240` |
