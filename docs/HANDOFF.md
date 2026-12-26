# HaloDesk 新功能开发交接

更新于 2026-12-27。换回反重力请先读 [反重力接手说明](ANTIGRAVITY-HANDOFF.md)。v2.2.0 正式版为 `6ac4919`。交接时本机程序为 `0df6377`，修复版 `f474825` 已构建，尚未安装或发版。下文保留历史记录。

## 新会话从哪里开始

1. 先读仓库根目录的 [AGENTS.md](../AGENTS.md)，再读本文。构建环境见 [BUILDING.md](../BUILDING.md)。
2. 新主工作区为 `D:\lume_se-antigravity`，分支为 `YiRune/antigravity-next`。原 Orca 工作区为 `scylla`，分支为 `YiRune/feature-next`。两者共享 `D:\lume_se\.git`，切勿删除主仓库。主仓库的本地 `main` 仍在较早的 `c9c4888`。
3. 新功能以 `cd1a026` 为起点。`saithe`、`albacore`、`periwinkle` 分别使用 `YiRune/feature-next-<工作区名>`，调色板与 Rust 构建模块来自 `YiRune/smooth-palette`。这些工作区的改动已按文件整合到主控，继续开发前先核对实际 Git 状态，避免用旧文件覆盖集成修正。只让一个会话负责主工作区的编译、桌面测试和集成。

在当前工作区根目录运行以下只读检查。最后一条命令返回 0 表示当前分支已包含重构代码。

```powershell
git status --short --branch
git worktree list
git log -2 --oneline
git merge-base --is-ancestor ad1c064 HEAD
```

## Smooth 移植进度

### 2026-12-27 托盘重复项与图像丢失

- 用户手测 `0df6377`，原生托盘 13 项，Smooth 15 格。微信和机械革命控制中心各多一个空白格，Wallpaper 可能回退成 W。继续使用 Smooth，单独改成原生托盘的尝试已撤回。
- `f474825` 统一两侧名称首尾空白处理，优先沿用仍有效的注册和节点对应关系。对应用未给出提示而 Windows 补全的名称，若缺图且已有无法匹配的原始注册，暂不新增可疑的重复项。不同来源的相同像素仍能使用，只有来源明确才能认领应用标识。
- 隔离测试、13 个实时节点上的 78 种模拟缺项和 21 种带文件名回退的图像补全组合通过。第 5 个节点可读到 Wallpaper 图像。尚未实测安装后的最终界面、操作与长时间刷新。

### 2026-12-27 按 Windows 实时清单补齐后台应用

- 用户验证 `4eff5af` 后，原生 13 项、Smooth 11 项。NVIDIA 和火绒都没有补齐。`0df6377` 在应用原始注册之外，通过 Explorer 隐藏窗口的 XAML 子窗口读取实时托盘按钮，逐一合并。只使用 UIA 实际存在的按钮，注册表的 PNG 仅提供图像。补充项通过实时目标校验后交由系统执行默认操作与右键菜单。
- 在本机只读取得 13 项，包含缺失两项对应的图像。78 种模拟漏两项组合及隔离测试通过。新程序尚未部署，手测重点见接手说明。

### 2026-12-27 后台应用缺图标的首次修复记录

- v2.2.0 更新后，Windows 仍能按窗口和编号查到两个面板缺失的图标。旧版没有记录首次注册的具体去向。现在确认 Smooth 成为接收窗口后才请求注册，Explorer 晚启动或重建也会处理。
- `rust/tray_recovery.rs` 在后台核对缺失的数字编号。Windows 11 的 `NotifyIconSettings` 只提供候选，必须通过 `Shell_NotifyIconGetRect` 确认实时注册，随后只向缺项所属窗口请求重发。应用原始消息仍决定图标、回调和可见性。只有 GUID 的注册仍依靠正常注册和任务栏重建通知。
- scylla 本地 Release 已构建，6 项 Rust 定向测试和隔离桌面 `lume-dock-tray_host-test` 通过。未部署，待手测更新或重启后的图标和右键菜单。

### 2026-12-27 深色二级菜单和 Dock 收回速度

