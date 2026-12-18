# Cyber Fish 赛博养鱼 — 项目交接文档

> 面向接手继续开发的模型/工程师。读完这一份就应掌握全部必要信息。
> 最后更新：2026-12-10，对应固件 **v2.6.0**

---

## 1. 这是什么

一台桌面透明小电视（HoloCubic S3）改成的电子鱼缸。240×240 圆角方屏，纯黑背景，6 条手绘像素鱼在水草间游动，头顶有中文名字。可以投喂、可以养大、会饿瘦、会饿死翻肚，死了要用手机捞走。手机连 WiFi 就能进后台控制。

**代码全部自包含**，除了 LVGL 和 Arduino_GFX 两个库，不依赖任何云服务。

**来源**：原始固件由 **QQ 群 `927298543` 的群主**提供，本仓库是在那份代码基础上二次开发的。
原始渲染管线、鱼贴图、传感器交互的初始实现都来自他的工作。二次开发新增的部分见第 6 节版本记录。

---

## 2. 硬件参数

### 2.1 主控

| 项 | 值 |
|---|---|
| 模组 | ESP32-S3-WROOM-1 **N8R8**（8MB Flash + 8MB OPI PSRAM） |
| MAC | `68:EE:8F:47:3F:24` |
| 芯片版本 | ESP32-S3 rev v0.2 |
| 板型 | HoloCubic S3（透明小电视） |
| USB | 原生 USB-Serial-JTAG（VID_303A / PID_1001），**不是 CH340** |
| 串口 | `COM3`，115200 |

### 2.2 屏幕

| 项 | 值 |
|---|---|
| 驱动 IC | **ST7789** |
| 分辨率 | 240 × 240 |
| 接口 | SPI，80 MHz |
| SCK | GPIO **41** |
| MOSI | GPIO **42** |
| DC | GPIO **40** |
| RST | GPIO **45** |
| 背光 BL | GPIO **46**（**低电平点亮**，上电先拉高保持黑屏，初始化完再拉低） |
| MADCTL | `ST7789_MADCTL_MX \| ST7789_MADCTL_RGB`（水平镜像 + RGB 顺序，匹配贴膜方向） |
| 显存策略 | LVGL 单缓冲，**240 × 30 行**在内部 RAM（不是整屏，省内存） |

### 2.3 六轴 IMU

| 项 | 值 |
|---|---|
| 型号 | **QMI8658** |
| 总线 | I2C，SDA GPIO **17**，SCL GPIO **18**，400 kHz |
| 地址 | `0x6a` 或 `0x6b`（代码里两个都试，读 WHO_AM_I == 0x05 判定） |
| 量程 | 加速度 ±4g（8192 LSB/g）、陀螺 ±512°/s（64 LSB/°/s） |
| 输出速率 | 125 Hz |
| 初始化寄存器 | `0x02=0x60`（CTRL1）、`0x03=0x16`（CTRL2）、`0x04=0x46`（CTRL3）、`0x08=0x03`（CTRL8 使能） |
| 数据读取 | 从 `0x35` 连续读 12 字节（acc XYZ + gyro XYZ，小端 int16） |

### 2.4 麦克风

| 项 | 值 |
|---|---|
| 接口 | I2S，**I2S_NUM_1**，仅接收 |
| 采样率 | 22050 Hz |
| 位宽 | 32 bit（实际取高 16 位） |
| BCLK | GPIO **21** |
| WS / LRCLK | GPIO **47** |
| DIN | GPIO **48** |
| 缓冲 | 8 个 DMA buffer × 128 帧 |

### 2.5 板载 LED

| 项 | 值 |
|---|---|
| WS2812 | GPIO **39** |
| 用法 | 上电第一件事写 RGB(0,0,0)，因为软复位后它会保留上次颜色 |

---

## 3. 软件架构

### 3.1 技术栈

- **Arduino framework**（不是 ESP-IDF 原生）
- **LVGL 8.4.0**（`lib/lvgl-8.4.0`），`LV_COLOR_DEPTH=16`，`LV_COLOR_16_SWAP=0`
- **Arduino_GFX 1.4.7**（`lib/Arduino_GFX-1.4.7`）
- ESP32 Arduino core **2.0.17**

### 3.2 任务模型（关键）

**单任务，全在 `loop()` 里跑**：

```cpp
void loop() {
    if (aquariumReady) {
        pollInteraction();   // IMU + 麦克风
        pollWebUi();         // WebServer.handleClient()
        lv_timer_handler();  // LVGL 刷新
    }
    delay(5);
}
```

没有 FreeRTOS 任务、没有互斥锁。**任何耗时的阻塞操作都会卡住画面**——OTA 上传时屏幕冻结 13 秒就是这个原因。

鱼缸动画由 LVGL 的 `lv_timer`（33 ms 周期，约 30 fps 上限）驱动，回调是 `swim()`。

### 3.3 模块职责

