# Cyber Fish 赛博养鱼 — 开发交接总览

> 当前版本 **v2.7.1**（2026-12-18）｜仓库：<https://github.com/XBL940418198/saiboyangyu>（分支 `main`）
> 硬件：25.4mm 棱镜 ESP32-S3 主控（HoloCubic S3 透明小电视）
> 原始固件由 **QQ 群 927298543 群主**提供；本项目的渲染管线、鱼贴图、传感器交互初始实现来自那份固件，后续功能在其上开发。

一句话：ESP32-S3 驱动的透明屏电子鱼缸 —— 6 条可养成、会饿死的像素鱼，11 个可切换场景
（6 个程序化 + 5 个从 SD 卡读取的位图动画），内嵌网页控制台与 WiFi OTA 升级。

更详细的资料在仓库 `docs/` 下：

| 文件 | 内容 |
|---|---|
| `docs/HARDWARE.md` | 引脚、外设寄存器、分区表、FQBN 对照 |
| `docs/DEVELOPMENT.md` | 架构、玩法参数、陀螺仪/麦克风算法、编译烧录踩坑（最详细） |
| `docs/RELEASING.md` | 版本号规则、回归清单、发布流程 |
| `CHANGELOG.md` | v1.1.0 → v2.7.1 逐版记录 |
| `README.md` | 仓库门面：特性、快速开始、接口表 |

---

## 1. 原理图 / 端口对应

### 1.1 主控与存储

| 项 | 值 |
|---|---|
| 模组 | ESP32-S3-WROOM-1 **N8R8**（ESP32-S3R8 + 8 MB Octal PSRAM） |
| 外挂 Flash | W25Q64JVXGIQ，XSON-8，64 Mbit = **8 MB** |
| USB | 原生 USB-Serial-JTAG（GPIO19/20），VID `303A` / PID `1001`，**不是 CH340** |
| 串口 | `COM3`，115200 |
| MAC（本机示例） | `68:EE:8F:47:3F:24` |
| 天线 | AN2051-245 |

### 1.2 屏幕（ST7789 1.33" 裸屏，12 pin）

| 信号 | GPIO | 备注 |
|---|---|---|
| SCK | **41** | SPI 80 MHz |
| MOSI | **42** | |
| DC | **40** | |
| RST | **45** | |
| BL 背光 | **46** | **低电平点亮**；初始化先拉高，首帧完成后再拉低 |
| 分辨率 | 240 × 240 | |
| MADCTL | `ST7789_MADCTL_MX \| ST7789_MADCTL_RGB` | 水平镜像 + RGB 顺序，匹配贴膜方向 |
| 显存策略 | LVGL 单缓冲，240 × 30 行在内部 RAM | 省内存 |

### 1.3 六轴 IMU（QMI8658A，LGA-14）

| 项 | 值 |
|---|---|
| I2C | SDA **GPIO17**，SCL **GPIO18**，400 kHz |
| 地址 | `0x6A` 或 `0x6B`（都试，WHO_AM_I == `0x05` 判定） |
| 量程 | 加速度 ±4 g（8192 LSB/g）、陀螺 ±512 °/s（64 LSB/°/s） |
| 输出速率 | 125 Hz |
| 初始化 | `0x02=0x60`、`0x03=0x16`、`0x04=0x46`、`0x08=0x03` |
| 读取 | 从 `0x35` 连续读 12 字节（acc XYZ + gyro XYZ，小端 int16） |

### 1.4 麦克风（ICS-43434，I2S MEMS）

| 项 | 值 |
|---|---|
| 接口 | I2S，**I2S_NUM_1**，仅接收 |
| 采样率 / 位宽 | 22050 Hz / 32 bit（取高 16 位） |
| BCLK | **GPIO21** |
| WS / LRCLK | **GPIO47** |
| DIN | **GPIO48** |
| 缓冲 | 8 个 DMA buffer × 128 帧 |

### 1.5 LED 与 SD 卡

| 部件 | 引脚 / 说明 |
|---|---|
| WS2812B-4020 | **GPIO39**；上电第一件事写 RGB(0,0,0)（软复位后会保留上次颜色） |
| TF 卡座 TF-014-H16 | **SDMMC 1-bit，不是 SPI**：SCK=**GPIO2** / CMD=**GPIO38** / D0=**GPIO1** |
| SD 频率 / 文件系统 | 20 MHz / **FAT32**（exFAT、NTFS 挂不上） |