- `8c1f6ca` 取代上一版 220 ms 的收回方案。Dock、状态岛和图标出入共用随距离变化的弹簧频率，收回用临界阻尼。淡出恢复 Smooth 原先的 140 ms，采用平滑渐隐以免前半程消失过快。弹出、等待时间和面板交还逻辑不变。5 项回归通过，60、120、240 Hz 采样下两个方向到达行程一半的时间差在 1/60 秒内。普通收回实机通过，控制中心自动复测因输入活动中止。用户手动确认正常并要求停止测试。备份在 `build-artifacts/red/deployment-20261227-034303-688`。
- `12b8151` 修复白色窗口前二级菜单发白。Smooth 的嵌套玻璃仍会采样窗口背后的内容。开始和控制中心的电源菜单、开始应用右键菜单和分类浮窗统一使用深色渐变，文字、图标、滚动列表、悬停和焦点随所在层配色。主面板保留主题选择。关闭透明效果后仍使用深色底。
- `e7f424b` 将 Dock 收回淡出从 140 ms 调到 220 ms，位移改用较缓的弹簧。保留展开速度以及面板交还状态岛的时机。150% 单屏实测点击最大化窗口后，控制中心在 427 ms 隐藏，Dock 在 486 ms 开始移动，698 ms 隐藏。
- 收回专项 5 项、面板专项 3 项、Rust 38 项和 266 个界面资源校验通过。实机分别在深色和纯白窗口前打开开始电源菜单并悬停第一行，见 `build-artifacts/coord-clock/power-1c2028.png` 和 `power-ffffff.png`。部署备份在 `build-artifacts/red/deployment-20261227-033829-618`。尚未实测混合 DPI 多屏。

### 2026-12-27 窗口层级和收回时机

- `3b5d64e` 让单按 Win 唤起的 Dock 在开始页停止接收输入时同步收回。保留已有的手动唤起和鼠标悬停。实机投递快捷键消息后约 10 ms 观察到 Dock 移动，约 422 ms 后开始窗口隐藏。
- `5aede2a` 统一识别属于本进程的独立 Dock 面板及其子窗口，沿用 Win+D 已建立的桌面交互状态。切回普通应用仍恢复原本的遮挡规则。实机以最大化窗口遮挡 Dock，按 Win+D 后分别打开日期、开始、电源、托盘、控制中心以及网络、开始、运行应用的右键菜单，两个 Dock 窗口和 4 个桌面组件一直保持可见。验证了托盘提示切换、控制中心拖拽取消和滚轮翻页。
- `926af6b` 撤回 `2de0f57` 对普通收回波浪的改动。鼠标唤起 Dock 后打开状态岛面板，点击外部会先收起当前面板。面板将状态岛交回所属 Dock 后，才结束这次临时唤起。菜单所在显示器、窗口失焦和鼠标消息的先后顺序、关闭动画被打断及减少动态均需保留。
- 开始电源菜单使用上游五项布局，中文内容宽度适配后总宽 132 DIP，右边与按钮对齐。二级菜单减淡阴影并按场景复用九宫格画刷。操作确认保持不变。
- 最新版专项 6 项、Rust 37 项、隔离桌面组件菜单及 266 个 UI 资源校验通过。150% 缩放单屏实测控制中心、日期、托盘和额度，点击最大化窗口后面板在 414–428 ms 隐藏，Dock 在 473–488 ms 开始移动。右键菜单、开始电源弹窗、启动台也通过。记录见本地 `build-artifacts/coord-clock/live-returns.log`，替换前文件位于 `build-artifacts/red/deployment-20261227-032234-930` 及 `build-artifacts/red/deployment-20261227-032934-831`。未验证混合 DPI 多屏。

### 2026-12-27 第三轮体验修正