| 文件 | 行数 | 职责 |
|---|---|---|
| `main.cpp` | 49 | setup/loop，启动顺序 |
| `display.cpp` | 56 | ST7789 初始化 + LVGL 移植（flush 回调） |
| `interaction.cpp` | 321 | IMU 读取/校准/震动分级、麦克风拍手检测 |
| `aquarium.cpp` | **1198** | 核心：鱼群状态机、逐像素渲染、水草、NVS 持久化 |
| `aquarium_fish.h` | 6728 | 8 种鱼的贴图数据（RGB565 + 8bit alpha，每像素 3 字节） |
| `fish_names.h` | 264 | 8 个中文名字的 A8 alpha 位图（15px 微软雅黑） |
| `network.cpp` | 368 | WiFi AP/STA、WebServer、所有 HTTP 接口、内嵌网页 |
| `splash.cpp` | 63 | 开机画面（2.2 秒） |
| `config.h` | 10 | 产品名/版本/热点名 |

### 3.4 启动顺序（`main.cpp`）

```
1. neopixelWrite(39,0,0,0)     先灭 LED
2. Serial.begin(115200)
3. startDisplay()              黑屏初始化（背光仍关）
4. enableBacklight()           初始化完才点亮，避免白屏闪
5. startWebUi()                先起 WiFi（AP 立即可用）
6. showSplash()                2.2 秒开机画
7. startAquarium()             建鱼缸：从 NVS 恢复鱼群，失败则新建
8. startInteraction()          IMU 校准 + 麦克风
```

---

## 4. 陀螺仪与麦克风控制参数

### 4.1 IMU 校准

上电后采集 **24 个样本**，样本需满足：
- `|加速度模长 - 1g| < 0.16g`
- `|陀螺仪向量| < 18°/s`

合格样本做滑动平均，得到 `restAccel`（重力基准）和 `gyroBias`（零偏）。校准期间不响应任何动作。

日志每 200 ms 输出一行 `[IMU]`，`cal=24/24` 表示完成。

### 4.2 震动分级（**两级，这是核心交互**）

代码位置：`interaction.cpp` 的 `pollImu()`

| 阈值 | 加速度 | 角速度 | 触发 |
|---|---|---|---|
| 软（轻碰桌面） | **0.060 g** | **20 °/s** | `input.feed = true` → 投食 |
| 硬（明显摇晃） | **0.250 g** | **80 °/s** | `input.shake = true` → 惊鱼逃跑 |

**静置实测噪声**：`deltaPeak = 0.001 g`、`gyroPeak = 0.5–4.2 °/s`。
所以软阈值有 **60 倍**（加速度）/ **5 倍**（角速度）余量，空调、脚步、旁边走动都不会误触发。

其他参数：
- `MotionQuietMs = 350` — 最后一次动作后 350 ms 才认为静止
- `hardFired` 标志 — 一次晃动中硬触发只报一次；静止后复位，下次重新判级
- 判定方式：把当前加速度向量和**上一次触发时的参考向量**比距离，每次触发后更新参考，所以缓慢倾斜不会被当成震动（倾斜走另一条通道）

### 4.3 倾斜控制

- 死区 `0.065 g`，满量程 `0.29 g`，输出夹在 ±1
- 低通系数 `0.16`，驱动鱼食横向漂移

### 4.4 麦克风拍手检测

代码位置：`SoundTrigger::scan()`

判定条件（三个必须同时满足）：
```
peak > max(105, noise * 6.5)
mean > max(4.0, noise * 1.3)
peak > mean * 2.8
```
- `noise` 是自适应底噪，下降快（0.028）、上升慢（0.007）
- 需要 `quiet` 状态（上一块是安静的），避免持续噪声反复触发
- **冷却 2.3 秒**
- **机身移动期间完全跳过**（`handling` 参数）

### 4.5 一个容易踩的坑

`aquarium.cpp` 里投食条件是 `input.feed && returnDelay <= 0`，**不能加 `!input.moving`**。
因为轻碰本身会把 `input.moving` 置真，加了就永远喂不进去。麦克风那边不受影响，因为它本来就在 moving 时直接返回。

---

## 5. 赛博养鱼玩法机制

### 5.1 鱼群

| 参数 | 值 | 位置 |
|---|---|---|
| 同屏上限 | **6 条** | `AquariumMaxFish`（`aquarium.h`） |
| 品种数 | **8 种** | `FishStyles[]` |
| 出生态 | 全部相同（0.55） | `StartScale` |
| 满体型 | 1.12 | `MaxScale` |
| 饿死阈值 | 0.34 | `StarveScale` |

**8 个品种** = 4 张原创贴图 + 4 个色相变体（用 Python 把原图 HSV 色相旋转生成，白条纹和黑斑保留，只换配色）：

| 名字 | 色相 | 来源 |
|---|---|---|
| 小橙 | 22° | orangeClownfish（原创） |
| 小黄 | 53° | lemonYellowTang（原创） |
| 小绿 | 122° | emeraldTang（黄吊 +70° 变体） |
| 小蓝 | 220° | regalBlueTang（原创） |
| 小青 | 233° | tealGramma（紫黄草莓 -120° 变体） |
| 小紫 | 310° | violetBlueTang（蓝吊 +90° 变体） |
| 小粉 | 337° | roseClownfish（橙小丑 +315° 变体） |
| 小红 | 353° | royalGramma（原创） |

