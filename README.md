# Fuya Engine 0.2

面向 Windows x64 的 C++20 原生 2D 运行时。仓库中有两个独立应用，它们链接同一份 `Fuya::Runtime`。物理实验室验证时序、输入和碰撞。神庙祖玛验证完整游戏的关卡、图形、音效、存档和编辑能力。

## 运行

从 [v0.2.0 预览版](https://github.com/Fuya0/Fuya-Engine/releases/tag/v0.2.0) 下载 ZIP，先完整解压，再打开应用。保留同目录的 `assets`、`SDL3.dll` 和 `SDL3-LICENSE.txt`。程序在 Windows 11 x64 验证，无需浏览器、Node.js 或游戏编辑器。

| 文件 | 内容 |
| --- | --- |
| `FuyaTemple.exe` | 神庙祖玛，包含三座庭院、轨道编辑器与本地存档 |
| `FuyaEngine.exe` | 物理实验室，包含引力靶场和高速碰撞 |

两个程序都支持 F3 性能面板和 F11 全屏。画面右下角或 F3 面板会标明 GPU 或 WARP。

## 神庙祖玛

第一关默认处于等待发射状态。瞄准右上方的两颗红珠，左键打出第一发。红珠消除后，两侧紫珠、黄珠依次回吸。标准开局获得 300、600、900 分，共 1800 分。全程可离线游玩。

| 操作 | 效果 |
| --- | --- |
| 鼠标移动、左键 | 瞄准并射击。靠近石蛙中心点击可换珠 |
| 右键或空格 | 交换当前和下一颗珠子 |
| 左右方向键、Shift、回车 | 旋转方向、慢转、发射 |
| F | 使用流沙咒。冰封和爆炸珠随珠链补入 |
| P、Esc、R | 暂停或继续，退出全屏或返回，重开当前关 |
| Tab、E | 打开关卡地图、编辑当前轨道 |

青藤庭院、潮汐回廊、太阳祭坛均可从地图直接进入。程序也支持 `--river`、`--sun`、`--editor` 启动参数。首次发射或操作控件后开始播放原游戏背景音乐，顶部可单独开关音乐和音效。

### 修改关卡

按 E，拖动金色锚点、绿色贝塞尔手柄或石蛙中心。在底部调节速度。Z 和 Y 撤销或重做，最多保留 64 次修改。按 Enter 或点击“保存并试玩”替换当前关的自定义轨道，按 Esc 放弃本次编辑。点击“原始路线”后保存可恢复默认。此编辑器可以修改三张已有地图，当前还不能增减曲线段或创建全新关卡。

- 自定义轨道保存在游戏程序旁的 `.codex/player/route-1.fcurve` 至 `route-3.fcurve`，分数和声音设置在 `player.txt`。升级前保留这个目录。与网页版和旧桌面版的进度互相独立。
- 轨道文本第一行为 `FUYA_CURVE 1`，接着保存起点、标记点、速度、段数。每段按两个控制点和一个终点的顺序保存六个坐标值。先写临时文件，再替换存档。无效存档回退到内置关卡，原文件保留。
- 游戏验证长度、坐标、速度与石蛙到路线的距离。用户自制路线仍需实际试玩验证难度。测试能通关的是三条内置路线。

## 物理实验室

| 操作 | 效果 |
| --- | --- |
| WASD 或方向键、鼠标左键 | 移动飞船，朝指针方向发射探针。虚线根据引力预估弹道 |
| 空格或 P、句号键 | 暂停或继续，暂停时逐个推进逻辑步 |
| R、F11、Esc | 重置当前场景，切换全屏，退出全屏 |
| 顶部标签 | 切换独立场景，清理旧输入，并从初始状态开始 |
| 高速碰撞场景的轨道 | 点击移动两条轨道的靶心，比较同一发射条件下的命中结果 |

也可以直接运行 `FuyaEngine.exe --sweep` 打开碰撞演示。

### 可以直接验证的问题

1. **帧率改变，物体会跑得更快吗？** 靶场中依次切换同步、30 FPS 和 60 FPS。逻辑按 120 Hz 前进，渲染可以在相邻状态间插值。速度按钮会单独改变模拟时间。平均帧时和 FPS 取自同一个约 350 ms 的实测窗口，折线记录最近 100 帧的帧间隔。
2. **卡顿后要不要一次补完所有更新？** 点击“模拟卡顿”向时钟额外注入 500 ms，界面线程仍可响应。单帧最多补 12 次，即 100 ms 模拟时间。超出的完整逻辑步舍弃并计入右侧累计值。代价是长时间卡顿后模拟时间会落后于真实时间。这一策略适合本地实时游戏，不能直接用于要求严格同步的联网对战。
3. **快速点击、缩放与黑边。** 按下与抬起按序入队，避免只读最终按键状态时丢掉一次短点击。最多保留最近 256 条事件。绘图和瞄准共用同一个等比缩放变换。失焦时清理输入，恢复后不补后台时间。
4. **为什么高速探针会穿过目标？** 切到“高速碰撞”，保持每步 96 px。靶心在 x = 648，附近的采样点为 600 和 696，均相距 48 px。探针与靶半径之和为 24 px。只查端点会跳过目标，线段扫圆在 x = 624 首次接触。将靶移到 600 附近，两种方法都能命中。为便于观察，画面用 1/12 速展示各采样步。
5. **显示设备出错。** 首选 D3D11 硬件设备。创建失败时尝试 WARP 软件设备，界面右下角标识当前后端。设备丢失后重新建设备资源。软件路径可能较慢。

## 源码与复用

| 位置 | 职责 |
| --- | --- |
| [Fuya::Core](include/fuya/core.hpp) | 向量、视口变换、固定时钟、输入序列、线段与圆的首次接触 |
| [Fuya::Runtime](include/fuya/runtime.hpp) | Scene 接口、控制状态、帧统计与原生窗口主循环 |
| [Canvas](include/fuya/canvas.hpp) 和 [图形实现](src/canvas.cpp) | Direct3D 11 交换链、Direct2D 绘图、路径缓存、PNG 精灵与图集、DirectWrite 排版、WIC 截图 |
| [声音与粒子](include/fuya/effects.hpp) | 16 路短音效、独立音乐循环、静音与音高控制、最多 512 个粒子 |
| [曲线与编辑记录](include/fuya/curve.hpp) | 三次贝塞尔控制点、锚点联动、撤销重做、版本化文件读写 |
| [神庙祖玛](examples/temple) | 游戏规则、轨道编辑界面、HUD、交互与绘制，图集和关卡背景位于 assets/temple |
| [应用入口](examples/main.cpp) 和 [示例切换](examples/lab.cpp) | 注册场景、共享工具栏、切换与复位 |
| [引力靶场](examples/orbit) 和 [高速碰撞](examples/sweep) | 两份独立的场景状态、运动规则和绘制代码 |
| [自动化测试](tests) | 时间推进、输入顺序、视口换算、碰撞、场景切换和数值回归 |

接入新游戏时，链接 `Fuya::Runtime`，派生 `fuya::Scene`，实现 `reset`、`update` 和 `draw`。用 `ui` 拦截控件事件，调用 `fuya::run(scene, window)` 进入宿主。可通过 open 和 close 管理依赖音视频子系统的资源，通过 focus 和 shortcut 处理失焦及快捷键。游戏规则和关卡留在应用侧。引擎内部不引用任何具体示例。

## 构建与验证

开发机需要 Visual Studio 2022 的 C++ 桌面组件、Windows SDK、CMake 3.24 以上和 PowerShell。构建脚本会寻找 VS 自带的 CMake，首次下载并核对 SDL3 官方 MSVC 开发包的 SHA-256。生成目录统一在项目内的 `.codex`，不随 Git 提交。

```powershell
.\scripts\build.ps1
.\.codex\bin\FuyaTemple.exe
```

- `scripts\build.ps1 -CoreOnly` 只编译和测试标准库核心。其他平台可用 CMake 配置 `-DFUYA_DESKTOP=OFF`，本次仅验证了 Windows。
- `scripts\smoke.ps1` 依次运行六个隐藏窗口用例，覆盖三个庭院、轨道编辑器和两个物理示例，检查暂停、单步、限步、窗口尺寸、模拟点击和场景结果。在 `.codex\qa` 输出六张实际渲染的 PNG。点击走宿主事件处理函数，未测量真实鼠标到屏幕的硬件延迟。
- `scripts\package.ps1` 依次执行 Release 构建、CTest、窗口测试和打包，产出 `.codex\artifacts` 内的 ZIP 与 SHA-256 校验值。

## 依赖与参考

窗口与键鼠事件使用 [SDL 3.4.22 官方开发包](https://github.com/libsdl-org/SDL/releases/tag/release-3.4.22)。随发布包保留其 zlib 许可文本。图形和文字使用 [Windows 图形接口](https://learn.microsoft.com/en-us/windows/win32/direct2d/devices-and-device-contexts)。程序的时间推进、输入缓冲、场景接口、碰撞查询及实验逻辑均在本仓库实现。

设计时参考了 [SDL 高像素密度说明](https://wiki.libsdl.org/SDL3/README-highdpi)、[SDL 键盘状态说明](https://wiki.libsdl.org/SDL3/SDL_GetKeyboardState)、[固定时间步分析](https://gafferongames.com/post/fix_your_timestep/)、[Godot 物理插值说明](https://docs.godotengine.org/en/stable/tutorials/physics/interpolation/physics_interpolation_introduction.html) 和 [Box2D 模拟与连续碰撞说明](https://box2d.org/documentation/md_simulation.html)。Godot 和 Box2D 未作为运行依赖。物理实验室的图形均由程序绘制。

### 游戏来源与迁移范围

本项目直接迁移同一作者工作区中的 [Temple Marbles](https://github.com/Fuya0/temple-marbles/tree/bdaff14) 的三关数据、规则、原创美术与声音。已有 WebP 图转成透明或不透明 PNG。用旧版绘制函数离线导出 5 色、3 种珠型的图集以及底座和效果贴图。原来的 impact.wav 按音效表拆为八个 PCM 片段，courtyard.mp3 转为 24 kHz 双声道 WAV。游戏运行时不加载旧版脚本或网页。Windows 使用系统字体。

## 验收与边界

- CTest 运行核心、物理实验室、曲线、音效、游戏规则和游戏交互六组测试。声音测试使用 SDL 虚拟设备。原生窗口验收关闭音频并隔离存档。
- [规则测试](tests/temple_tests.cpp) 覆盖第一关三连锁 1800 分、第二关穿隙奖励、三关自动通关、闲置失败、快速发射、冻结与爆炸。自动玩家使用确定性随机种子，正式游戏使用运行时种子。
- [应用测试](tests/temple_scene_tests.cpp) 检查自定义路线重载、取消修改、异常文件回退、输入隔离、暂停与失焦。
- 当前主机和渲染后端面向 Windows x64。尚未提供网页版导出、通用刚体求解、脚本热更新和通用场景编辑器。此预览版未做商业代码签名。
