# 杀戮尖塔 2 → Switch Lite 安装指南（Steam v0.115.0 beta）

这个移植不包含任何游戏代码或素材，原理是在 Switch 上跑游戏的 **Android ARM64 版引擎**，
再把你 Steam 版的 C# 代码用 NativeAOT 预编译成 `libsts2.so`。所有游戏文件都来自你自己的正版。

**本分支不再需要 StS2Launcher APK。** 安卓版引擎和插件全部从官方来源获取：

| 文件 | 来源 | 怎么确认是对的 |
|---|---|---|
| `libgodot_android.so` | Godot 4.5.1-stable 官方源码加一处 .NET 加载改动（`tools/apply_engine_patches.py`，脚本会自动打上），在你电脑上编译 | Steam 版 `GodotSharp.dll` 就是 4.5.1-stable 官方原版（提交号 `f62fdbde1`） |
| FMOD 插件 + `libfmod.so` / `libfmodstudio.so` | utopia-rise/fmod-gdextension 官方发布 `6.1.0-4.5.0` | 包里的 Windows 版和游戏里的**逐字节一致** |
| Spine 插件 | Esoteric 官方 spine-godot `4.2` / Godot 4.5.1 发布包 | 包里的 Windows 版和游戏里的**逐字节一致** |
| `libc++_shared.so` | 编译引擎用的同一个 NDK（r28b） | — |
| `GodotSharp.dll` | 直接用 Steam 版的 | 构建脚本会核对它和引擎版本一致 |

（如果你手里有 APK，原来的 `-ApkPath` 方式也还能用。）

## 0. 先确认这几件事