名字按**实测主色调**匹配，不是随便起的。

### 5.2 生长

```
每吃一颗鱼食 ：growth += 0.012
一次投喂 4 颗 ：+0.048（约 6 个百分点的显示值）
从出生长到满 ：约 12 次投喂
```

单次投喂几乎看不出变化（一条 33 px 高的鱼只长 2 px），这是刻意设计的——避免"喂一次就变大"的突兀感。

### 5.3 抢食与冷却（v2.3.0）

**一次投喂 = 全场抢食。** `swim()` 把同一个 `food` 指针传给**所有**鱼的 `updateFish`，所以屏幕里每一条鱼都会转向、加速、聚过来。

**吃到一颗就进入 10 秒冷却**（`FoodCooldownSeconds`）：
- `updateFish` 里冷却中会把 `food` 参数置空 → 不追食、恢复正常游动
- `moveParticles` 里冷却中的鱼直接被跳过 → 嘴碰到也吃不进去
- 冷却时间会在每帧递减

效果：一次投喂的 4 颗鱼食会**分散到最多 4 条不同的鱼**，而不是被一条鱼独吞。

实测（6 条鱼，连喂两次）：
```
基线              [27, 27, 27, 61, 26, 38]
第一批（0/3/4/5 吃到）[29, 27, 27, 63, 27, 39]
4 秒后第二批        [29, 29, 29, 63, 27, 39]  ← 只有没吃过的 1/2 号来抢
```

> `aquarium.feedingFish` 现在只用来决定**投食落点**（选最近的鱼上方），不再控制谁能吃。

### 5.4 饥饿

**乘性衰减**，体型越大掉得越快：

```cpp
growth -= 0.00016f * growth * dt
```

| 起始体型 | 饿到濒死 |
|---|---|
| 满鱼 1.12 | ≈ 124 分钟 |
| 刚出生 0.55 | ≈ 50 分钟 |

刻意做成"小鱼皮实、大鱼娇贵"，养大是有成本的。

### 5.5 濒死与死亡

1. `growth` 掉到 0.34 → 进入**濒死期 90 秒**
2. 这 90 秒内投喂可以**完全救回**（`growth` 回升，`starveTime` 和 `fade` 一起复位）
3. 90 秒过后 → `state = Dead`

**死亡表现**（v2.1.1 起，不再淡出消失）：
- **翻肚**：`drawFish` 里把取样行翻转 `sampleY = texture.height - 1 - sourceY`，不另做贴图
- **泛白**：颜色往 `#E8ECEA` 混 150/255
- **沉底**：`y` 以 `dt*2.4` 指数逼近缸底，约 2 秒
- **完全静止**：不摆尾、不转向、**受惊也不动**
- **占着槽位**：不捞走就一直少一条，新鱼进不来

### 5.6 打捞

只能通过手机：`GET /api/salvage` 或页面按钮「打捞死鱼（N）」。
只清死鱼，活鱼不受影响。清理后 `returnDelay=1.1s`，之后新鱼会自然游进来。

### 5.7 底部场景（11 个，可切换）

场景 0–5 为**程序化绘制，零 flash 开销**；场景 6–10 为 **SD 卡上的位图场景**（见 5.7.1）。
全部在网页一键切换，选择存入 NVS（重启后保持）。

| 编号 | 场景 | 画法 |
|---|---|---|
| 0 | 🌿 海草丛 | 9 株细叶，16 段/株，随水流摆动（默认） |
| 1 | 🪸 珊瑚礁 | 沙地 + 4 块岩石 + 5 丛珊瑚，主干和分枝用 `lv_draw_line` |
| 2 | ⛵ 沉船 | 梯形船体（逐行填充）+ 甲板线 + 断桅 + 两个舷窗 |
| 3 | 💰 宝箱 | 箱体/盖子/锁扣/竖向包边 + 9 枚散落金币 |
| 4 | 🏜️ 沙丘 | 3 层弧形沙丘（`sqrt` 曲线逐行填充）+ 卵石 |
| 5 | ⬛ 纯黑 | 什么都不画，只剩鱼和气泡 |

**关键实现点**

- 挂在屏幕的 **`LV_EVENT_DRAW_MAIN`**（不是 DRAW_POST）→ 先于子对象绘制 → **鱼从场景前面游过去**
- **确定性伪随机** `hashUnit(scene, index)`：几何参数由哈希算出来，不存数组，切换场景不占 RAM、不需要初始化
- 每个场景的 draw call 控制在 20–60 次，实测 6 个场景帧率都是 **26–28 fps**，和之前无差别
- 切换时必须 `lv_obj_invalidate(aquarium.screen)` **整屏重绘**，否则旧场景的像素会残留
- 海草丛按 `ctx->clip_area` 裁剪；其他场景 draw call 少，交给 LVGL 内部裁剪即可

