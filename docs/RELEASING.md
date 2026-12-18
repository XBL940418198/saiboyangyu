# 发布流程

## 版本号规则

判断标准是「用户能不能感知到变化」，不是代码改了多少行。

| 位 | 什么时候加 | 本项目的例子 |
|---|---|---|
| **MAJOR** | 破坏兼容：NVS 存档格式变了、分区表变了、接口语义变了 | v2 → v3（改存档格式并做迁移） |
| **MINOR** | 加功能，旧存档还能用 | 加场景、加鱼种、加接口 |
| **PATCH** | 修 bug、调参数、改文案 | 调饥饿速度、修帧率、改提示词 |

当前 NVS 存档格式为 `SchoolVersion = 1`（见 `src/aquarium.cpp`）。
**改这个值就必须进 MAJOR**，并在 `loadSchool()` 里写迁移逻辑，否则老用户的鱼会全部消失。

## 一条硬性规则

**`src/config.h` 里的 `ProductVersion` 必须和 git tag 完全一致。**

设备开机画面和 `/api/status` 返回的 `ver` 都读这个值。两者不一致会直接误导排障——
用户报上来的版本号如果指向错误的那次提交，你会往完全错误的方向查。

`tools/release.py` 会自动同步这一处，别手动改。

## 一次发布要做的事

1. 把改动提交干净（工作区不能有未提交内容）
2. 跑 `python tools/release.py 2.7.0 "本次发布的标题"`
   —— 它会改 `ProductVersion`、在 CHANGELOG 顶部插好骨架、commit、打 tag
3. 编译 → 烧录 → 过一遍下面的回归清单
4. 归档产物到 `release/`，并按命名规则生成 `full.bin`
5. 写发布说明 `docs/releases/v2.7.0.md`（页面正文，会被脚本直接发布出去）
6. `git push origin main && git push origin v2.7.0`
7. `python tools/publish_release.py v2.7.0` —— 建 Release 并上传附件

第 6、7 步分开是为了可回退：push 完先确认 CI / 仓库状态正常，再发布 Release。
第 7 步需要 `GITHUB_TOKEN` 环境变量，且**只能调 API，SSH 密钥不行**。

> Release 已存在时加 `--update` 只更新正文，不会重复建。
> 发布正文改了想同步到已发布的 Release，就跑 `publish_release.py v2.7.0 --update`。

## 回归清单

每次发版前至少过一遍，任何一项不过就不发：

- [ ] 开机进鱼缸，6 条鱼全部显示，名字与鱼的颜色对得上
- [ ] 投喂：全场抢食，吃到的那条 10 秒内不再抢
- [ ] 11 个场景（0–10）逐个切换正常，重启后保持上次选择
- [ ] 重启后鱼群恢复：体型、死鱼数量与选择前一致
- [ ] 轻碰桌面能投食，摇晃能惊鱼（不是每次都要试，但要试一次）
- [ ] 网页 OTA 升级成功，升级后版本号正确
- [ ] `/api/status` 返回完整 JSON，`fps` 在 24 以上

## CHANGELOG 写法

格式参考 [Keep a Changelog](https://keepachangelog.com/zh-CN/1.1.0/)。
本项目从 v2.7.0 起使用带分类的小节，历史条目保持原样不动——已经发出去的记录不该回改。

```markdown
## v2.7.0 — 2026-12-12

**一句话说清这次发布的核心变化**

### 新增
- ...

### 变更
- ...

### 修复
- ...
```

写作要求：

- **写给用户看，不是写给编译器看。** 写「修复 OTA 在弱网下卡死」，不写「修复 handleClient 阻塞」
- **参数变更写清前后值**：写「饥饿速度从 0.0002 调到 0.00016」，不写「调优饥饿参数」
- **不写「优化代码结构」「提升可维护性」这类空话**，除非确实影响了行为

## 提交信息规范

用 [Conventional Commits](https://www.conventionalcommits.org/zh-hans/)，本项目实际在用的前缀：

| 前缀 | 用途 | 例子 |
|---|---|---|
| `feat` | 新功能 | `feat: 新增珊瑚礁循环动画场景` |
| `fix` | 修 bug | `fix: 修复 OTA 中断后设备卡死` |
| `docs` | 只改文档 | `docs: 补充烧录踩坑记录` |
| `refactor` | 重构，行为不变 | `refactor: 场景绘制抽取成独立函数` |
| `perf` | 性能 | `perf: 场景按脏区裁剪，省 30% 绘制调用` |
| `chore` | 构建、依赖、发布 | `chore(release): v2.7.0` |

第一行控制在 50 字内，正文说清「为什么」而不是「改了什么」——「改了什么」看 diff 就知道。

## 固件产物命名

```
release/
├── fish-v2.7.0-full.bin   0x0 单文件合并镜像，给别人刷机用
├── fish-v2.7.0-app.bin    仅 app，OTA 上传用
├── bootloader.bin
└── partitions.bin
```

每次发版**只保留当前版本的 bin**，历史版本靠 GitHub Release 附件归档，
不要把每个版本的二进制都堆在仓库里——git 会为每个二进制永远保留一份副本。

`full.bin` 的合成方法：

```python
buf = bytearray(0x10000)
buf[0x0:0x0+len(boot)]    = boot       # bootloader.bin
buf[0x8000:0x8000+len(part)] = part    # partitions.bin
buf[0xe000:0xe000+len(b0)]   = b0      # boot_app0.bin
open("full.bin","wb").write(bytes(buf) + app)
```