| 需要 | 说明 |
|---|---|
| **破解过的 Switch Lite** | Switch Lite 全部是"新版机"（Mariko），只能通过**硬破（装芯片，如 Picofly）**运行 Atmosphère。没装芯片就跑不了任何自制软件。 |
| microSD 卡剩余空间 | 约 **4 GB**（pck 2.1 GB + ASTC 贴图包约 0.6 GB + 库文件） |
| sys-clk（推荐） | 超频插件，仓库里有配好的 `configs/sys-clk-config.ini`，掌机模式 GPU 460 MHz |
| 电脑上的 Steam 版杀戮尖塔 2 | `v0.115.0`（public-beta 分支） |
| 电脑磁盘空间 | 编译引擎约需 **5 GB**（源码、NDK、中间文件，都放在 `D:\sts2build\`） |

> Steam beta 会自动更新。**`libsts2.so` 和 `sts2.pck` 必须来自同一个游戏版本**，
> 游戏一更新就要重新编译。建议编好之后先在 Steam 里把自动更新关掉，或者每次更新后重跑第 2 步。

## 1. 工具链

自己下载，解压到 `sts2_nx\toolchains\` 下：

- `dotnet-9.0.317\`：.NET 9 SDK（便携版，不影响系统）
- `android-ndk-r27c\`：Android NDK（NativeAOT 最后一步链接用）

在 `D:\sts2build\` 下（第 2 步的脚本会自动下载，路径里不能有空格）：

- `android-sdk\ndk\28.1.13356709\`：Android NDK r28b（Godot 4.5.1 指定的版本，编引擎用）
- `src\godot-4.5.1-stable\`：Godot 官方源码
- `native\`：编好、核对过的安卓原生库

Python 包：SCons（编引擎）和 ASTC 贴图预烘焙用的三个包：

```powershell
python -m pip install --user scons texture2ddecoder astc-encoder-py pillow
```

## 2. 编译引擎、`libsts2.so` 并组装 SD 卡目录

在 `sts2_nx` 目录先跑第一个脚本：下载 Godot 源码、NDK、FMOD 和 Spine 官方包，核对插件版本，编译引擎。
第一次大约要半小时到一小时，以后游戏没换引擎版本就不用重跑：

```powershell
powershell -ExecutionPolicy Bypass -File scripts\build-native-from-source.ps1
```

再跑第二个：从 Steam 拷游戏程序集，织入 Switch 补丁（应看到 `skipped 0, failed 0`），
NativeAOT 编译出 `libsts2.so`，再把所有库拷进 `dist\sts2_nx\`。约 6 分钟：

```powershell
powershell -ExecutionPolicy Bypass -File scripts\build-windows-native.ps1 -NativeDir "D:\sts2build\native" -OutDir "dist\sts2_nx"
```

## 3. 拷贝其余文件

```powershell
Copy-Item configs\config.txt, configs\override.cfg dist\sts2_nx\
Copy-Item "C:\Program Files (x86)\Steam\steamapps\common\Slay the Spire 2\SlayTheSpire2.pck" dist\sts2_nx\sts2.pck
```

`sts2.nro` 要用本仓库自己编译的（触控、预先算好的汉字、卡顿统计、主频设置都在里面）。编译方法见 [V0115_NOTES.md](V0115_NOTES.md) 第 6 条，编好后放进 `dist\sts2_nx\`。

`sts2.glyphs` 和 `sts2_fonts.pck` 是预先算好的汉字，两个文件要一起放。生成方法见 [V0115_NOTES.md](V0115_NOTES.md) 的 “The glyph files”。

**备用方案：** 没有条件编译时，也可以用 Hahalegend 的 v1.1.1 发布版再打一个补丁（没有触控，也没有上面这些优化）：
<https://github.com/Hahalegend/Slay-the-Spire-2/releases/tag/v1.1.1-v0.111.1> → 下载 `sts2.nro` 放进 `dist\sts2_nx\`。
（原版 24,543,382 字节，SHA256 `12430d467e4fee315066555c63ddb068eda95b68f5dc954fc0ed88d37d4f83de`，和发布页公布的一致。）

```powershell
python -I scripts\patch-nro-aaudio-tls.py dist\sts2_nx\sts2.nro
```

打完补丁后大小不变，SHA256 是 `37e2867c5ff34d592422fc2a9f11aa598b032173b73730519af10b7e64a5ef38`。**这个补丁必须打。**
官方 fmod-gdextension 6.1.0 里的 FMOD 2.03 在 Android 上默认走 AAudio 回调输出。原版 nro 给这条路径开的音频线程没有设置 `tpidr_el0`，FMOD 每个函数一进来都要从那里读栈保护值，所以一进游戏就在音频线程崩溃。系统提示"由于发生错误，软件已关闭"，大气层崩溃报告里显示的是 `User Break`，位置在 `sts2 + 0xbc2fc4`。
源码里同样的修复在 `source/aaudio_shim.c`。脚本会先核对每一处原始字节，不是 v1.1.1 原版就什么都不写；已经打过补丁的文件会直接跳过。

## 4. 在电脑上预烘焙贴图（强烈推荐）

不做这步的话，Switch 首次启动会自己转贴图，要 20 到 30 分钟。在电脑上做要快得多：

```powershell
New-Item -ItemType Directory -Force dist\sts2_nx\save
python tools\astc_convert.py dist\sts2_nx\sts2.pck dist\sts2_nx\save\sts2_astc.pck --block hybrid --quality 60 --quality-8x8 80 --overlay --optimize-shaders
```

## 5. 放进 SD 卡

把整个 `dist\sts2_nx` 文件夹拷到 SD 卡的 `/switch/sts2_nx/`，结构应是：

```
/switch/sts2_nx/
├── sts2.nro
├── sts2.pck
├── libsts2.so
├── libgodot_android.so
├── libc++_shared.so
├── libGodotFmod.android.template_release.arm64.so
├── libspine_godot.android.template_release.arm64.so
├── libfmod.so / libfmodstudio.so
├── config.txt / override.cfg
├── sts2.glyphs / sts2_fonts.pck   <- 预先算好的汉字
├── assets/                  <- 空文件夹，必须有
└── save/
    ├── sts2_astc.pck
    ├── shader_cache/        <- 预先编译好的着色器
    └── cache/mesa/