**海草丛细节**：每株 16 段，颜色由 `#10321F` 到 `#54C47A` 线性插值，
摆动 `sin(phase + t*0.9 + f*2.2) * sway * f`，`f` 是高度比例，所以根部几乎不动、顶端摆幅最大。

#### 5.7.1 位图场景（场景 6–10，数据在 SD 卡）

**flash 里不存任何位图数据**，全部放 SD 卡 `/scenes/*.bin`。

| 编号 | 文件 | 帧数 | 每帧 | 大小 |
|---|---|---|---|---|
| 6 | neon.bin | 1 | — | 9 KB |
| 7 | reef.bin | 8 | 180 ms | 126 KB |
| 8 | robot.bin | 8 | 170 ms | 395 KB |
| 9 | bear.bin | 8 | 170 ms | 273 KB |
| 10 | helmet.bin | 8 | 170 ms | 197 KB |

**文件格式**（小端）：`"CFSC"` + u16 帧数 + u16 每帧毫秒 + u16 宽 + u16 高 +
u32 偏移表[帧数]（相对数据区）+ RLE 数据区（每项 3 字节：颜色低/高 + 连续像素数）。

**关键设计：整场景缓存。**
切场景时把整个 .bin 一次读进 PSRAM（上限 640 KB），之后换帧只在内存里解 RLE。
早期版本是每帧从卡里读，实测帧率掉到 18（机器人一帧 49 KB，每秒读 6 次）；
改成整场景缓存后回到 24–28。

内存占用：PSRAM 里 640 KB 场景缓存 + 112.5 KB 画布，画布与程序化场景无关。

**没插卡 / 文件缺失**：`loadSdScene` 返回 false，图层保持黑底，不影响其它功能。

**加新场景的步骤**：
1. `python tools/convert_gif.py 输入.gif release/scenes/名字.bin SceneX --ms 170`
2. 拷到卡上 `/scenes/`
3. 代码里 `SceneId` 加枚举（`Count` 前）、`SdScenes` 表加一行、`AquariumSceneCount` +1、
   网页 `SCENES` 数组加一项
4. 编译烧录

### 5.8 名字标签

- 中文用**位图**，不引 CJK 字库（整套字体要几百 KB，8 个名字只要 3.4 KB）
- `Pillow` + `C:/Windows/Fonts/msyh.ttc`（index 0）渲染 15 px，自动裁到墨迹边界
- LVGL 用 `lv_img` + `LV_IMG_CF_ALPHA_8BIT` + `img_recolor=白` + `img_recolor_opa=COVER`
- **名字亮度当血条**：`opa = 110 + 145 * 健康度`，饿到极限时只剩 43% 亮度
- 名字对象必须**在所有鱼对象之后创建**，否则会被鱼盖住

### 5.9 离场规则

鱼**不会自己游走**。只有两种情况离开：
1. 强震动惊吓（`Escaping`）
2. 饿死（`Dead`，且需要打捞才真正释放槽位）

早期版本有"游一会儿就离开、换新鱼"的逻辑，用户明确要求删掉了——现在缸里是**固定 6 个个体**，小红一直是小红。

### 5.10 持久化

NVS 命名空间 **`fishaq`**，key **`school`**，25 字节定长：```
[版本=1] + 6 × [品种(u8), 状态(u8), 体型低字节, 体型高字节]
状态：0=空位  1=活鱼  2=死鱼
体型 = growth × 1000，u16 小端
```

**写入策略：脏标记 + 60 秒限流**
- `saveDirty` 在吃食 / 新增鱼 / 饿死 / 打捞时置位
- `swim()` 里 `saveDirty && now - lastSaveMs >= 60000` 才真正写
- 饿死时**立刻**写一次（重要事件）

这样避免了固定间隔轮询磨损 NVS。实测断电最多丢 1 分钟进度。

**场景选择**单独存在同一个命名空间的 **`scene`** 键（`putUChar`），切换时立即写入，不参与上面的限流。

---

## 6. 版本记录