> ⚠️ AIO 固件里那套 `SD_SCK=14 / MISO=26 / MOSI=13 / SS=15` 是**另一版硬件**的 SPI 接法，
> 与这块 25.4mm S3 板完全不同，不要照抄。D1/D2/D3 未引出，只能用 1-bit。

### 1.6 分区表（`default_8MB.csv`）

| 分区 | 偏移 | 大小 |
|---|---|---|
| nvs | 0x009000 | 20 KB |
| otadata | 0x00E000 | 8 KB |
| app0 | 0x010000 | 3 MB |
| app1 | 0x340000 | 3 MB |
| spiffs | 0x670000 | 1.5 MB |
| coredump | 0x7F0000 | 64 KB |

当前固件约 **1.26 MB**（占 app 分区 37%），OTA 余量充足。

### 1.7 编译开关与硬件对应

| 硬件事实 | PlatformIO | arduino-cli FQBN |
|---|---|---|
| 8 MB flash + default_8MB | `board_build.partitions = default_8MB.csv` | `PartitionScheme=default_8MB` |
| Octal PSRAM | `board_build.arduino.memory_type = qio_opi` | `PSRAM=opi` |
| QIO flash | `board_build.flash_mode = qio` | `FlashMode=qio` |
| 原生 USB CDC | `-D ARDUINO_USB_MODE=1 -D ARDUINO_USB_CDC_ON_BOOT=1` | `USBMode=hwcdc,CDCOnBoot=cdc` |
| 240 MHz | — | `CPUFreq=240` |

### 1.8 原理图 / BOM 原始文件（本机路径）

```
D:\个人文件\透明小电视\25.4mmS3版本嘉立创下单做版文件gerber汇总v2.2\   ← 嘉立创下单版 Gerber
D:\个人文件\透明小电视\最新25.4mm棱镜ESP32-S3主控-版本BOM.xlsx          ← BOM
D:\个人文件\透明小电视\源码\HoloCubic_AIO-main\                        ← 厂商 AIO 源码（仅参考，引脚不同）
D:\个人文件\透明小电视\固件备份\CyberTank-AIO-v3.1.0-完整备份.bin      ← 换固件前的原始整机备份
D:\个人文件\透明小电视\固件备份\fish-v1.1.0\                            ← 出厂原始固件
```

> SD 卡引脚来自用户提供的原理图截屏（SDMMC0_D0=GPIO1 / SDMMC0_SCK=GPIO2 / SDMMC0_CMD=GPIO38），
> 已在实际硬件上挂载验证通过（3773 MB SDHC）。

---

## 2. 当前版本源码（v2.7.1）

### 2.1 架构：单任务 super-loop

没有 FreeRTOS 任务、没有锁。`loop()` 里顺序执行：

```cpp
pollInteraction();   // IMU + 麦克风
pollWebUi();         // WebServer.handleClient() + WiFi 状态机
lv_timer_handler();  // LVGL：鱼缸动画、场景换帧、网页定时刷新
delay(5);
```

启动顺序（`src/main.cpp`）：

```
neopixelWrite(39,0,0,0) → Serial.begin(115200)
→ startSdCard()          没插卡不影响其它功能
→ startDisplay()         背光先保持熄灭，填黑后再 enableBacklight()
→ startWebUi()           开热点 CyberFish-S3 / 尝试连家里 WiFi
→ showSplash()
→ startAquarium()        建鱼对象、加载 NVS、画场景
→ startInteraction()     校准 IMU、启动 I2S
```

代价：**任何阻塞都会卡画面**（OTA 上传时屏幕冻约 13 秒）。好处：没有一处锁。

### 2.2 源文件职责（`src/`，约 9.8 千行含贴图数据）

| 文件 | 行数 | 职责 | 常改的参数位置 |
|---|---|---|---|
| `main.cpp` | 53 | setup / loop | — |
| `display.cpp/.h` | 56 | ST7789 + LVGL 移植 | 引脚在文件顶部 |
| `interaction.cpp/.h` | 321 | IMU 校准、两级震动、倾斜、拍手检测 | 阈值在文件顶部 `MotionAccelSoft` 等 |
| `aquarium.cpp/.h` | 1616 | 鱼群状态机、逐像素渲染、场景、NVS 持久化、统计 | 顶部一堆 `constexpr` |
| `network.cpp/.h` | 564 | WiFi / WebServer / 内嵌 HTML / OTA / 配网状态机 | HTML 在 `R"HTML(...)HTML"` 里 |
| `sdcard.cpp/.h` | 82 | SDMMC 1-bit 挂载 | 引脚在文件顶部 |
| `splash.cpp/.h` | 63 | 开机画面 | — |
| `config.h` | 10 | 版本号、热点 SSID/密码、主机名 | `ProductVersion` 必须和 git tag 一致 |
| `aquarium_fish.h` | 6728 | 8 种鱼贴图 RGB565+A8（约 756 KB） | — |
| `fish_names.h` | 264 | 8 个中文名字 A8 位图（约 3.4 KB） | 改名字需重新渲染 |

