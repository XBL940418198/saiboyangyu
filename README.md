# 赛博养鱼 · Cyber Fish

> 把一台透明小电视改成电子鱼缸。ESP32-S3 + 240×240 圆角屏，6 条手绘像素鱼在水草间巡游，
> 可以投喂、养大、饿死、打捞，手机连 WiFi 就能进控制台。

<p align="left">
  <img alt="platform" src="https://img.shields.io/badge/platform-ESP32--S3-blue">
  <img alt="framework" src="https://img.shields.io/badge/framework-Arduino-informational">
  <img alt="gui" src="https://img.shields.io/badge/GUI-LVGL%208.4-success">
  <img alt="license" src="https://img.shields.io/badge/license-MIT-green">
</p>

---

<p align="center">
  <img src="docs/images/device.jpg" width="380" alt="设备实拍：透明立方体里的鱼，底部是珊瑚礁场景">
</p>

## 它是什么

一块 240×240 的黑底小屏，里面养着鱼。不是屏保，是真的要喂——不喂会饿死，
饿死了会翻着肚皮沉在缸底，只能拿手机捞走。捞走的位置过一会儿会有新鱼游进来。

硬件是 HoloCubic S3（透明小电视）那一套：ESP32-S3 + ST7789 圆角屏 + 六轴 IMU + MEMS 麦克风。
整套代码自包含，除了 LVGL 和 Arduino_GFX 不依赖任何东西，也不连任何云服务。