| 版本 | 主要变化 |
|---|---|
| **v1.1.0** | **厂商原始固件**。3 条鱼、无 WiFi、拍手投食 + 摇晃惊吓。仅此版本可回退 |
| **v1.2.0** | 加 WiFi：AP 热点 `CyberFish-S3`、网页后台、STA 连家里路由、WiFi 凭据存 NVS |
| **v1.3.0** | 品种 4→8（色相变体）、同屏 3→4、新增 `/api/status` 帧率上报 |
| **v1.4.0** | 同屏 8 条 + 渲染优化（留白随体型缩放，省 30% 无效像素）+ 种群参数调整 |
| **v1.5.0** | 降到 6 条、每条鱼加中文名字（位图方案） |
| **v1.6.0** | **生长系统**：投喂长大、挨饿缩小、90 秒濒死宽限、名字亮度当血条 |
| **v1.7.0** | **震动分级**：轻碰投喂（0.06g）、强摇惊鱼（0.25g） |
| **v1.8.0** | 生长放慢（单次投喂 +6%）、鱼不再自动离场 |
| **v1.9.0** | 底部水草、鱼群状态存 NVS（固定 10 分钟间隔） |
| **v2.0.0** | 持久化改脏标记 + 60 秒限流、新增 `/api/reboot` 和重启按钮 |
| **v2.1.0** | 死鱼翻肚沉底（替换淡出）、`/api/salvage` 打捞 |
| **v2.1.1** | 测试入口 `/api/debug/starve`（6 秒饿死一条，方便验证） |
| **v2.2.0** | **WiFi OTA 升级** `/api/update` + 网页上传卡片 |
| **v2.3.0** | **全场抢食 + 吃饱冷却**：所有鱼同时追食，吃到一颗的鱼 10 秒内不再抢也不再吃 |
| **v2.4.0** | **可切换场景**：海草丛 / 珊瑚礁 / 沉船 / 宝箱 / 沙丘 / 纯黑，网页一键切换并记忆 |
| **v2.5.0** | **位图背景**：用户提供的霓虹珊瑚图转成 RLE（10 KB），解到 PSRAM 当静态图层 |
| **v2.6.0** | **珊瑚礁循环动画**：8 帧 GIF 转 RLE（74 KB），180 ms/帧循环，海草会摆 |
| **v2.6.1** | **珊瑚礁动画配色修正**：改按像素最大通道归一化，修掉 35% 像素通道溢出导致偏白；RLE 74 → 137 KB |
| **v2.7.0** | **位图场景迁到 SD 卡**：SDMMC 1-bit（GPIO2/38/1）、`/scenes/*.bin`、整场景缓存进 PSRAM；新增机器人 / 布偶熊 / 潜水头盔 |
| **v2.7.1** | **配网状态可见化**：`/api/wifistate` + 网页弹窗（成功带 IP/RSSI、失败带原因码翻译） |

### 实测性能基线

| 场景 | 帧率 |
|---|---|
| 6 条鱼 + 程序化场景（0–5） | **26–28 fps**（LVGL timer 33ms，理论上限 30） |
| 6 条鱼 + 位图场景（整场景缓存后，24–28 fps） | 霓虹 28 / 珊瑚礁 26 / 机器人 25 / 布偶熊 24 / 潜水头盔 25 |
| 8 条鱼（历史版本） | 22–25 fps |

Flash 占用 **1.26 MB / 3.34 MB（37%）**，RAM **114 KB / 327 KB（35%）**，剩余约 213 KB。
PSRAM 额外占用：位图场景缓存上限 640 KB + 240×240 画布 112.5 KB + 鱼绘制缓冲 ~78 KB。

---

## 7. 编译方式

### 7.1 为什么用 arduino-cli 而不是 PlatformIO

本机没装 VS Code / PlatformIO，但装了 **Arduino IDE 2.x**（WinGet 安装），自带 arduino-cli 和 ESP32 核心 **2.0.17-cn**，可以直接命令行编译。

### 7.2 关键路径

```
CLI  = C:\Users\CLT-035\AppData\Local\Microsoft\WinGet\Packages\
       ArduinoSA.IDE.stable_Microsoft.Winget.Source_8wekyb3d8bbwe\
       resources\app\lib\backend\resources\arduino-cli.exe

核心 = C:\Users\CLT-035\AppData\Local\Arduino15\packages\esp32\hardware\esp32\2.0.17-cn
```

### 7.3 目录准备（**必须做，不能直接编项目目录**）

源码在 `D:\个人文件\透明小电视\赛博养鱼\fish-25.4mm\src`，**路径有中文，arduino-cli 会找不到头文件**。必须先拷贝到纯英文路径：

```
D:\tmpfw\fish25\
    fish25.ino          ← 空的，只放一行注释（setup/loop 在 src/main.cpp）
    src\                ← 项目 src 全部拷过来
D:\tmpfw\libs\
    lvgl-8.4.0\         ← 从项目 lib 拷
    Arduino_GFX-1.4.7\  ← 从项目 lib 拷
    lv_conf.h           ← 从 lvgl-8.4.0\lv_conf.h 复制一份放这里
```

`lv_conf.h` 放外面这步很关键：LVGL 的 `src/lv_conf_internal.h` 找的是 `../../lv_conf.h`，即 `libs/lv_conf.h`。

### 7.4 编译命令

```bash
CLI="/c/Users/CLT-035/AppData/Local/Microsoft/WinGet/Packages/ArduinoSA.IDE.stable_Microsoft.Winget.Source_8wekyb3d8bbwe/resources/app/lib/backend/resources/arduino-cli.exe"

FQBN="esp32:esp32:esp32s3:USBMode=hwcdc,CDCOnBoot=cdc,FlashSize=8M,PartitionScheme=default_8MB,PSRAM=opi,FlashMode=qio,CPUFreq=240,DebugLevel=none,UploadSpeed=921600"

"$CLI" compile --jobs 3 --fqbn "$FQBN" \
    --libraries "D:/tmpfw/libs" \
    --output-dir "D:/tmpfw/out" \
    "D:/tmpfw/fish25"
```