- 已部署 `363d7cf`、`ee05b57`、`e6586a7` 和 `2e5f058`。替换前的文件保存在 `build-artifacts/red/deployment-20261227-030556-157` 和 `build-artifacts/red/deployment-20261227-031349-781`。两次均核对主程序、图标助手、材质库、266 项 UI 资源、恢复目录和完整性标记。
- 启动台复用等待材质时的首帧和已提交的合成时间轴，开始页先合成再显示，入场期间合并图标更新。开始键及图标按会话判断收回。隐藏时单按 Win 先取停靠坐标，在开始打开成功时临时抬起同屏 Dock，沿用智能隐藏及全屏保护。
- Dock 自绘右键菜单直接使用 Smooth 的实时玻璃，显示前合成前景及背景。电源子菜单降低叠加色，状态岛和浮层阴影减淡约 35%。系统和第三方原生菜单保留原样，未改动灵动岛。
- 后台应用为 272 DIP、6 列。首次悬停等待 150 ms，已显示提示时换图标等待 65 ms。控制中心快捷按钮按命令保留图层，拖动、跨页、取消、松手及键盘换位共用动画。
- 设置 → Dock → 显示 → 动画弹性为无、小、大三档，默认小。无保留平滑运动，大沿用原版 Smooth。系统关闭动画时遵循系统设置。
- 脚本验证通过 Rust 37、Tray 10、内存 3、前端 278、浏览器 5、动效 5，跳过 2 个旧协议用例。Release 专项 14 项及隔离桌面组件菜单通过，联动修改后再跑 6 项均通过。Dock 菜单 56 次首帧均合成成功。
- 150% 单屏实机通过从隐藏状态打开开始、保持两个 Dock 窗口、再次触发后自动隐藏的检查。`native-rebuild/tests/scripts/test-start-reveal.py` 接收正在运行的进程 PID，在用户允许操作桌面时执行。脚本投递键盘钩子产生的宿主消息，`panel_shortcut_test` 覆盖按键状态机。脚本无法验证物理 Win 键或混合 DPI 多屏。

### 2026-12-27 第二轮体验修正

- `4b25c6d` 的 Release、Dock 11 项、Tray 10 项、Rust 32 项、内存 3 项、材质着色器、隔离桌面的组件菜单测试通过。部署后校验主程序、图标助手、材质库、266 项 UI 资源、恢复目录和完整性标记。三份替换前的文件在 `build-artifacts/red/deployment-20261227-023950-505`。
- 开始按钮位置不变。底部 Dock 的面板在图标上方展开，其他边向屏内展开。输入法组合文本在搜索框中带下划线显示，确认后才搜索。开始页的设置打开 Windows 设置。电源菜单跨分隔线保留高亮，分隔线本身不可点击。
- 已去掉固定项同步提示。保留 Windows 到 HaloDesk 的单向同步。公开的固定列表策略会替换整份布局，未采用该策略或写入系统私有缓存。
- 托盘宽 352 DIP，入场结束重新采样指针，继续使用上游提示气泡。控制中心快捷按钮与日历翻页分别做横向和纵向过渡，遵循减少动态设置。
- 启动台、收纳和 Dock 自绘菜单共用 Smooth 材质。固定应用的“更多选项…”进入资源管理器菜单。系统与第三方应用自己的菜单沿用原行为。本轮没有更改灵动岛。
- `test-smooth.ps1 -Suite Dock` 和 `-Suite All` 已纳入材质着色器测试。真实中文输入法、第三方托盘提示和多屏动画观感仍待人工确认。

### 2026-12-27 本地集成

- 在悬浮岛左键点击时间，使用控制中心的同一合成器展开 Smooth 时间页。右键保留 Windows 通知中心。系统通知由现有监听线程按需读取，只有用户主动点击才请求授权。通知正文不写入配置或日志。打开通知尝试激活来源应用，无法激活时转到 Windows 通知中心。
- 音乐卡复用系统媒体会话与封面。显示上一首、播放或暂停、下一首和只读进度，按播放器能力显示切歌按钮。未接入剪贴板、切换播放器或拖进度。专注和倒计时共用计时器，待办沿用日历数据。月历默认展开，支持滚轮、方向键、PageUp、PageDown、Home、点标题切换年月层级，以及农历和节气。
- 开始页的电源和应用菜单、分类浮窗与主面板共用输入窗口。分类标题和第四格打开小窗，菜单优先接收输入，Esc 逐层退出。后台应用按注册标识移动图层，提示使用上游 `What::Tip`，静止 450 毫秒后出现。
- 控制中心的两页快捷按钮允许拖动换位。悬停分页点或滚轮可跨页，Esc 或右键取消。键盘聚焦后用 Ctrl 加方向键或 PageUp、PageDown 换位。`quickTileOrder` 按稳定名称存储，松手成功才写入一次。额度短名保留服务、模型组及周期。
- 亚克力背景按各窗口的模糊档位保留原分辨率图层。用 `native-rebuild/tests/scripts/benchmark-acrylic-atlas.ps1` 对照 `3c9f940`，默认 60 档的 512×288 图层从 3.38 MiB 降至 1.12 MiB，13 组离屏 RGB 最大像素差为 0。整进程比较使用 `compare-shell-memory.ps1` 在相同显示器、组件、设置窗口和媒体状态下分别取样。