```

## 6. 启动方式（重要）

**不要从相册进 hbmenu 启动**，相册（applet 模式）只给几百 MB 内存，游戏会崩。
要用**游戏覆盖（title override）**：按住 **R** 键启动任意一个游戏，进入 hbmenu 后再选 sts2。

## 7. 触控

| 操作 | 效果 |
|---|---|
| 轻点手牌 | 拿起这张牌，再点目标（不需要目标的牌点手牌上方任意处）就打出 |
| 按住手牌不动 | 放大看说明，松手不会出牌 |
| 拖动手牌 | 拖到目标上松手就打出 |
| 点手牌区，或第二根手指点一下屏幕 | 把拿起的牌放回去 |
| 在列表里上下拖动 | 滚动（牌库、图鉴、设置、地图） |

轻点卡牌总览的搜索框会弹出主机的键盘。手柄随时可以照常使用，两种操作可以混着用。

## 8. 画质、速度和耗电

都在 `config.txt` 里，用记事本改：

- `resolution_height 720`：觉得不够流畅就改成 `630` 或 `540`。
- `cpu_mhz 1785`、`gpu_mhz 460`、`mem_mhz 1600`：游戏在前台时的主频，都是主机自己会用到的档位。想省电就改成 `1224`、`0`、`0`。
- 还有卡顿的话，把 `/switch/sts2_nx/boot_stats.txt` 拷出来：每次超过 0.1 秒的停顿都记在里面，包括时间花在哪里。

## 9. 放到主屏幕

用 [sphaira](https://github.com/NaGaa95/sphaira/releases) 在主机上直接生成图标，不需要 `prod.keys`，但签名补丁（如 sys-patch）要生效：

1. 把 `sphaira.zip` 里的 `switch` 文件夹复制到 SD 卡根目录，按住 R 进 hbmenu，打开 sphaira。
2. 选中 Slay the Spire 2，按 X，选"安装前端应用"。第一次会提示安装功能已禁用，选"启用"，再选一次"安装前端应用"。
3. 把"地址空间"从"36 位（默认）"改成"39位"（和按住 R 进入时一样），其他不动，选"创建前端启动器"。

图标只记住 `/switch/sts2_nx/sts2.nro` 这个路径：以后更新游戏文件不用重做，移动或改名文件夹就要重做。

## 10. 局域网联机

2 到 4 个人，每人一台设备，Switch 和安卓手机可以混着来，不需要联网，也不经过 Steam。

1. 所有人连同一个 Wi-Fi。
2. 房主：多人模式 → 创建 → 标准。
3. 其他人：多人模式 → 加入，列表里会出现房主的名字，点它就进去了。
4. 看不到房间时，房主在选角色的界面点"邀请"，上面有一串地址，其他人点"输入地址加入"填进去。

要注意的：

- **所有人的游戏版本要一样**，也就是用同一个 Steam 版本编译出来的 `libsts2.so`。不一样的话房间后面会注明，进不去。
- 一局开始以后不能中途加入。有人掉线，就由房主"保存并退出"，再从 多人模式 → 读档多人游戏 打开，其他人重新加入，从刚才那个房间接着打。
- Switch 休眠、手机切到别的应用超过约 20 秒，就会掉线。
- 搜不到房间，又连不上地址，多半是路由器开了"AP 隔离"（访客 Wi-Fi 一般都开着），关掉或者换一个 Wi-Fi。
- 破解过的主机连 Wi-Fi 之前，先按大气层的说明屏蔽任天堂的服务器（比如用 DNS MITM），免得主机被封。
- 用的是 UDP 端口 33771（游戏）和 33772（找房间）。

显示的名字就是主机的用户昵称或者手机的设备名称。每个人用自己的存档：解锁了什么、打完涨多少进度，都是各算各的。

## 11. 安卓版

同一个游戏、同一套补丁，装在 64 位的安卓手机或平板上（Android 8 以上），可以单机玩，也可以和 Switch 联机。
编译方法见 [android/README.md](../android/README.md)，会得到两个文件：

1. `app-release.apk`：传到手机上安装。手机会提示"未知来源"，允许就行。
2. `sts2.pck`（约 1.5 GB）：传到手机的任意位置。第一次打开游戏时点"选择 sts2.pck"找到它，游戏会自己复制一份，之后传过去的那份可以删掉。导入时手机要有 3 GB 空间。

触控和 Switch 上一样（见第 7 节），手机的返回键相当于 Esc。蓝牙手柄也能用。

**存档互通：** Switch 上的 `/switch/sts2_nx/save/default/1/profile1` 和手机上的
`Android/data/io.github.sts2switch/files/save/default/1/profile1` 是同样的东西，用 USB 复制过去就行。复制前先退出游戏，并把原来的备份一份。

`.apk` 里有游戏的代码，**只能自己用，不要上传或者发给别人**。朋友要玩，用他自己的 Steam 版编译。

## 已知问题

- 不支持 Mod
- 个别敌人攻击特效显示不正常（Switch GPU 驱动 NVK 的限制，补丁已经把会黑屏的特效关掉了）
- 第一次进新内容（比如新角色 Fool）时，日志可能提示 "model(s) missing this session"。
  这是正常的，游戏会记住依赖顺序，**重启一次就好**
- 2026-12-16 在 Switch Lite（系统 21.2.0，大气层 1.10.2，虚拟系统）上确认能正常玩。编译时还核对过：
  - 补丁全部织入成功，反射目标全部核对过
  - `libsts2.so` 内存占用 152.9 MB，放得进 nro 预留的 160 MB
  - 自编引擎内存占用 68.65 MB，放得进预留的 78 MB
  - 引擎、插件、`libsts2.so` 需要的系统函数，Switch 端都已提供

  真机上遇到过、已经修好的问题：
  1. 进游戏后在音频线程崩溃：用 `sts2.nro` 补丁修复，见上文第 3 节
  2. 黑屏，`godot.log` 里有 `.NET: Assemblies not found`：用引擎源码改动修复，见 [V0115_NOTES.md](V0115_NOTES.md)
  3. 启动约 12 秒后提示"由于发生错误，软件已关闭"，没有崩溃报告，`sts2_debug.log` 里有 `Cannot get required symbol a2d_ASN1_OBJECT from libssl`：v0.115.0 启动时要用 OpenSSL 生成随机数，Switch 上没有这个库。用补丁 `CryptoPatches.cs` 修复，需要重新编译 `libsts2.so`
  4. 启动时提示"由于发生错误，软件已关闭"，日志里有 `CryptographicException`：读随机数时有一条路径绕过了 Switch 端的替代实现。用自编的 `sts2.nro` 修复，见 [V0115_NOTES.md](V0115_NOTES.md) 第 8 条
  5. 正常退出也提示"软件已关闭"：只有自编的 `sts2.nro` 修了这一处，编译方法见 [V0115_NOTES.md](V0115_NOTES.md) 第 6 条。出错时它还会在屏幕上直接显示原因

  上机之前可以先在电脑上跑真实的 Switch 文件（`tools/armhost`，用法见 [V0115_NOTES.md](V0115_NOTES.md)）。它能查出启动、存档、游戏逻辑、着色器编译和触控的问题，查不了画面、声音和真实帧率。

  真机出问题时，看这三处：
  - `/switch/sts2_nx/sts2_debug.log`（引擎和游戏日志，要用带 `DEBUG_LOG=1` 编译的 `sts2.nro`；`override.cfg` 已关掉重复的 `godot.log`）
  - `/switch/sts2_nx/boot_stats.txt`（各启动阶段用时）
  - `/atmosphere/crash_reports/`（崩溃报告）

  如果想定位卡住的位置，可以临时在 `config.txt` 里设 `eager_log 1`，日志就会逐行写盘，查完再改回 `0`。
  如果确定是自编引擎的问题，拿到 APK 后用 `-ApkPath` 方式重新组装即可对比。

更多技术细节见 [V0115_NOTES.md](V0115_NOTES.md)。