产物：`D:\tmpfw\out\fish25.ino.bin`（约 1.17 MB）

FQBN 各项对应 `platformio.ini` 的语义：
- `USBMode=hwcdc` + `CDCOnBoot=cdc` → `ARDUINO_USB_MODE=1` + `ARDUINO_USB_CDC_ON_BOOT=1`
- `PSRAM=opi` + `FlashMode=qio` → `memory_type = qio_opi`
- `FlashSize=8M` + `PartitionScheme=default_8MB` → `board_build.partitions = default_8MB.csv`

### 7.5 编译性能与坑

| 情况 | 耗时 |
|---|---|
| 增量（只改 1–2 个 cpp） | **25–70 秒** |
| 改了 `lv_conf.h`（如开字体） | 约 6 分钟（LVGL 全量重编） |

**arduino-cli 并发编译会偶发管道死锁**：`cc1plus` 进程起来了但 CPU 为 0，永远挂着。处理：
1. 杀掉所有 `arduino-cli` 和 `cc1plus` 进程
2. 用 `--jobs 1 ~ 3`（比默认并发稳）
3. 外面套 `timeout 900` 避免无限等待

**不要中途 `TaskStop`/Ctrl-C 编译**，会导致下次触发全量重编。

---

## 8. 烧录方式

### 8.1 方式 A：WiFi OTA（推荐，日常用这个）

**前提**：设备已连上同一局域网。当前设备 IP `10.52.24.72`，路由器 DHCP 按 MAC 绑定，一般不变。

**方法一：网页**
打开 `http://10.52.24.72` → 拖到底部「固件升级」卡片 → 选 `fish-vX.X.X-app.bin` → 点「上传并升级」→ 有实时进度百分比 → 完成后自动重启。

**方法二：命令行**
```bash
curl -F "firmware=@D:/tmpfw/out/fish25.ino.bin" http://10.52.24.72/api/update
```
返回 `{"ok":1}` 后约 10 秒设备重启。

**注意事项**
- **只传 app bin**（约 1.26 MB），**不要传合并镜像**
- 上传期间屏幕冻结约 13 秒（单任务，LVGL 抽不出时间刷屏），属正常
- 失败不会变砖：`Update.end(true)` 之前任何错误都不会切启动分区，设备继续跑旧固件
- 实测 1.26 MB 上传约 13 秒（链路好时）

**⚠️ 链路差时 OTA 会卡死**
这台设备的 WiFi 实测波动很大（ping 从 40 ms 到 1800 ms 都出现过）。链路差时上传会中途断掉，
而 ESP32 那边**仍挂在 `handleClient()` 等后续分片**，加上单任务架构，整个 loop 被堵死：
- ping 还通（协议栈在 WiFi 任务里）
- 但 HTTP 全超时、屏幕停止刷新

**此时只能断电重启**。因为 `Update.end(true)` 从未执行，**启动分区没有切换，重启后仍是旧固件**，不会变砖。

判断依据：`curl` 返回 `HTTP=000`，`size_up` 停在某个小于文件大小的值。
遇到这种情况不要反复重试 OTA，直接改用 USB + `--no-stub` 烧录。

### 8.2 方式 B：USB 烧录（兜底）

```bash
cd "D:/个人文件/透明小电视"
./esptool.exe --chip esp32s3 --port COM3 --before usb_reset --baud 460800 write_flash \
  0x0     "D:/tmpfw/out/fish25.ino.bootloader.bin" \
  0x8000  "D:/tmpfw/out/fish25.ino.partitions.bin" \
  0xe000  "C:/Users/CLT-035/AppData/Local/Arduino15/packages/esp32/hardware/esp32/2.0.17-cn/tools/partitions/boot_app0.bin" \
  0x10000 "D:/tmpfw/out/fish25.ino.bin"
```

**不要加 `--flash_size` / `--flash_mode` / `--flash_freq`**，加了反而会 `Unable to verify flash chip connection`。

写 `boot_app0` 会把 otadata 重置回 **app0**，所以 **USB 烧录永远能覆盖 OTA 的结果**，是可靠的回滚手段。

### 8.3 ⚠️ USB-JTAG 会话会卡死（高频问题）

反复烧录十几次后，esptool 会稳定卡在下面两处之一：
```
Changing baud rate to 460800
A fatal error occurred: No serial data received.

A fatal error occurred: Unable to verify flash chip connection (No serial data received.).
```

换波特率（460800/230400/115200）、换 `--before usb_reset` / `default_reset` **都没用**。这是 ESP32-S3 原生 USB-Serial-JTAG 的会话被反复复位搞乱了。

**✅ 已验证的有效解法：加 `--no-stub`，走 ROM 烧录**

```bash
./esptool.exe --chip esp32s3 --port COM3 --before usb_reset \
  --no-stub --baud 460800 write_flash \
  0x0     bootloader.bin \
  0x8000  partitions.bin \
  0xe000  boot_app0.bin \
  0x10000 fish-vX.X.X-app.bin
```