### 2.3 关键参数速查

**交互（`interaction.cpp` 顶部）**

| 项 | 值 |
|---|---|
| 轻碰阈值（投喂） | 加速度差 ≥ **0.060 g** 或 角速度 ≥ **20 °/s** |
| 强摇阈值（惊鱼） | 加速度差 ≥ **0.250 g** 或 角速度 ≥ **80 °/s** |
| 静置窗口 | 运动结束 **350 ms** 后才复位重新判级 |
| 倾斜 | 死区 0.065 g，线性映射到 0.355 g，`±1.0`；平滑系数 0.16 |
| 拍手 | 自适应噪声底，瞬态需满足 `peak > max(105, noise*6.5)` 且 `mean > max(4, noise*1.3)` 且 `peak > mean*2.8`，3 秒冷却 |

**养成（`aquarium.cpp` 顶部）**

| 项 | 值 |
|---|---|
| 同屏上限 `MaxFish` | **6**（`aquarium.h` 的 `AquariumMaxFish` 网页共用） |
| 出生 / 满 / 濒死体型 | 0.55 / 1.12 / 0.34 |
| 单颗鱼食 | `+0.012`；一次投喂 4 颗 ≈ +0.048（约 12 次喂满） |
| 饥饿衰减 | 乘性 `growth -= 0.00016 * growth * dt`（满鱼约 124 分钟、幼鱼约 50 分钟到濒死） |
| 濒死宽限 | 90 秒，期间投喂可救回；超时翻肚泛白沉底，受惊也不动 |
| 抢食冷却 | 吃到一颗后 **10 秒**内不追也不吃 |
| 打捞 | 只能网页 `/api/salvage`；死鱼占槽位直到被捞走 |
| 离场规则 | 只有强震惊吓或饿死，平时只在屏幕内游 |

**场景（11 个）**

- 0 海草丛 / 1 珊瑚礁 / 2 沉船 / 3 宝箱 / 4 沙丘 / 5 纯黑 —— 程序化，`LV_EVENT_DRAW_MAIN` 里画，
  确定性哈希 `hashUnit(scene,index)` 生成几何，不占 flash/RAM
- 6 霓虹 / 7 珊瑚礁 / 8 机器人 / 9 布偶熊 / 10 潜水头盔 —— 位图动画，**数据在 SD 卡 `/scenes/*.bin`**

**位图场景文件格式**（小端，`tools/convert_gif.py` 生成）：

```
0   "CFSC"
4   u16 帧数
6   u16 每帧毫秒
8   u16 宽（240）
10  u16 高（240）
12  u32 偏移表[帧数]     相对数据区起点
..  RLE 数据区            每项 3 字节：颜色低、颜色高、连续像素数
```

切场景时整个 `.bin` 一次读进 PSRAM（`SdSceneLimit = 640 KB`），之后换帧只在内存里解 RLE，不再碰卡。

**NVS**

| 命名空间 | key | 内容 |
|---|---|---|
| `fishaq` | `school` | 25 字节：版本(u8)+6×[品种, 状态(0空/1活/2死), 体型u16 千分比] |
| `fishaq` | `scene` | 当前场景 u8 |
| `fishnet` | `ssid` / `pass` | 家里 WiFi 凭据 |

`school` 用脏标记 + 60 秒限流写入，饿死/打捞即时写。**改 `SchoolVersion` 必须升 MAJOR 并写迁移。**

### 2.4 HTTP 接口（`network.cpp`）

除 `/api/update` 外全部 GET，返回 JSON。