- `25cd073` 和 `a612467` 全量重编通过。All 通过 62 项原生（包含 Dock 11 项）、通知接收连续 3 次、277 项 UI、5 项浏览器和 5 项动效，2 项旧协议跳过。Tray 10 项、Rust 29 项、内存相关 3 项通过，266 个 UI 资源哈希一致。额外离屏验证了音乐卡片出现、时钟收回和日期边界。安装后仍需观察混合 DPI、真实播放器、通知授权和整进程内存。
- 在已配置的工作区运行 `pwsh -NoProfile -File .\native-rebuild\tools\test-smooth.ps1 -Clean`，将全量构建、UI 哈希、Rust、内存单测和静默 All 串联。无头文件改动可省去 `-Clean`。用 `-Suite Tray` 或 `-Suite Dock` 选择专项，`-Suite Verify` 只验 UI 资源和 Rust。日志在 `build-artifacts/smooth-tests`。

### 上一版与通用说明

- [来源与许可](../native-rebuild/vendor/smooth/SOURCES.md)记录了上游提交和本地修改。Dock 内的悬浮岛使用 `platform/windows/control_center/rust/bar.rs` 绘制状态内容，`quick.rs` 负责控制中心与后台应用。Cargo 静态链接上游合成、动效和几何库。跨语言接口仅在同步调用期间借用文本和图像，修改时同步检查 `quick_panel_view.cpp`、`rust/snapshot.rs` 和多 DPI 测试。
- `quick_panel.cpp` 管理窗口与异步读写。Dock 入口与 Win+A 使用同一面板，后台应用入口直达图标网格。验证模式不接管热键、托盘或输入。系统活动连接来自 Windows 的 Internet 配置，输入法仍跟踪原前台窗口。Wi-Fi 密钥在面板内输入，Rust 仅接收掩码长度。蓝牙发现与配对由后台 MTA 处理，必要时由 Windows 确认授权。
- Dock 设置中的“使用 Windows 原生托盘和控制中心”对应 `nativeSystemPanel`，默认关闭。开启后释放 Win+A 和托盘接收窗口，两处入口一起使用 Windows 面板。验证模式不能调用真实快捷键。
- 快捷按钮每页两行，每行四个。鼠标在按钮区时用滚轮切换，也支持分页圆点和 Page Up、Page Down。音量和亮度条独立处理滚轮。两页使用同一份 Rust 布局和命中信息。
- `panel_brightness.cpp` 按显示器绑定读取通道，写入失败后重新探测。设备、投影与辅助功能操作由 `panel_actions.cpp` 分发。系统开关通过已知接口和布尔属性访问，接口不可用或策略受限时保留在本页面提示。投屏与投影共用本机显示模式页，尚未实现 Miracast 接收端发现和连接。
- Rust `layout.rs` 原样取自 Smooth 的 `crates/core/src/layout.rs`。控制中心根据状态胶囊相对 Dock 中心的位置决定向外延伸方向。四边布局沿相应轴使用同一算法。
- Dock 的应用、收藏和 HaloDesk 图标共享排序。旧配置继续可读。灵动岛与 Dock 的过渡使用 `core/ui/smooth_motion.h`，窗口静止后停止请求动画帧。
- 后台应用由 Smooth 的 `rust/tray.rs`、`tray_host.rs` 和 `tray_image.rs` 接收应用发出的托盘消息并提取原始图标。`tray_menu.rs` 处理右键焦点交接。Smooth 模式启动时请求应用重发注册，停止时销毁接收窗口。仍向 Explorer 转发消息以维护正常任务栏。访问真实任务栏使用 `platform/windows/taskbar/explorer_taskbar.h`，不要依赖首个 `Shell_TrayWnd`。
- 控制中心主页不再重复展示后台应用。Dock 的后台应用入口直接打开网格，在网格内拖动排序，松手提交一次。配置 `trayOrder` 只保存不透明键。旧 `trayPins` 尽量按可信身份匹配，不再投影到 Dock。无法从应用消息复原的旧注册表编号不作猜测。回归运行 `pwsh -NoProfile -File .\native-rebuild\tools\test-quiet.ps1 -Suite Tray`。全局右键菜单样式暂未合入。
- 新版开始菜单独立于启动台。Dock 的开始按钮和单按 Win 默认打开新版，设置可选 Windows 或启动台。后两种选择释放单按 Win，Dock 按钮按所选方式打开。Win+A 和单按 Win 分别控制。验证模式不安装输入钩子。
- `panel_start.cpp` 在后台枚举 AppsFolder，通过 `Export-StartLayout` 单向读取 Windows 11 固定顺序。每次打开检查开始布局文件的目录元数据，有变化就刷新，不解析私有数据库。稳定时缓存两分钟，缺少元数据或导出失败时隔 20 秒再试。优先匹配唯一的注册身份，核对快捷方式的目标与启动参数。没有文件路径的 Shell 项只绑定到已有注册应用。独立的本机快捷方式在读取图标和启动前再次校验文件。
- `start_page.cpp` 按应用元数据分类，窄版开始菜单每行三张卡片，点击组名或右下角预览展开，返回时恢复滚动位置。分类和 Windows 自有分类可能不同。右键仅打开菜单，明确选择固定或取消后才更新 HaloDesk 的 `startPins` / `startHiddenPins`，不改 Windows 列表。启动台索引范围保持不变。
- 额度环位于输入法与时钟之间，按服务显示最低剩余额度。点击可查看各额度窗口和重置时间。`panel_feed.cpp` 每两分钟更新本地数据，每十五分钟查询一次 `agy usage --json`，失败后两分钟重试。手动刷新最短间隔一分钟。提权运行时通过同一桌面用户的普通权限 `HaloDeskIconHost.exe` 查询，使用一次性管道和双向进程校验。验证模式使用合成数据。壁纸取色使用 Smooth 的 `smooth_shapes`，不可读取时回退到 `0x7aa2f7`。
- 2026-12-27 01:27 已部署本地 Release，安装目录中的主程序、额度助手和 UI 校验通过。可回滚文件在本工作区 `build-artifacts/red/deployment-20261227-012722-315`。静默 All 通过 62 项原生、通知接收连续 3 次、277 项 UI、5 项浏览器与 5 项动效，2 项旧协议测试跳过。Rust 16 项通过。补充虚拟 Shell 快捷方式、开始菜单关闭后重开和额度环四边点击检查后，重跑 Tray 10 项、Dock 11 项均通过。管理员权限下验证固定顺序连续且无重复，并读到有效的反重力额度。实际单按 Win、混合 DPI 多屏及收回动画观感仍需实机验收。
- 本机 `8937a70` 静默验证通过。All 包含 57 项原生、通知接收 3 次、277 项 UI、5 项无头浏览器及 5 项动效。旧登录与壁纸配额测试跳过 2 项。Tray 专项 5 项和 Rust 15 项通过。只读设备检查能取得本机亮度、飞行模式、热点、附近共享和节能状态，旋转锁与夜间模式不可用。系统布尔属性依赖 Windows 内部接口，版本和策略会影响可用性。
- 验证时区分模拟数据的离屏绘制和真实设备写入。混合 DPI 跨屏切换、全屏游戏和第三方托盘菜单仍需实机验收。不要为了验收修改用户的无线连接、电源计划或默认音频设备。