stub 坏了但 **ROM bootloader 本身是好的** —— `--no-stub` 完全绕开 stub 通道，
用芯片出厂固化的下载器直接写 flash。实测 1.17 MB 用 **82 秒**（135 kbit/s，
ROM 模式不支持压缩，比 stub 的 9 秒慢，但**稳定可重复**）。

先用这条验证 ROM 通路是否正常：
```bash
./esptool.exe --chip esp32s3 --port COM3 --before usb_reset --no-stub --baud 115200 flash_id
# 正常输出：Device: 4017 / Detected flash size: 8MB
```

**顺序建议**：先试普通 stub 烧录 → 卡住就换 `--no-stub` → 还不行才插拔 USB。

辅助手段（把芯片从下载模式救回应用模式）：
```powershell
$p = New-Object System.IO.Ports.SerialPort('COM3',115200,'None',8,'One')
$p.Open(); $p.DtrEnable=$false; $p.RtsEnable=$true
Start-Sleep -Milliseconds 200; $p.RtsEnable=$false; $p.Close()
```

**日常迭代仍然优先 OTA**，USB 只在首次烧录或救砖时用。

### 8.4 分区表

`default_8MB.csv`：

| 分区 | 偏移 | 大小 |
|---|---|---|
| nvs | 0x009000 | 20 KB |
| otadata | 0x00E000 | 8 KB |
| app0 | 0x010000 | 3 MB |
| app1 | 0x340000 | 3 MB |
| spiffs | 0x670000 | 1.5 MB |
| coredump | 0x7F0000 | 64 KB |

app0/app1 都是 3 MB，当前固件约 1.26 MB，OTA 余量充足。

---

## 9. HTTP 接口清单

全部 **GET**，除 `/api/update` 是 **POST**。返回 JSON。

| 接口 | 作用 |
|---|---|
| `/` | 控制网页（内嵌在 flash，约 4 KB） |
| `/api/status` | 状态：`fish` 活鱼数、`dead` 死鱼数、`scene` 当前场景、`sd`/`sdUsed`/`sdTotal`、`food` 鱼食、`bubbles` 气泡、`feeding`、`fps`、`grow[]` 每条鱼体型百分比、`sta`、`wstate`、`wmsg`、`rssi`、`ssid`、`ip`、`heap`、`up` 运行秒数、`ver` |
| `/api/feed` | 投食（掉 4 颗） |
| `/api/scare` | 惊吓（取消投食、所有鱼逃出屏幕） |
| `/api/clear` | 清空鱼缸 |
| `/api/release` | 立刻放一条鱼进来 |
| `/api/salvage` | **打捞饿死的鱼**（活鱼不受影响） |
| `/api/scene?v=N` | **切换底部场景**：0 海草 / 1 珊瑚 / 2 沉船 / 3 宝箱 / 4 沙丘 / 5 纯黑 / 6 霓虹 / 7 珊瑚礁 / 8 机器人 / 9 布偶熊 / 10 潜水头盔 |
| `/api/sd` | SD 卡状态与 `/scenes` 目录文件列表 |
| `/api/wifi?ssid=&pass=` | 保存并连接家里 WiFi（空串=清除） |
| `/api/wifistate` | 配网状态：`state` 0 空闲 / 1 连接中 / 2 已连 / 3 失败，`msg`、`ip`、`rssi` |
| `/api/reboot` | 重启设备 |
| `/api/debug/starve` | **测试用**：让一条活鱼 6 秒内饿死 |
| `/api/update` | **POST**，multipart 字段名 `firmware`，OTA 升级 |

`/api/status` 示例：
```json
{"fish":6,"dead":0,"scene":7,"sd":1,"sdUsed":1,"sdTotal":3773,
 "food":0,"bubbles":3,"feeding":0,"fps":26,
 "grow":[26,28,19,31,19,19],"sta":1,"wstate":2,"wmsg":"CHENGLING",
 "rssi":-58,"ssid":"CHENGLING","ip":"10.52.24.72","heap":189000,
 "up":120,"ver":"v2.7.1"}
```

---

## 10. 网络行为

- **开机即开热点**：SSID `CyberFish-S3`，密码 `12345678`，IP `192.168.4.1`，DNS 劫持到该 IP（连上后任意网址都跳控制页）
- **热点永不关闭**，和局域网连接并存。WiFi 出问题时仍然可以连热点进去
- 家里 WiFi 凭据存在 NVS 命名空间 `fishnet`，开机自动重连
- mDNS 主机名 `fish`（`fish.local`），但**安卓 Chrome 大多解析不了**，建议直接记 IP
- 做过 `WiFi.setSleep(false)`，但实测链路仍有丢包（ping 偶发 50% 丢失、延迟 226 ms），网页请求偶尔失败，属正常

---

## 11. 文件清单