| 接口 | 作用 |
|---|---|
| `/` | 控制网页（内嵌 flash，约 4 KB） |
| `/api/status` | 状态：`fish`、`dead`、`scene`、`sd`、`sdUsed`、`sdTotal`、`food`、`bubbles`、`feeding`、`fps`、`grow[]`、`sta`、`wstate`、`wmsg`、`rssi`、`ssid`、`ip`、`heap`、`up`、`ver` |
| `/api/feed` / `/api/scare` / `/api/clear` / `/api/release` | 投食 / 惊吓 / 清空 / 放一条鱼 |
| `/api/salvage` | 打捞死鱼 |
| `/api/scene?v=N` | 切场景 0–10 |
| `/api/sd` | SD 卡状态 + `/scenes` 文件列表 |
| `/api/wifi?ssid=&pass=` | 保存并连接家里 WiFi（空串清除） |
| `/api/wifistate` | 配网状态：`state` 0 空闲/1 连接中/2 已连/3 失败，`msg`、`ip`、`rssi` |
| `/api/reboot` | 重启 |
| `/api/debug/starve` | **测试入口**：让一条活鱼 6 秒内饿死（正式版可删） |
| `/api/update` | **POST** multipart 字段 `firmware`，OTA 升级 |

---

## 3. 编译

### 3.1 工具链（本机实测路径）

```
Arduino IDE 2.x 自带的 arduino-cli：
 C:\Users\CLT-035\AppData\Local\Microsoft\WinGet\Packages\
   ArduinoSA.IDE.stable_Microsoft.Winget.Source_8wekyb3d8bbwe\
   resources\app\lib\backend\resources\arduino-cli.exe

ESP32 核心（国内镜像版 2.0.17-cn）：
 C:\Users\CLT-035\AppData\Local\Arduino15\packages\esp32\hardware\esp32\2.0.17-cn
```

依赖库：`lib/lvgl-8.4.0`、`lib/Arduino_GFX-1.4.7`（已内联在仓库）。

### 3.2 目录准备（必须做）

**项目路径含中文，arduino-cli 会找不到头文件**，先拷到纯英文路径：

```
D:\tmpfw\fish25\fish25.ino      ← 空的，只放一行注释（setup/loop 在 src/main.cpp）
D:\tmpfw\fish25\src\            ← 项目 src 全拷
D:\tmpfw\libs\lvgl-8.4.0\
D:\tmpfw\libs\Arduino_GFX-1.4.7\
D:\tmpfw\libs\lv_conf.h         ← 从 lvgl-8.4.0\lv_conf.h 复制一份放这里（位置很关键）
```

`lv_conf.h` 必须在 `libs/` 下（lvgl 文件夹旁边）：LVGL 的 `lv_conf_internal.h` 按 `../../lv_conf.h` 找。

### 3.3 编译命令

```bash
CLI="/c/Users/CLT-035/AppData/Local/Microsoft/WinGet/Packages/ArduinoSA.IDE.stable_Microsoft.Winget.Source_8wekyb3d8bbwe/resources/app/lib/backend/resources/arduino-cli.exe"
FQBN="esp32:esp32:esp32s3:USBMode=hwcdc,CDCOnBoot=cdc,FlashSize=8M,PartitionScheme=default_8MB,PSRAM=opi,FlashMode=qio,CPUFreq=240,DebugLevel=none,UploadSpeed=921600"

"$CLI" compile --jobs 2 --fqbn "$FQBN" \
  --libraries "D:/tmpfw/libs" --output-dir "D:/tmpfw/out" "D:/tmpfw/fish25"
```

产物：`D:/tmpfw/out/fish25.ino.bin`（以及 `.bootloader.bin`、`.partitions.bin`）。

- 增量编译 25–70 秒；改了 `lv_conf.h` 会 LVGL 全量重编（约 6 分钟）
- **并发编译偶发管道死锁**（`cc1plus` 在但 CPU 0）：杀掉 `arduino-cli`/`cc1plus`，用 `--jobs 1~3`，外面套 `timeout 900`
- **不要中途 Ctrl-C / 强杀编译**，会让缓存失效、下次全量重编
- 最新构建占用：Flash **1,260,553 B (37%)**，RAM **114,828 B (35%)**

### 3.4 PlatformIO

`platformio.ini` 已配好 `esp32-s3-wroom-1-n8r8`，但**未在 8 MB 模组上实测**，仅作备选：
`pio run -e esp32-s3-wroom-1-n8r8`。

---

## 4. 烧录

### 4.1 方式 A：WiFi OTA（日常推荐）

设备连上局域网后：

- 网页：打开设备控制台 → 底部「固件升级」→ 选 `fish-vX.Y.Z-app.bin` → 上传并升级（有进度条，完成后自动重启）
- 命令行：

```bash
curl -m 300 -F "firmware=@D:/tmpfw/out/fish25.ino.bin" http://<设备IP>/api/update
```

