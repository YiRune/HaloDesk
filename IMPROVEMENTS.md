# HaloDesk（原 Lume SE）完整改进与演进清单

本文档系统汇总 **HaloDesk v1.0.0**（含前身 **Lume SE v1.0.0 – v1.0.3**）基于上游项目 [HloongDev/Lumedesktop](https://github.com/HloongDev/Lumedesktop) **v1.1.7**（提交 `f1711d705f760070d8e2162026c8114359aaddac`，AGPL-3.0）演进以来的全部**新增功能、交互优化、性能降耗、Bug 修复、精简移除项与开源合规改造**。

---

## 总览对照

| 维度 | 上游基线（Lumedesktop v1.1.7） | HaloDesk v1.0.0（当前版本） |
| :--- | :--- | :--- |
| **定位与联网策略** | 含壁纸库、账号登录、VIP 提示、自动更新与远端公告 | **100% 本地优先**：零账号登录、零云端同步、零更新弹窗、零后台公告轮询 |
| **品牌与运行命名空间** | `Lume` / `LumeShell.exe` / `%LOCALAPPDATA%\Lume` | 独立品牌 **HaloDesk**：`HaloDesk.exe`、`HaloDeskIconHost.exe`、`HKCU\Software\HaloDesk`、`%LOCALAPPDATA%\HaloDesk`（支持从 `LumeSE` / `Lume` 无损自动迁移） |
| **无线外设电量** | 无原生多品牌外设电量系统 | 内置 **140+ 驱动**纯 C++17 引擎，覆盖桌面组件、灵动岛与控制中心 |
| **多显示器与热插拔** | 跨屏 / 混 DPI / 热插拔易发生组件推偏与覆盖 | **完整拓扑记忆**（`display-layouts.json`）+ 250ms 稳定复检 + 抗 `WM_DPICHANGED` 覆盖修复 |
| **开机自启与任务栏** | 普通注册表自启；提权环境下任务栏核心易报错 | **高优先级登录计划任务**（无 UAC 秒启）+ 任务栏核心自动降权至 Medium IL |
| **组件材质** | 液态玻璃 / 磨砂玻璃 / 无材质 | 新增原生本地壁纸采样 **亚克力（Acrylic）** 材质 |
| **体量与常驻开销** | 720 个 UI 文件；主程序 `11.73 MB`；Working Set `175.6 MB` | 精简 **4,462** 个冗余文件（`-1,138,965` 行）；**267** 个 UI 文件（`-62.9%`）；实测 CPU/内存显著下降 |

---

## 一、全新新增功能

### 1.1 原生无线外设电量监控系统（纯 C++17 自包含）
- **集成 140+ 驱动引擎**：直接静态集成 [BatteryHub](https://github.com/krisgfx9/Wireless-Device-Battery-Monitor)（GPL-3.0）的纯 C++17 驱动引擎（`native-rebuild/vendor/wireless-battery/`，编译目标 `lume-wireless-battery-drivers`，以 `/W3 /permissive-` 与主工程 `/W4 /WX` 隔离），无需安装或运行外部 `BatteryHub.exe` / `headsetcontrol.exe`。
- **支持设备范围**：覆盖蓝牙、2.4G 无线接收器、HID/USB 无线鼠标、键盘、耳机、手柄以及本机笔记本 ACPI 电池。
- **全场景 UI 接入**：
  - **独立「设备电量」桌面组件**：提供 3 种 Direct2D 渲染样式（列表、环形网格、紧凑横条），支持隐藏设备管理、设备别名与真实 HID 产品名识别（例如 `MCHOSE G7`）。
  - **灵动岛展开卡片与提醒胶囊**：新增 `ExpandedWidget::DeviceBattery`（同样支持 `cards` / `rings` / `bars` 3 种样式）以及外设连接、低电量、充满电实时提醒胶囊。
  - **控制中心集成**：控制中心底部外设电量胶囊与蓝牙设备列表电量指示。
- **智能充电与功耗策略**：
  - **充电中屏蔽不准百分比**：无线外设充电中（未充满）时不回填旧缓存、不显示失真百分比与进度条，统一显示 **「充电中」**（环形样式改用半透明圆形底板），充满后照常触发灵动岛提醒并恢复 `100% ✓`（本机笔记本 ACPI 电池仍正常显示充电百分比）。
  - **事件与自适应轮询**：监听 `WM_DEVICECHANGE`、`WM_POWERBROADCAST`（`PBT_APMPOWERSTATUSCHANGE` 250ms 内即时刷新电源插拔状态）与 Logitech HID++ 推送；仅在有可见无线外设充电时缩短至 8 秒轮询，拔线或充满后恢复基础间隔。
  - **全屏 / 最大化暂停**：新增「全屏时暂停检测」与「窗口最大化时暂停检测」开关，避免游戏或全屏视频期间产生不必要 HID 探测。
- **独立持久化缓存**：缓存路径迁至 `%LOCALAPPDATA%\HaloDesk\wireless-battery\autodetect2.tsv` 与 `HKCU\Software\HaloDesk\WirelessBattery\G435`。

### 1.2 多显示器拓扑布局记忆（`display-layouts.json`）
- 按**完整显示器拓扑**（各显示器位置、分辨率、DPI 缩放、主副屏标识拼接而成的拓扑键）独立保存并恢复每个组件的位置、尺寸与缩放。
- 笔记本单屏与外接多屏切换时，两套布局相互独立持久化于 `%LOCALAPPDATA%\HaloDesk\display-layouts.json`，互不覆盖。
- 全面覆盖 13 类桌面组件与界面：`clock`（时钟）、`weather`（天气）、`organizer`（图标收纳）、`device-battery`（设备电量）、`calendar`（日历）、`performance`（性能）、`almanac`（黄历）、`spectrum`（音频频谱）、`today-todo`（今日待办）、`countdown`（倒数日）、`time-progress`（时光）、`pomodoro`（番茄钟）以及 `music-desktop`（桌面音乐控制）。

### 1.3 桌面组件智能防重叠、跨屏磁吸与锁定统一规范
- **防重叠与磁吸对齐**：新组件首次放置、用户手动拖拽或缩放时，自动执行防重叠避让与跨屏幕边缘磁吸对齐（`snap_geometry.h` / `widget_snap_controller.h` / `widget_placement.h`）。
- **无材质模式视觉优化**：在 `material: "none"`（无材质）模式下，鼠标悬停或缩放组件时显示微边框以明确可交互边界。
- **锁定状态去关闭按钮**：所有桌面组件开启「锁定位置」后，统一隐藏右上角 `×` 关闭按钮，防止误触关闭。

### 1.4 高优先级无 UAC 开机自启与任务栏降权隔离架构
- **三级开机自启**：在「设置 → 通用 → 开机自启」提供三档控制：
  1. 关闭自启；
  2. 普通注册表自启（`HKCU\Software\Microsoft\Windows\CurrentVersion\Run\HaloDesk` -> `"...\HaloDesk.exe" --tray-only`）；
  3. **高优先级登录计划任务**（一键注册 `HaloDesk Startup (<User>)`，`TASK_TRIGGER_LOGON` + `TASK_RUNLEVEL_HIGHEST` + `Priority=3`），绕过 Explorer 开机延迟，登录即刻静默加载，无 UAC 弹窗，并自动清理残留 `RUNASADMIN` 兼容层标志（避免 `0x800702E4` 冲突）。
- **任务栏核心自动降权隔离**：高权限模式下，主进程可直接在 Dock 运行区唤醒或操作管理员权限软件（如系统工具、硬件监控等）；同时 `TaskbarCoreProcess` 自动检测提权状态，通过复制 `explorer.exe` 令牌（`CreateProcessWithTokenW`）将透明任务栏核心 `LumeTaskbarCore.exe` 降权至 Medium IL 启动，彻底避免 `0x80070005` / `0x800401E3` XAML 接入失败错误。

### 1.5 原生亚克力材质（Acrylic）
- 在原有的液态玻璃（Liquid Glass）、磨砂玻璃（Frosted Glass）和无材质之外，为 Dock、灵动岛与全部桌面组件新增基于本地壁纸采样的原生 **亚克力（`Acrylic`）** 材质选项与模糊/着色调节。

### 1.6 独立品牌命名空间、无损迁移与安装包流水线
- **完整隔离**：独立可执行程序（`HaloDesk.exe`、`HaloDeskIconHost.exe`、`HaloDeskSetupShutdown.exe`）、单例互斥锁（`Local\HaloDeskShell1021`）、注册表（`HKCU\Software\HaloDesk`）、数据目录（`%LOCALAPPDATA%\HaloDesk`）及 WebView2 用户目录。
- **自动无损迁移**：首次运行 HaloDesk 时自动检测 `%LOCALAPPDATA%\LumeSE`（若无则回退检测 `%LOCALAPPDATA%\Lume`），以只读复制方式迁移偏好设置、多屏拓扑 `display-layouts.json`、日程待办、无线外设缓存与 `dock-preferences.json`（自动重写内部快捷方式路径），原目录保持原封不动。
- **标准化打包流水线**：新增 `native-rebuild/packaging/HaloDeskSetup.iss`（Inno Setup 6）与 `native-rebuild/tools/build-installer.ps1`，支持编译后校验 267 份双副本 UI 资源完整性、自动安全关闭旧进程并移开占用 DLL、直接覆盖升级且字节级保留用户设置，安装包内自动附带 `LICENSE`、`THIRD-PARTY.md`、`WirelessBattery-LICENSE.txt` 等全部声明文件。

---

## 二、深度优化与交互体验改进

### 2.1 Dock 栏与 Launchpad（应用界面）
- **高刷抗卡顿重绘优化**：修复前台存在高负载窗口时鼠标滑过 Dock 悬停放大的卡顿问题——动画期间改用快速线性采样（`LINEAR`）、单次拷贝 `UpdateLayeredWindow`、跳过空闲 Dock 广播、`desktop_level.h` 窗口事件仅订阅前台 `(pid, tid)`、`glass-wake.h` 过滤非重叠自进程唤醒（Lume SE 阶段实测 Dock 悬停单帧耗时由 `12.41–26.45 ms` 降至 `1.81–2.03 ms`，空闲 UI 线程 CPU 由 `234.4 ms` 降至 `31.2 ms/2s`）。
- **Windows 11 风格精简右键菜单**：Dock 运行区右键菜单精简为 `[应用图标] 应用名称` 与 `关闭窗口`，并居中悬浮停靠于对应图标正上方。
- **Launchpad 主题与滚轮翻页**：
  - 「启动台」更名为「应用」；将「此电脑 / 控制面板 / 回收站」收拢至 Launchpad，精简 Dock 独立系统入口；
  - 新增深色 / 透明主题（`launchpadTheme`）切换；
  - 新增 `LaunchpadWheelPager`，解决 144Hz 帧消息饿死 `WM_MOUSEWHEEL` 的问题，支持刻度滚轮与无级平滑滚轮分级阈值及反向清零。
- **内置图标重绘**：重绘「应用 / 控制中心 / 系统托盘」三枚纯透明底 Windows 11 Fluent Blue 极简图标。

### 2.2 桌面图标收纳（Organizer）
- **分类直达与清理**：取消鸡肋的「新增」分页，桌面快捷方式自动归入「桌面」页、普通文件/文件夹自动归入「文件」页（自动迁移旧版「新增」页内容）；文件被删除后自动清理 `dismissed` 残留路径，避免重建同名文件/文件夹不再自动收录。
- **大图标与 Dock 风格悬停放大**：图标缩放上限由原版提升至 **200%**（`50% ~ 200%`）；移除生硬灰底悬停框，新增中心 **1.48×**（列表 **1.32×**）悬停放大、按缩放升序绘制、邻近图标径向推开、首行文字避让，并在设置页提供 **「悬停放大」**（`hoverMagnify`）独立开关。

### 2.3 灵动岛（Dynamic Island）微信 / QQ 通知体验
- **原生 UIA 托盘与 Win11 `^` 溢出托盘唤醒**：
  - 微信（Qt 5.15）或 QQ 隐藏在托盘、折叠在 Win11 `^` 溢出托盘（`TopLevelWindowForOverflowXamlIsland` / `NotifyIconOverflowWindow`）或最小化时，自动通过 Windows UI Automation 搜索 `NotifyItemIcon`（严格排除微信输入法/QQ音乐等无关进程）触发原生托盘图标唤醒。
  - 彻底避免原版 `ShowWindow + RDW_UPDATENOW` 导致的 Qt 5.15 微信界面假死与无法跳转未读聊天问题，且严禁在进程已存在时重复拉起可执行文件弹出空白扫码登录窗。
- **屏幕可见性智能抑制**：通过 `IsNotificationAppVisibleOnScreen` 结合跨双屏 GDI `CombineRgn` 遮挡计算（未遮挡面积 `>= 30%` 视为可见），窗口已在前台或可见时不再重复上岛；用户主动切回聊天窗口时立即消除对应排队/展示胶囊。
- **层级与沉浸隐藏**：灵动岛展开或弹出重要胶囊时提升至 `HWND_TOPMOST` 防止被普通窗口遮挡；同时在 `window_layer_policy.h` 增加当前显示器最大化窗口检测，配合全屏隐藏开关自动避让。
- **可调提醒冷却**：设置页新增 **「提醒冷却」**（`messageCooldownSeconds`，`1–45` 秒可调，默认 30 秒）。

### 2.4 架构精简与运行时低开销改造
- **物理裁剪死代码**：共移除 **4,462** 个历史冗余文件（约 **-1,138,965** 行代码），彻底去除与本地轻量定位无关的重量级依赖。
- **6 项运行时低开销改造**：
  1. 灵动岛空闲折叠状态下跳过软件 Direct2D 重绘与分层窗口表面上传；
  2. 通知监听缓存已忽略的 Toast ID，消除重复 WinRT `E_NOTIMPL` 异常风暴并降低轮询频率；
  3. 桌面层级策略定时器由 `250ms` 放宽至 `1000ms`（空闲 `2000ms`），状态未变化时跳过全窗口遍历；
  4. 无线外设充电期间消除无意义双轮询；
  5. 启动台拖拽与开关动画期间使用快速线性缩放并延迟冗余表面上传；
  6. 系统媒体会话（SMTC）采用自适应轮询，外置歌词线程与桌面音乐 1Hz 定时器按需启停。
- **Lume SE 阶段实测对比**（`LumeShell` 上游基线 vs 精简优化后同配置实测）：
  - 主程序体积：`11.73 MB` → **`9.45 MB`**（`-19.4%`）
  - 前端 UI 文件数：`720` → **`267`**（`-62.9%`）
  - Working Set 内存：`175.6 MB` → **`129.3–137.1 MB`**（`-22% ~ -26%`）
  - Private RAM：`111.7 MB` → **`76.0–79.2 MB`**（`-29% ~ -32%`）
  - 稳态空闲 CPU（单核参考）：`~10.0%` → **`5.68%`**

---

## 三、关键稳定性与多显示器 Bug 修复

### 3.1 多显示器热插拔与混 DPI 偏移彻底修复（HaloDesk v1.0.0 最新）
针对“拔掉外接显示器切回笔记本单屏或重新接入双屏时桌面组件发生偏移”的顽疾，完成了从底层窗口到全部 13 类组件会话的彻底修复：
- **消除已定位组件的防重叠误推偏**：将 `native_widget_window.cpp` 中的 `snap.AvoidOverlap(*rect)` 严格限制在**首次创建的全新未放置组件**（`!prefs.placed`），`Start()` 与 `WorkAreaChanged()` 阶段绝不再互相推挤已定位组件并污染坐标。
- **修复 `WM_DPICHANGED` 过渡矩形覆盖与 3 次 DPI 稳定收敛**：仅当用户处于主动拖拽/缩放（`s->interacting`）时才采纳 Windows 给出的 `suggested_rect`，禁止在 `s->configuring` 期间用临时过渡矩形覆盖 `Place()` 目标位置；在 `Place()` 中加入最多 3 轮 DPI 变化稳定重试，并使用 `MonitorFromRect`（而非仅左顶点 `MonitorFromPoint`）判定目标显示器。
- **始终重载拓扑布局 + 250ms 稳定复检**：为通用桌面组件（`TopologySettleTimer`）、时钟（`NativeClockWindow`）与日历（`NativeCalendarWindow`）统一引入 `WM_DISPLAYCHANGE` / `SPI_SETWORKAREA` / `WM_DPICHANGED` 后的 250ms 稳定复检与拓扑重载，并在 `restoringTopology` 期间屏蔽误写 `SaveDisplayLayout`。
- **补全缺失 `layoutKey` 与会话回写同步**：为 `device-battery`、`calendar`、`performance`、`almanac`、`spectrum`、`today-todo`、`music-desktop` 补全 `layoutKey`，修复 `Restore()` 时未把恢复后的 `window.PreferredBounds()` 同步回 Session 偏好与 `organizer_session.cpp` `CaptureBounds()` 的问题，并将 `display-layouts.json` 纳入 `UserDataFiles::OwnedFile` 确保迁移和更换数据目录时完整保留。
- **修复日历模态调色并发锁死**：为 `calendar_session.cpp` 的 `SetMaterialChanged` 回调补齐 `!editing_` 防护，消除模态颜色选择器打开期间异步材质事件触发错误回包的竞态（已由单测与实机拔插显示器验证通过）。

### 3.2 其他关键稳定性修复
- **修复 `Win+D` 液态玻璃残影**：`glass-scene.h` 遇到 `desktopHost` 时立即 `break`，避免桌面最小化瞬间玻璃层误采样残影。
- **修复 Windows 11 系统托盘按钮失灵与无法二次收起**：`system_controls.cpp` 适配 `SystemTray.AccentButton` / `SystemTray.NormalButton`，通过 UIA RawView Fluent 字形跨语言识别溢出箭头并实现 `ToggleTrayOverflow`（结合 `DWMWA_CLOAKED` 状态判断与 `SetForegroundWindow(GetShellWindow())`）。
- **修复早启动托盘未就绪导致主进程自杀退出**：当高优先级开机自启快于 Explorer 托盘就绪时，`ApplicationTray::Create()` 不再返回致命 `false` 导致进程 2 秒后退出；同时为全部 4 个系统监听窗口补齐 `ChangeWindowMessageFilterEx` UIPI 放行（`TaskbarCreated`、`TrayOpenMessage`、`WM_COPYDATA`），并支持极早开机时 `TaskbarCoreProcess` 退避重试与覆盖安装自动刷新计划任务。
- **修复锁定时意外缩放**：统一确保所有桌面组件与日历在锁定状态下禁止拖拽调整大小。
- **构建与隔离测试修复**：修复 `StageUi.cmake` 更新 `ui_integrity_manifest.h` 后未自动重编 `ui_integrity.cpp` 的 `OBJECT_DEPENDS` 依赖缺陷；将任务栏核心 Explorer 令牌降权精确限定为 `LumeTaskbarCore.exe`，避免提权终端运行私有桌面单元测试夹具时误走降权失败。

---

## 四、精简移除项清单

为实现轻量、零打扰与纯本地化，已从源码树及安装包中彻底移除以下模块：
1. **静态 / 动态壁纸库与 `mpv` 视频播放依赖**：移除「我的壁纸 / 官方壁纸」、壁纸轮播及相关解码/渲染管线，默认首页直达「桌面美化」。
2. **云端账号、登录与会员系统**：移除标题栏登录按钮、头像/VIP 菜单、设置页账号面板、登录弹窗及相关后端 `AccountSession` 生产逻辑。
3. **自动更新与云端公告推送**：移除后台更新轮询、灵动岛更新提醒、开机远端官方消息拉取、反馈/日志上传入口及 `lumedesktop.com` 默认联机策略。
4. **已停用的内置 Folia 3D 音乐可视化器与 Node 运行时**：移除庞大的内置 Node 运行时及全套 3D WebGL 可视化资源（仅保留轻量的外置播放器实时歌词协议适配层）。
5. **低频/冗余小模块**：移除轮盘菜单（Wheel Menu）、便签（Notes）组件、独立最小化会话以及部分测试/演示媒体资源（如 `showcase/`、废弃 `dr-flac` 文档等）。

---

## 五、开源合规、品牌重塑与构建验证记录

- **AGPL-3.0 §7(e) 商标合规**：
  - 启用独立项目名称 **HaloDesk**、100% 原创深蓝/冰青液态玻璃光环棱镜图标（`halodesk.ico`、`docs/assets/halodesk-icon.png`、通知身份图标、纯白灵动岛徽标及设置页内嵌矢量 Logo `HALODESK_LOGO`）。
  - 完整保留 `LICENSE`（AGPL-3.0）及所有第三方版权与许可声明，在 [`THIRD-PARTY.md`](THIRD-PARTY.md) 系统列出 BatteryHub（GPL-3.0）、TranslucentTB 2026.2（GPL-3.0）、Folia Major（AGPL-3.0）、GeoNames（CC BY 4.0）、AndroidLiquidGlass（Apache-2.0）、WebView2 SDK 等全部归属与限制说明。
- **隐私与静态审计**：全仓清理个人路径、用户名残留、无用大文件与敏感凭据，重置为干净单提交历史（`.git` 体积由 `165.77 MiB` 压缩至 `23.02 MiB`）。
- **构建与测试验证（HaloDesk v1.0.0）**：
  - `cmake --build ... --clean-first` Release 全量编译（MSVC `/W4 /WX`，474 步）**0 错误 0 警告通过**；
  - `ctest -j 1` 执行 **15/15 项核心 C++ 单元测试全部通过**（含 `lume-display-layout-memory-test`、`lume-widget-display-restore-test`、`lume-native-widget-window-test`、`lume-native-clock-window-test`、`lume-native-calendar-window-test`、`lume-calendar-session-test`、`lume-taskbar-runtime-test`、`lume-device-battery-model-test`、`lume-ui-integrity-test` 等）；
  - 修改后的 8 个前端 `native-rebuild/ui/*.js` 文件全部通过 `node --check` 语法校验（注：未单独运行 `node --test` 全量 JS 单测套件）；
  - 最终安装包：`HaloDesk-Setup-1.0.0.exe`（`29,812,057` bytes / `28.43 MB`，SHA-256：`FEB1B1CCF87E47ED5CA12F5F87400FEF035C5DFEB877630AA1397C380B7EB223`）。