> 本项目基于 **QQ 群 `927298543` 群主**分享的原始固件二次开发，渲染管线与鱼贴图来自他的工作。
> 详见文末[来源与致谢](#来源与致谢)。

## 特性

**鱼**

- 同屏 6 条，8 个品种（4 张原创贴图 + 4 个色相变体），每条有自己的中文名字
- 名字的亮度就是血量：越饿越暗，饿到极限只剩 43% 亮度
- 逐像素透视变形渲染，转身时做双面混合，不是简单翻转贴图

**养成**

| 行为 | 效果 |
|---|---|
| 投喂 | 全场抢食，每颗鱼食 +1.5% 体型，一次投喂约 +6% |
| 抢到一颗 | 该鱼进入 10 秒冷却，期间不抢也不吃 |
| 饥饿 | 乘性衰减，越大掉得越快：满鱼约 124 分钟到濒死，幼鱼约 50 分钟 |
| 濒死 | 90 秒宽限期，期间投喂可以完全救回 |
| 饿死 | 翻肚、泛白、沉底、完全静止，占用槽位直到被捞走 |

**交互**

- 桌面轻碰（0.06 g / 20 °/s）→ 投食
- 明显摇晃（0.25 g / 80 °/s）→ 所有鱼受惊逃出屏幕
- 拍手或响指 → 投食（I2S 麦克风，自适应噪声底 + 双阈值）

两级震动识别的阈值是实测校准的：静置噪声只有 0.001 g / 0.5–4.2 °/s，
所以日常走动、空调震动不会误触发。

**场景**（11 个，网页一键切换，选择跨重启保持）

| # | 场景 | 实现 |
|---|---|---|
| 0 | 海草丛 | 程序化，9 株细叶随水流摆动 |
| 1 | 珊瑚礁 | 程序化，沙地 + 岩石 + 5 丛珊瑚 |
| 2 | 沉船 | 程序化，梯形船体 + 断桅 + 舷窗 |
| 3 | 宝箱 | 程序化，箱体 + 锁扣 + 散落金币 |
| 4 | 沙丘 | 程序化，3 层弧形沙丘 + 卵石 |
| 5 | 纯黑 | 什么都不画 |
| 6 | 霓虹 | 位图，SD 卡 `/scenes/neon.bin` |
| 7 | 珊瑚礁动画 | 8 帧循环，`reef.bin` |
| 8 | 机器人 | 8 帧循环，`robot.bin` |
| 9 | 布偶熊 | 8 帧循环，`bear.bin` |
| 10 | 潜水头盔 | 8 帧循环，`helmet.bin` |

程序化场景的几何用**确定性哈希**生成，不存数组、不占 RAM。位图场景的数据**不占 flash**，
全部放在 SD 卡上：切场景时整个文件一次读进 PSRAM，之后换帧只做内存解码。
没插卡时位图场景显示黑底，其它功能不受影响。

**控制台**

WiFi 网页控制台（内嵌在 flash 里，不依赖外网）：状态面板、投喂、惊吓、放鱼、清空、
打捞死鱼、11 个场景切换、SD 卡状态、WiFi 配网、固件 OTA 升级、重启。

<p align="center">
  <img src="docs/images/console.png" width="320" alt="网页控制台">
</p>

## 硬件

| 部件 | 型号 | 备注 |
|---|---|---|
| 主控 | ESP32-S3R8 | 片内 8 MB Octal PSRAM |
| Flash | W25Q64JV | 8 MB，N8R8 级 |
| 屏幕 | ST7789 1.33" | 240×240，SPI 80 MHz |
| IMU | QMI8658A | I2C，±4g / ±512 °/s |
| 麦克风 | ICS-43434 | I2S MEMS |
| LED | WS2812B-4020 | 上电熄灭 |

引脚定义见 [docs/HARDWARE.md](docs/HARDWARE.md)。

## 快速开始

### 编译

**方式一：PlatformIO**（`platformio.ini` 已配好）

```bash
pio run -e esp32-s3-wroom-1-n8r8
```

**方式二：arduino-cli**

```bash
arduino-cli compile \
  --fqbn "esp32:esp32:esp32s3:USBMode=hwcdc,CDCOnBoot=cdc,FlashSize=8M,PartitionScheme=default_8MB,PSRAM=opi,FlashMode=qio,CPUFreq=240,DebugLevel=none" \
  --libraries ./lib \
  .
```

> `arduino-cli` 对含中文的路径会找不到头文件，目录名有中文时先把 `src/` 和 `lib/`
> 拷到纯英文路径再编译。分区必须是 `default_8MB.csv`（app0/app1 各 3 MB，OTA 需要）。

### 烧录

```bash
esptool.py --chip esp32s3 --port COM3 --before usb_reset --baud 460800 \
  write_flash \
  0x0     bootloader.bin \
  0x8000  partitions.bin \
  0xe000  boot_app0.bin \
  0x10000 fish-app.bin
```

或者直接烧 `release/` 里的成品：

```bash
esptool.py --chip esp32s3 --port COM3 --before usb_reset \
  write_flash 0x0 release/fish-v2.7.1-full.bin
```

后续升级可以用网页 OTA，不用再接线。USB 烧录遇到
`Changing baud rate` / `Unable to verify flash chip connection` 卡住时，
加 `--no-stub` 走 ROM 模式即可（见 docs/DEVELOPMENT.md 第 8 节）。

### 首次开机

1. 手机会搜到 WiFi 热点 **`CyberFish-S3`**，密码 `12345678`
2. 连上后浏览器打开 `http://192.168.4.1`（任意网址都会跳过来）
3. 在「连接家里 WiFi」里填家里 SSID 和密码，保存
4. 之后用设备在局域网里的 IP 访问同一个控制台

> 热点不会关闭，家里 WiFi 出问题时仍可连热点进后台。

## 网页接口

除 `/api/update` 外全部 GET，返回 JSON。

| 接口 | 作用 |
|---|---|
| `/api/status` | 鱼数、死鱼数、体型、帧率、场景、SD 卡、IP、内存、版本 |
| `/api/feed` | 投食（掉 4 颗） |
| `/api/scare` | 惊吓，所有鱼逃出屏幕 |
| `/api/clear` · `/api/release` | 清空鱼缸 / 放一条鱼 |
| `/api/salvage` | 打捞饿死的鱼 |
| `/api/scene?v=N` | 切换场景 0–10 |
| `/api/sd` | SD 卡状态与 `/scenes` 文件列表 |
| `/api/wifi?ssid=&pass=` | 保存 WiFi（空串=清除） |
| `/api/wifistate` | 配网状态：连接中 / 成功（IP、RSSI）/ 失败（原因） |
| `/api/reboot` | 重启 |
| `/api/update` | **POST** multipart 字段 `firmware`，OTA 升级 |

## 目录结构

```
├── src/
│   ├── main.cpp            setup / loop
│   ├── display.cpp         ST7789 + LVGL 移植
│   ├── interaction.cpp     IMU 校准与两级震动识别、麦克风拍手检测
│   ├── aquarium.cpp        核心：鱼群状态机、逐像素渲染、场景、持久化
│   ├── network.cpp         WiFi / WebServer / 内嵌网页 / OTA
│   ├── splash.cpp          开机画面
│   ├── aquarium_fish.h     8 种鱼贴图（RGB565 + A8）
│   ├── fish_names.h        8 个中文名字位图
│   └── sdcard.cpp          SDMMC 1-bit 挂载
├── lib/                    LVGL 8.4.0 + Arduino_GFX 1.4.7
├── docs/
│   ├── HARDWARE.md         引脚与 BOM
│   ├── DEVELOPMENT.md      架构、玩法参数、编译烧录踩坑
│   ├── RELEASING.md        版本规则、回归清单、发布流程
│   ├── releases/           各版本发布说明
│   └── images/             实拍与控制台截图
├── tools/
│   ├── convert_gif.py      GIF/帧序列 → 240×240 RLE 场景 .bin
│   ├── release.py          发布助手：同步版本号 + 写 CHANGELOG + 打 tag
│   └── publish_release.py  创建 GitHub Release 并上传固件附件
├── release/
│   ├── fish-vX.Y.Z-*.bin   可直接烧录的成品固件
│   └── scenes/             位图场景 .bin，拷到卡的 /scenes/
└── CHANGELOG.md
```

## 设计上值得一提的几处

- **单任务架构**：LVGL 绘制、WebServer、IMU 采样全在 `loop()` 里跑。代价是任何阻塞都会卡画面
  （OTA 上传时屏幕会冻 13 秒），好处是没有一处锁。
- **逐像素变形**：每条鱼根据朝向做透视压缩 + 剪切，转身时新旧两侧按比例混合，
  所以鱼不是「翻转的贴图」，而是有体积感的。
- **共用绘制缓冲**：6 条鱼共用一块 PSRAM 画布，谁画谁用，省下 5 块缓冲的内存。
- **中文名字不用字库**：整套 CJK 字体要几百 KB，8 个名字转成 15 px 位图只要 3.4 KB。
- **确定性哈希生成场景**：水草、珊瑚、沙丘的几何由 `hash(scene, index)` 算出来，
  不占 flash 也不占 RAM，改一个常量就能换布局。

更多实现细节、参数表和踩坑记录见 [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md)。

## 已知限制

- 屏幕刷新上限约 30 fps（LVGL 定时器 33 ms），实测 25–28 fps
- WiFi 链路波动大时 OTA 可能中断；中断不会变砖（启动分区不切换），但需要断电重启
- 生长进度最多丢 1 分钟（NVS 写入做了 60 秒限流）
- 一次投喂固定 4 颗鱼食，不支持撒更多
- **PlatformIO 构建路径沿用项目自带配置，未在 8 MB 模组上实测**；已实测通过的是
  上面 arduino-cli 那条命令（ESP32 core 2.0.17 + ESP32-S3 N8R8）

## 许可证

代码采用 **MIT**，见 [LICENSE](LICENSE)。

## 来源与致谢

**本项目的原始固件由 QQ 群 `927298543` 的群主提供。**

鱼缸的渲染管线、鱼的贴图、传感器交互的原始实现，都来自他分享的那份 HoloCubic S3 固件。
本仓库是在那份代码基础上二次开发出来的——没有他愿意把东西拿出来分享，就不会有这个项目。

特此感谢。

## 第三方组件

- [LVGL 8.4.0](https://github.com/lvgl/lvgl) — MIT
- [Arduino_GFX 1.4.7](https://github.com/moononournation/Arduino_GFX) — BSD

## 关于美术资源

- **鱼的原始贴图由上述群主提供**；其中 4 个色相变体（小绿 / 小青 / 小紫 / 小粉）是在原图基础上
  做 HSV 色相旋转得到的
- 程序化场景、位图背景转换、场景系统、养成与死亡机制、网页控制台与 OTA 为本项目新增
- 中文名字位图由系统字体渲染成 15 px 点阵，仓库**不包含任何字体文件**
- 位图场景文件放在 `release/scenes/`，拷到卡的 `/scenes/` 目录即可使用
- 位图场景（霓虹 / 珊瑚礁动画）来源于 AI 生成的素材图，经缩放、调色与压缩处理

## 免责与更正

如果你是本项目某部分资源的权利人，认为这里的处理方式不妥——无论是署名方式、授权条款，
还是希望某部分资源从仓库中移除——请提 issue 说明，会立刻按你的意愿调整或删除。

开源这件事上，尊重原创者的意愿比把代码放出去更重要。