注意：
- **只传 app bin**（约 1.26 MB），不要传 full.bin
- 上传时屏幕冻结约 13 秒，属正常
- 失败不变砖：`Update.end(true)` 成功前不会切启动分区
- **链路差时 OTA 会卡死**（上传中断，WebServer 卡在等分片，HTTP 全超时、ping 通）：
  只能断电重启（仍是旧固件），改用 USB 烧录

### 4.2 方式 B：USB 烧录（兜底）

**单文件整机镜像**（`release/fish-v2.7.1-full.bin`，含 bootloader + 分区表 + boot_app0 + app，从 0x0 写）：

```bash
cd "D:/个人文件/透明小电视"
./esptool.exe --chip esp32s3 --port COM3 --before usb_reset --baud 460800 \
  write_flash 0x0 "D:/个人文件/透明小电视/赛博养鱼/fish-25.4mm/release/fish-v2.7.1-full.bin"
```

**分片烧录**（源码编出来的产物）：

```bash
./esptool.exe --chip esp32s3 --port COM3 --before usb_reset --baud 460800 write_flash \
  0x0     "D:/tmpfw/out/fish25.ino.bootloader.bin" \
  0x8000  "D:/tmpfw/out/fish25.ino.partitions.bin" \
  0xe000  "C:/Users/CLT-035/AppData/Local/Arduino15/packages/esp32/hardware/esp32/2.0.17-cn/tools/partitions/boot_app0.bin" \
  0x10000 "D:/tmpfw/out/fish25.ino.bin"
```

**不要加 `--flash_size` / `--flash_mode` / `--flash_freq`**，加了反而报
`Unable to verify flash chip connection`。写 `boot_app0` 会把 otadata 重置回 app0，
所以 USB 烧录永远能覆盖 OTA 的结果，是可靠回滚手段。

### 4.3 USB-JTAG 卡死时的救命命令（高频坑）

反复烧录后 esptool 常卡在 `Changing baud rate` 或 `Unable to verify flash chip connection`。
换波特率/换复位方式都没用。**加 `--no-stub` 走 ROM 烧录即可**（已验证）：

```bash
./esptool.exe --chip esp32s3 --port COM3 --before usb_reset \
  --no-stub --baud 460800 write_flash \
  0x0     release/bootloader.bin \
  0x8000  release/partitions.bin \
  0xe000  <boot_app0.bin> \
  0x10000 release/fish-v2.7.1-app.bin
```

先测 ROM 通路：`--no-stub --baud 115200 flash_id`（正常输出 Device: 4017 / flash 8MB）。
实测 1.17 MB 约 82 秒（ROM 模式不支持压缩，比 stub 9 秒慢但稳定）。
顺序：普通 stub → 卡住换 `--no-stub` → 还不行才物理插拔 USB。

### 4.4 首次开机 / 配网

1. 手机搜热点 **`CyberFish-S3`**，密码 **`12345678`**
2. 浏览器开 `http://192.168.4.1`（DNS 劫持，任意网址都会跳过来）
3. 「连接家里 WiFi」填 SSID / 密码 → 保存并连接 → 弹窗显示进度，成功会给出设备 IP 与 RSSI
4. 之后手机切回家用 WiFi，用那个 IP 访问控制台
5. 热点永不关闭，家里 WiFi 出问题仍可连热点进后台

### 4.5 SD 卡准备（位图场景需要）

- 格式化 **FAT32**（`SD_MMC.begin` 不会替你格式化；32 GB 以上 Windows 只给 exFAT，需 guiformat/Rufus）
- 把 `release/scenes/*.bin` 拷到卡的 `/scenes/` 目录，插回设备**断电重启**
- 没插卡不影响主功能，只是场景 6–10 黑底

---

## 5. 工具与脚本

| 工具 | 路径 / 获取 | 用途 |
|---|---|---|
| esptool.exe | `D:\个人文件\透明小电视\esptool.exe` | USB 烧录 / 读 flash |
| arduino-cli | Arduino IDE 2.x 自带（见 3.1） | 编译 |
| ESP32 core | `2.0.17-cn`（Arduino15 下） | 编译 |
| Python 3 + Pillow | 系统 Python；`pip install pillow` | 跑 `tools/*.py`、处理图像 |
| git | 系统 | 版本管理（仓库已配 SSH key） |

仓库自带脚本：