## 重构阶段的代码变动和后续维护

以下路径均相对于 [native-rebuild](../native-rebuild/)。

| 范围 | 交接要点 | 入口 |
| --- | --- | --- |
| 第一轮 | 清理旧截图、账号协议、孤立实现和重复动画计时路径 | `cmake/LayerPlatform.cmake`、`platform/windows/dock/dock_window.cpp` |
| 第二轮 | 收拢 Dock 拖放、快照与提醒逻辑。应用统一订阅电量服务，向各组件分发结果 | `apps/shell/dock_session.cpp`、`apps/shell/desktop_application.cpp`、`apps/shell/device_battery_session.cpp` |
| 第三轮 | 清理已撤下的页面、灵动岛剪贴板历史和文件暂存。保留通知历史与旧配置读取，任务栏桥接保留 `hidden` | `core/ui/page_bridge.cpp`、`ui/bridge.js`、`platform/windows/dynamic_island/island_window.cpp` |
| 第四轮 | 拆分收纳与灵动岛事件处理，复用日历布局与绘制缓冲，区分设置页首次就绪和恢复显示 | `apps/shell/organizer_session.cpp`、`platform/windows/calendar/`、`platform/windows/webview_page_window.cpp` |
| 神灯退役 | 已移除独立宿主、挂钩、共享快照、设置、协议和专属测试。保留 Windows 原生最小化与还原、DWM 预览、Dock 和启动台动画 | `core/dock/`、`platform/windows/dock/`、`ui/dock.js`、`packaging/HaloDeskSetup.iss` |
| 组件拖动 | 快速拖动从原始按下点算位移。系统进入移动循环前可能先发 `WM_CAPTURECHANGED`，此时需保留按下点。键盘移动使用首次提议的窗口位置 | `platform/windows/widget_ui/native_widget_window.cpp`、`tests/unit/native_widget_window_test.cpp` |
| 收纳折叠 | 启动和工作区刷新共用 `RestoredLayout`。折叠条和展开窗口只共享位置。绘制标题条时保留列表滚动位置。当前收纳组将最小高度 44 DIP 留给标题条 | `platform/windows/widget_ui/native_widget_window.cpp`、`apps/shell/organizer_session.cpp`、`tests/unit/organizer_collapse_test.cpp` |