```
D://个人文件//透明小电视//赛博养鱼//fish-25.4mm//
├── HANDOFF.md              ← 交接总览（引脚、源码、编译烧录、工具索引）
├── README.md               ← 仓库门面：特性、快速开始、接口表
├── CHANGELOG.md            ← 逐版更新日志
├── LICENSE                 ← MIT
├── platformio.ini          ← PlatformIO 配置（备选构建路径，未实测）
├── src\                    ← 源码，约 9.8 千行（含贴图/名字数据）
│   ├── main.cpp            启动顺序（SD → 显示 → 网络 → 开机画面 → 鱼缸 → 交互）
│   ├── display.*           ST7789 + LVGL 移植（引脚在 display.cpp 顶部）
│   ├── interaction.*       IMU 校准 / 两级震动 + 麦克风拍手（阈值在 interaction.cpp 顶部）
│   ├── aquarium.*          鱼群状态机、逐像素渲染、场景、NVS 持久化（参数在 aquarium.cpp 顶部）
│   ├── network.*           WiFi / WebServer / 内嵌网页 / OTA / 配网状态机
│   ├── sdcard.*            SDMMC 1-bit 挂载（GPIO2/38/1）
│   ├── splash.*            开机画面
│   ├── config.h            版本号、热点 SSID/密码、主机名
│   ├── aquarium_fish.h     8 种鱼贴图（RGB565 + A8，约 756 KB）
│   └── fish_names.h        8 个中文名字位图（约 3.4 KB）
├── lib\
│   ├── lvgl-8.4.0\
│   └── Arduino_GFX-1.4.7\
├── docs\
│   ├── HARDWARE.md         引脚、外设寄存器、分区表、FQBN 对照
│   ├── DEVELOPMENT.md      本文件：架构、玩法参数、编译烧录踩坑
│   ├── RELEASING.md        版本号规则、回归清单、发布流程
│   ├── releases\           各版本发布说明
│   └── images\             实拍与控制台截图
├── tools\
│   ├── convert_gif.py      GIF / 帧序列 → 240×240 RLE 场景 .bin
│   ├── release.py          发布助手（同步 ProductVersion + CHANGELOG + tag）
│   └── publish_release.py  调 GitHub API 建 Release 并上传附件
└── release\
    ├── fish-v2.7.1-app.bin  ← ★ OTA 上传用
    ├── fish-v2.7.1-full.bin ← USB 单文件直刷（0x0）
    ├── bootloader.bin       ← USB 分片烧录用
    ├── partitions.bin
    └── scenes\              ← 拷到 SD 卡 /scenes/ 的 5 个场景文件

D://个人文件//透明小电视//固件备份//
├── fish-v1.1.0\ … fish-v2.7.1\   ← 每个版本的历史产物
└── CyberTank-AIO-v3.1.0-完整备份.bin  ← 换固件前的原始备份
```

---

## 12. 已知问题与注意事项

1. **单任务架构**：任何阻塞（OTA、NVS 写入、网络超时）都会让画面卡顿。NVS 写入约 10–50 ms，OTA 上传全程冻结。
2. **USB-JTAG 会话易卡死**：见 8.3，优先用 OTA。
3. **中文路径不能直接编译**：必须先拷到 `D:\tmpfw\`。
4. **`lv_conf.h` 位置**：编译目录里必须放在 `libs/` 下（lvgl 文件夹旁边）。
5. **`lv_img_dsc_t` 用顺序聚合初始化**，不要用 designated initializer（C++11 下不保险）。
6. **名字对象必须在鱼对象之后创建**，否则 z 序被盖。
7. **投食条件不能加 `!input.moving`**，否则轻碰投喂失效。
8. **`MaxSpriteSpan` 必须随 `MaxScale` 放大**，否则鱼长大后包围盒溢出共享绘制缓冲（会花屏/越界）。当前 = `int((100+64)*1.12)+44 = 227`，缓冲 `(227+2)²×1.5 = 78 KB` PSRAM。
9. **`/api/debug/starve` 是测试入口**，正式发布前应删除（网页页脚那行小字也要删）。
10. **Arduino core 是 2.0.17-cn**（国内镜像版），API 与官方 2.0.17 一致。
11. **SD 卡必须 FAT32**：exFAT / NTFS 挂不上，`SD_MMC.begin` 不会替你格式化。没插卡程序照常运行，只是位图场景（6–10）黑底。
12. **场景文件上限 640 KB**：`SdSceneLimit`，整个 `.bin` 会被一次读进 PSRAM 缓存，超限会被拒载。

---

## 13. 下一步可能的方向

- 去掉 `/api/debug/starve` 测试入口，出干净版
- 鱼群数量上限做成网页可调（现在写死 6）
- 新增鱼种：需要 100×64 以内的 PNG（透明底），写脚本转成 RGB565A8 贴图，或者继续用色相变体
- 饥饿/生长曲线做成可调参数（现在都是 `aquarium.cpp` 顶部的 constexpr）
- 屏幕保护：长时间无人时降低帧率省电
- 温度/水质等假数据装饰（当前没有任何环境传感器）