```bash
# 1) GIF / JPG 帧 → SD 卡场景文件（240×240 RGB565 RLE，含头部）
python tools/convert_gif.py 输入.gif release/scenes/名字.bin --ms 170
#    也可输出 .h：python tools/convert_gif.py in.gif src/scene_x.h SceneX --ms 170

# 2) 发版：同步 ProductVersion + 插 CHANGELOG 骨架 + commit + tag
python tools/release.py 2.8.0 "标题"

# 3) 建 GitHub Release 并上传附件（需 GITHUB_TOKEN，Fine-grained: Contents R/W）
python tools/publish_release.py v2.8.0
```

**加一个新位图场景的步骤**：
1. `convert_gif.py` 生成 `.bin` → 拷到卡 `/scenes/`
2. `src/aquarium.cpp`：`SceneId` 枚举 `Count` 前加一项、`SdScenes[]` 加一行
3. `src/aquarium.h`：`AquariumSceneCount` +1
4. `src/network.cpp`：网页 `SCENES` 数组加一项
5. 编译烧录

---

## 6. 必须知道的坑（都踩过）

1. **中文路径不能直接编译** → 先拷 `D:\tmpfw\`
2. **`lv_conf.h` 放 `libs/` 下**（lvgl 旁边），不是 lvgl 里面
3. **投食条件不能加 `!input.moving`**，否则轻碰投喂永远失效
4. **`MaxSpriteSpan` 必须随 `MaxScale` 放大**，否则鱼长大包围盒溢出共享绘制缓冲（花屏）
5. **名字对象必须在鱼对象之后创建**，否则 z 序被盖
6. **场景切回时必须 `lv_obj_invalidate(screen)` 整屏重绘**，否则旧场景残留
7. **位图场景每帧读卡会掉帧**（机器人 18 fps）→ 必须整场景缓存进 PSRAM（已做，回到 24–28）
8. **配网成功≠连上**：`WiFi.begin()` 异步，靠 `wifiState` 状态机轮询判定
9. **`lv_img_dsc_t` 用顺序聚合初始化**，不要 designated initializer
10. **arduino-cli 并发会死锁**：`--jobs 1~3` + `timeout 900`，绝不中途强杀
11. **`/api/debug/starve` 是测试入口**，正式发布可删（网页页脚那行小字也在 `network.cpp`）
12. **SD 卡必须 FAT32**；场景文件上限 640 KB（`SdSceneLimit`）

---

## 7. 版本状态与未决问题

版本记录（详见 `CHANGELOG.md`）：

| 版本 | 关键点 |
|---|---|
| v1.1.0 | 厂商原始固件（3 条鱼、无 WiFi） |
| v1.2–v1.5 | WiFi/网页后台、8 品种、6 条鱼、中文名字 |
| v1.6–v2.0 | 生长/饥饿/死亡、震动分级、NVS 持久化 |
| v2.1–v2.3 | 死鱼翻肚沉底 + 打捞、WiFi OTA、全场抢食 + 10 秒冷却 |
| v2.4–v2.6 | 6 个程序化场景、2 个位图场景（flash 内 RLE）、像素归一化配色修正 |
| **v2.7.0** | **位图场景迁 SD 卡（SDMMC 1-bit）+ 机器人/布偶熊/潜水头盔 + 整场景缓存** |
| **v2.7.1** | **配网弹窗反馈（`/api/wifistate`）** |

产物：`release/` 下 v2.7.1 的 `app.bin`、`full.bin`、`bootloader.bin`、`partitions.bin`、
`scenes/`（5 个场景 bin）；历史版本在 `D:\个人文件\透明小电视\固件备份\`。

**交接时的已知待办 / 未决问题**

1. **配网后掉线（待排查）**：v2.7.1 弹窗提示连接成功并返回 IP，但随后在局域网
   `10.52.24.0/24` 扫不到设备 MAC（`68-ee-8f-47-3f-24`）。需现场连热点 `192.168.4.1`
   看 WiFi 卡片状态行、抓串口日志定位是 AP+STA 掉线还是路由器侧问题。
2. **v2.7.0 / v2.7.1 还没有打 git tag 和 GitHub Release**（最新 Release 仍是 v2.6.0）。
3. `docs/DEVELOPMENT.md` 第 13 节列了一些演进方向（可调鱼数、新鱼种、可调曲线等）。
4. PlatformIO 构建路径未实测。
5. `/api/debug/starve` 测试入口仍在。

---

*接手开发建议先读 `docs/DEVELOPMENT.md` 第 4、8、12 节，这三节信息密度最高。*