原有 Dock 层级与智能隐藏防护、键盘 Raw Input 唯一所有者、持久组件关闭拦截等约束见 [AGENTS.md](../AGENTS.md)。Dock 空白区操作和 MX302 Pro 冷启动轮询保持原状。

## 验证基线

| 项目 | 实际结果 |
| --- | --- |
| 原生 CTest | 最后一次全量为 196/210。定向复跑另有 4 项通过，随后拖动和折叠各修复 1 项。逐项取最近结果为 202/210。最后两次修复后只跑了相关测试 |
| 拖动 | 32 轮专项、8 项相关回归通过。部署后鼠标和键盘各通过 3 轮。快速按下时指针走 66 像素，窗口位移从 20 修正为 66 像素 |
| 折叠 | 3 轮磁盘重载、18 项相关回归和部署后复测通过。260×44 标题条可正确还原到 420×392 或 520×400 |
| 默认前端 | 276 通过，0 失败，32 跳过 |
| 无头 Edge | 149 通过，8 条失败记录，含父用例重复计数。涉及旧登录入口、轮播、首页标签、配额弹窗、上弹菜单和开关动画。此套检查与默认前端有重叠 |

原生尚有以下 8 项未通过。编号沿用最初 45 项排查表，和 CTest 的运行序号不同。

| 原编号 | 测试名称 | 最近观察 |
| --- | --- | --- |
| 10 | `lume-dynamic-island-test` | 两轮分别停在 CPU 数据刷新和多组件展开宽度检查 |
| 12 | `lume-desktop-icons-session-test` | 没有等到桌面可见、非全屏且连续空闲 3 秒的前置条件 |
| 26 | `lume-calendar-todo-editor-test` | 编辑交互已完成，退出时释放测试专用桌面失败 |
| 29 | `lume-clock-interaction-test` | 测试仍按旧右键菜单寻找已迁入设置的控件 |
| 31 | `lume-native-calendar-window-test` | 月份选择器连续点击结果异常，复跑时鼠标事件投递不完整 |
| 34 | `lume-native-material-test` | 玻璃与深色背景的屏幕采样区分失败，测试进程异常退出 |
| 36 | `lume-webview-page-window-test` | 页面已就绪，首帧和圆角取样遇到遮挡，颜色校验未通过 |
| 37 | `lume-interface-scale-window-test` | 96 组采样中 5 组低缩放样本的布局变化超过容差，未发现横向溢出 |

