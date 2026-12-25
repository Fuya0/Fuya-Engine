# Fuya Engine

用 C++20 写的原生 2D 游戏运行时，当前为 Windows x64 第一阶段原型。引擎库和两个交互示例分别编译，窗口里可以直接切换 **引力靶场** 与 **高速碰撞**。

## 运行

从 [Releases](https://github.com/Fuya0/Fuya-Engine/releases) 下载 Windows x64 压缩包，解压后双击 `FuyaEngine.exe`。保留同目录的 `SDL3.dll` 和 `SDL3-LICENSE.txt`。开发和验证环境为 Windows 11，目标系统为 Windows 10 / 11 x64。无需安装浏览器、Node.js 或游戏编辑器。

| 操作 | 效果 |
| --- | --- |
| WASD 或方向键、鼠标左键 | 移动飞船，朝指针方向发射探针。虚线根据引力预估弹道 |
| 空格或 P、句号键 | 暂停或继续，暂停时逐个推进逻辑步 |
| R、F11、Esc | 重置当前场景，切换全屏，退出全屏 |
| 顶部标签 | 切换独立场景，清理旧输入，并从初始状态开始 |
| 高速碰撞场景的轨道 | 点击移动两条轨道的靶心，比较同一发射条件下的命中结果 |

也可以直接运行 `FuyaEngine.exe --sweep` 打开碰撞演示。

## 看得见的问题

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
| [Canvas](include/fuya/canvas.hpp) 和 [图形实现](src/canvas.cpp) | Direct3D 11 交换链、Direct2D 绘图、DirectWrite 排版、WIC 截图 |
| [应用入口](examples/main.cpp) 和 [示例切换](examples/lab.cpp) | 注册场景、共享工具栏、切换与复位 |
| [引力靶场](examples/orbit) 和 [高速碰撞](examples/sweep) | 两份独立的场景状态、运动规则和绘制代码 |
| [自动化测试](tests) | 时间推进、输入顺序、视口换算、碰撞、场景切换和数值回归 |

接入新游戏时，链接 `Fuya::Runtime`，派生 `fuya::Scene`，实现 `reset`、`update` 和 `draw`。用 `ui` 拦截控件事件，调用 `fuya::run(scene, window)` 进入宿主。规则、贴图和关卡应留在游戏侧。引擎内部不引用任何具体示例。

## 构建与验证

开发机需要 Visual Studio 2022 的 C++ 桌面组件、Windows SDK、CMake 3.24 以上和 PowerShell。构建脚本会寻找 VS 自带的 CMake，首次下载并核对 SDL3 官方 MSVC 开发包的 SHA-256。生成目录统一在项目内的 `.codex`，不随 Git 提交。

```powershell
.\scripts\build.ps1
.\.codex\bin\FuyaEngine.exe
```

- `scripts\build.ps1 -CoreOnly` 只编译和测试标准库核心。其他平台可用 CMake 配置 `-DFUYA_DESKTOP=OFF`，本次仅验证了 Windows。
- `scripts\smoke.ps1` 启动两个隐藏的原生窗口，分别检查暂停、单步、限步、窗口尺寸、模拟点击和场景结果。在 `.codex\qa` 输出两张实际渲染的 PNG。点击走宿主事件处理函数，未测量真实鼠标到屏幕的硬件延迟。
- `scripts\package.ps1` 依次执行 Release 构建、CTest、窗口测试和打包，产出 `.codex\artifacts` 内的 ZIP 与 SHA-256 校验值。

## 依赖与参考

窗口与键鼠事件使用 [SDL 3.4.22 官方开发包](https://github.com/libsdl-org/SDL/releases/tag/release-3.4.22)。随发布包保留其 zlib 许可文本。图形和文字使用 [Windows 图形接口](https://learn.microsoft.com/en-us/windows/win32/direct2d/devices-and-device-contexts)。程序的时间推进、输入缓冲、场景接口、碰撞查询及实验逻辑均在本仓库实现。

设计时参考了 [SDL 高像素密度说明](https://wiki.libsdl.org/SDL3/README-highdpi)、[SDL 键盘状态说明](https://wiki.libsdl.org/SDL3/SDL_GetKeyboardState)、[固定时间步分析](https://gafferongames.com/post/fix_your_timestep/)、[Godot 物理插值说明](https://docs.godotengine.org/en/stable/tutorials/physics/interpolation/physics_interpolation_introduction.html) 和 [Box2D 模拟与连续碰撞说明](https://box2d.org/documentation/md_simulation.html)。Godot 和 Box2D 未作为运行依赖。示例中的图形和效果均由程序绘制。

## 当前边界

本阶段提供运行时和两份可执行示例。碰撞仅覆盖线性运动的点或圆对静态圆。引力采用简化模型，星尘是视觉效果。尚无可视化关卡编辑器、通用刚体解算、纹理资源管线、音频、脚本热更新和跨平台发布。下一步优先验证图片精灵、图集、音频和可保存的关卡数据，让新的 2D 游戏复用现有底层。