测试失败数不能直接换算为用户可见缺陷数。真实混合 DPI 多屏、长时间 GDI 占用、全屏游戏和托盘菜单切换仍缺少完整人工验收。

## 构建和复测

日常验证请在工作区根目录运行 [静默测试脚本](../native-rebuild/tools/test-quiet.ps1)。默认使用本工作区已有的 Release 构建，执行模型、离屏绘制和 Node 测试。加 `-Suite All` 可同时检查非活动桌面窗口、通知接收连续三轮及无头浏览器动效。局部回归可选 `Dock`、`Island`、`UI` 或 `Motion`。每组结束会更新 `build-artifacts/quiet-tests/<时间戳>-<进程号>/summary.json`。用 `-List` 可以先查看清单。需要重新配置并全量清理构建时，在 VS 2022 x64 开发环境中加 `-Build`。

```powershell
pwsh -NoProfile -File .\native-rebuild\tools\test-quiet.ps1
pwsh -NoProfile -File .\native-rebuild\tools\test-quiet.ps1 -Suite All
```

`-Suite Pointer` 会运行真实 Dock 和 WebView2 鼠标用例，已从 `All` 排除。以下全量 CTest 和真实拖动测试也会移动系统鼠标或改变焦点。只在用户明确安排交互测试时运行。新增静默用例前须检查程序入口、实际参数、子进程及后台钩子，仅凭 `isolated` 标签无法判断是否会向系统发送输入。

使用带 VS 2022 x64 开发环境的 PowerShell 7，在工作区根目录运行。各工作区使用各自的构建目录。修改头文件后按手册清理两处受影响的对象文件，或给构建命令加 `--clean-first`。修改 `ui/` 后必须重建 `LumeShell` 以刷新完整性清单。

```powershell
$build = 'build-artifacts/native-rebuild/release'
chcp 65001
cmake -S native-rebuild -B $build --preset windows-release
cmake --build $build
ctest --test-dir $build --output-on-failure -j 1
ctest --test-dir $build -R '^lume-island-notification-receiver-test$' --repeat until-fail:3 --output-on-failure -j 1
Push-Location native-rebuild/ui
try { node --test tests/ } finally { Pop-Location }
```

仅复测最近两处修复可用以下命令。桌面测试期间避免操作鼠标，避免与其他图形测试同时运行。拖动日志出现 `INPUT INTERRUPTED` 表示指针脱离预设轨迹，需要在空闲时复测。

```powershell
chcp 65001
cmake --build build-artifacts/native-rebuild/release --target lume-native-widget-window-test lume-organizer-collapse-test
ctest --test-dir build-artifacts/native-rebuild/release -R '^lume-(native-widget-drag-release|organizer-collapse)-test$' --no-tests=error --output-on-failure -j 1
```

## 本机安装与证据

2026-12-26 17:44 在本机安装了包含两处修复的 Release，已核验 `HaloDesk.exe` 的 SHA-256 为 `BBC5F93B7B7D5D875D1A2B75704BEA38F5672B9D0945DF823B5DD4C8E8D01AF2`。没有打包、推送或发布新版本。

以下内容只存在于原 `scylla` 工作区的 `build-artifacts/`，Git 不会带到新工作区。

- `HaloDesk-closeout.md` 记录最终部署和回归。原始日志在 `red/closeout-*.log`、`red/drag-*.log` 和 `red/fold19/`。更早的清理报告只反映当时结果。
- `red/deployment-20261226-174406-806/` 保存折叠修复前的主程序，含拖动修复。备份不含用户配置。
- 本机部署使用该工作区的 `deploy-v104.ps1`，需要管理员 PowerShell 7。默认预检，`-Verify` 核对安装，`-Apply` 会替换程序并重启。交接时 `D:\lume_se` 下的旧脚本仍引用另一套构建和已移除的神灯文件。部署前先确认脚本源目录和目标清单，遵守 UAC 和用户数据保护要求。
