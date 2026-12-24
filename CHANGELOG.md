# HaloDesk 更新记录

本记录汇总 **HaloDesk** 基于上游 [HloongDev/Lumedesktop](https://github.com/HloongDev/Lumedesktop) v1.1.7（`f1711d705f760070d8e2162026c8114359aaddac`）演进后的全部功能新增、架构精简、性能优化与缺陷修复。

---

## v1.0.4（2026-12-24）— 全新双主题工作台、悬浮状态胶囊、原生控制中心、智能隐藏与守护恢复

### 重大新功能
- **全新 HaloDesk 双主题设置工作台**：新增曜石深色 / 雾白浅色 / 跟随系统三态切换，左侧常驻导航 + 扁平化单页设置，108 场景无头 WCAG 2.1 AA 对比度巡检清零。
- **Dock 右侧悬浮状态胶囊（全面替代原生状态栏）**：透明模式下右侧独立悬浮胶囊，随系统浅/深色自适应；集成原生 `^` 系统托盘、`[Wi-Fi + 音量 + 电池]` 统一快捷控制板块（滚轮调音量、中键静音）、无底色实时输入法指示（大写锁定就地切换为琥珀色 `A`）及双行时钟/日期与通知中心（未读红点）。电池内芯按 `0%–100%` 实时变化，支持省电/节能模式（黄）、低电量（红）、充电/满电（绿）语义着色。
- **接入 Windows 原生控制中心 & 纯原生托盘 `^` 静默隐身唤醒**：移除自绘控制中心后端，改为直呼 Windows 原生 `ControlCenterWindow` 并精准对齐悬浮岛正上方；微信/QQ 保留在原生 `^` 中完整保留悬停消息预览与右键菜单，点击 Dock 图标时通过 `SilentOverflowCloak` 在完全隐身状态下完成 UIA 唤醒并即时关闭，零闪现、零多开弹窗。
- **Dock「智能自动隐藏」防遮挡机制**：支持「桌面层 / 智能隐藏」双模式切换。仅以最前前台窗口判断是否遮挡，遮挡或最大化时自动隐藏并释放玻璃层，鼠标贴底边置顶唤出、移开约 `180ms` 自动收回。
- **强制退出 / 崩溃自动守护恢复（`ExitGuard`）**：`HaloDeskIconHost.exe` 新增 `--exit-guard` 零 CPU 阻塞守护模式，主进程异常退出或被强杀时 `0.8s` 内自动恢复全部桌面图标、主副屏原生任务栏、自动隐藏状态及被静默隐身的溢出窗。
- **设置窗口原生体验与 Dock 完整兼容**：支持关闭热隐藏与 WebView2 自动释放（省 ~220 MB RAM）、原生 8 边拖框缩放并持久化边界、标题栏拖拽与双击最大化；最小化不从 Dock 消失，点击支持前台最小化与无损还原。
- **GitHub Releases 在线更新系统**：支持检测 `YiRune/HaloDesk` 最新 Release、原生 SHA-256 流式校验及静默覆盖升级，100% 保留用户配置、`Data\` 与日志。
- **名龙星球 MX302 Pro 无线鼠标电量适配**：新增 Nordic nRF54L `FF00:0002` `0x06` 报告解码（`VID=A8A4 PID=1002`，有线 `1001` 自动合并）。

### 核心 Bug 修复与独立盲审收口
- **Dock 唤出与层级**：修复 `fully-hidden` 模式下残留 `rcWork` 导致最大化窗口底边唤不出 Dock（新增物理底边判定与 `6px` 回弹容差）；统一全屏拦截与自动隐藏遮挡为仅参考最前窗口（修复游戏 `Alt+Tab` 切出小窗无法唤出 Dock）；修复全屏游戏回桌面开托盘/右键菜单导致 Dock 与组件消失；修复智能隐藏置顶卡死、收回动画竞态、右键/托盘误触发隐藏及窗口预览层级被遮挡。
- **任务栏与托盘**：将降权 `LumeTaskbarCore.exe` 状态文件迁至 `%LocalAppData%\HaloDesk\taskbar-status\`（关闭透明由 42s 超时降至 1.23s）；修复多屏/锁屏/Explorer 重启后任务栏露头与 `ABS_AUTOHIDE` 状态迁移 Bug；统一以 Windows 原生 `ABM_GETSTATE / ABM_SETSTATE` 为唯一事实源；补齐灵动岛忽略/点 `^` 后托盘红点精准清除；右键开始按钮改为自绘锚定菜单。
- **无线外设与前端安全**：修复 MX302 Pro 被动推送单次漏包导致误显休眠暗沉（改为连续缺失 ≥2 次且 ≥180s 才置暗）；修复双主题 13 类严重对比度缺陷与搜索结果页 DOM XSS 漏洞（`state.query` 转义）；修复 `titlebar.js` 关闭定时器竞态与 `ForceWindowForeground` 挂死风险。
- **独立盲审 P0/P1 修复**：修复旧托盘 `IsPromoted` 恢复写死 `0` 误隐藏用户常驻图标（P0）；补齐 `SilentOverflowCloak` 3 项边界与崩溃兜底；修复 `AutoHide` 临时唤醒退出误覆写系统设置；修复任务栏终端错误被环境事件绕过退避；新增 `ShutdownNativeControls()` 退出取消；修复 QQ 通知通道 `"denied"` 中间态撕裂竞态；收紧目录 reparse 检查、`ExitGuard` 句柄继承与 SHA-256 匹配。

### 性能与内存优化
- **零拷贝渲染与空闲工作集裁剪**：`NativeWidgetWindow` 改为 `LockTarget` + `FinishTo` + `PresentLocked` 零拷贝路径；Launchpad 隐藏释放重型缓冲区；新增空闲工作集裁剪 `TrimProcessWorkingSet()`。
- **单 MTA 线程收敛遥测与音频**：所有 Dock 遥测/音频读写收敛至 `TelemetryWorker`，消除中键静音 WASAPI 死锁。
- **消除空转**：未读红点脉动 2.4s 后静置，WebView2 隐藏 60s 自动释放，无线设备轮询智能退避。

---

## v1.0.3（2026-12-16）— 修复 MSIX / Microsoft Store 应用在 Dock 的图标显示

### 缺陷修复
- **修复 WindowsApps / MSIX 应用图标显示为通用白框**：在 `HaloDeskIconHost` 中新增 `PackagedAppIcon` 解析逻辑。当 `WindowsApps\<PackageFullName>\...` 下的可执行文件（如 Muse 等 WinUI 3 / Microsoft Store 打包应用）未内嵌 Win32 图标资源时，通过 Win32 AppModel API（`OpenPackageInfoByFullName` + `GetPackageApplicationIds`）解析包内 `AUMID`，并经 `shell:AppsFolder\<AUMID>` 提取原生高清应用图标，与 Windows 任务栏保持一致。

---

## v1.0.2（2026-12-16）— 图标收纳按标签页独立设置图标名称

### 功能改进
- **图标名称按标签页独立设置**：将图标收纳的 `showNames` 从整组同步改为各标签页独立持久化，「桌面」「文件」及其他自定义标签可各自独立隐藏或显示图标名称；合并、切换、分离或重排标签页时均保留各自设置，互不覆盖。

---

## v1.0.1（2026-12-16）— 图标收纳高刷平滑滚动与渲染优化

### 性能优化与体验改进
- **显示器 VBlank 高刷动画时钟**：在 `NativeWidgetWindow` 中新增 `FrameMessage` 转发通道，将图标收纳组件由传统 `16ms` 定时器升级为与 Dock 同源的 DXGI VBlank 同步时钟（`FrameClock`）+ `QueryPerformanceCounter` 微秒级计时，并采用 `Paint` 后置锁存释放与 `6.5ms` 节拍下限（兼容 60/120/144Hz 原生与 240Hz 锁 120FPS），彻底避免高刷屏上的输入消息饥饿与步进抖动。
- **临界阻尼平滑滚动与物理弹簧解耦**：将逻辑滚动目标（`view.scroll`）与平滑视觉滚动（`visualScroll`）分离，采用无过冲的临界阻尼曲线（`zeta=1.0`）配合滚轮队列合批（`DrainPendingWheel`）与反向清速，通过 `OrganizerMotion::ShiftScroll` 解除滚动对图标欠阻尼弹簧的干扰，滚动期间暂缓悬停推开、停稳瞬间平滑接力放大；同时跳过视口外 `160 DIP` 以外静止图标的三角/指数物理计算。
- **消除滚动期文本重排与画质自适应**：固定图标网格名称的 DirectWrite 布局高度为 `GridNameHeight`（由外层视口 clip 平滑裁切），避免底部进出视口图标逐帧击穿 256 项排版缓存；滚动与动画过程中图标切至 `LINEAR` 滤镜，静止停稳最后一帧自动切回 `HIGH_QUALITY_CUBIC` 保持锐利显示；并为视口图标预取 `RefreshIcons` 加入路径/像素尺寸去重。
- **半透明浮动滚动进度条**：图标超出视口高度时，在右侧边距呈现液态玻璃风格半透明胶囊滚动条，滚动或悬停时平滑渐显、静止后自动柔和渐隐（停留期零 CPU 占用），并支持鼠标直接拖拽滑块与点击轨道快速定位。

---

## v1.0.0（2026-12-15）— 首次开源发布

### 品牌独立与 AGPL-3.0 合规
- **完整独立品牌与视觉体系**：正式更名为 **HaloDesk**，启用 100% 原创液态玻璃光环棱镜图标（`halodesk.ico`、通知身份资产、灵动岛纯白徽标与设置页内嵌矢量 Logo），严格遵守上游 AGPL-3.0 §7(e) 商标保留条款。
- **独立运行隔离与无损迁移**：主程序 `HaloDesk.exe`、图标辅助进程 `HaloDeskIconHost.exe`、安装关闭助手 `HaloDeskSetupShutdown.exe`、单例互斥锁 `Local\HaloDeskShell1021`、注册表 `HKCU\Software\HaloDesk`、启动项 `Run\HaloDesk`、计划任务 `HaloDesk Startup (<User>)`、数据目录 `%LOCALAPPDATA%\HaloDesk`。首次运行自动非破坏性迁移既有 `%LOCALAPPDATA%\LumeSE`（或 `%LOCALAPPDATA%\Lume`）配置并修正 `dock-preferences.json` 快捷方式路径（同时将 `display-layouts.json` 纳入数据迁移与目录转移清单）。
- **开源合规完善**：补全 BatteryHub（GPL-3.0）、GeoNames（CC BY 4.0）、AndroidLiquidGlass（Apache-2.0）等全部第三方许可与来源文档，安装包随附 `LICENSE`、`THIRD-PARTY.md` 与 `WirelessBattery-LICENSE.txt`；清理过时的上游示例媒体与无效硬编码路径。

### 新增功能
- **无线外设电量监控引擎**：集成 140 个 C++17 外设驱动（源自 BatteryHub，GPL-3.0），支持蓝牙、2.4G 接收器与 USB/HID 无线鼠标、键盘、耳机及手柄电量采集；新增独立「设备电量」桌面组件、灵动岛电量视图、低电量弹窗提醒、隐藏设备管理、品牌配色与真实 HID 产品名识别。
- **多显示器拓扑布局记忆**：新增 `display-layouts.json` 持久化引擎，按完整显示器拓扑（位置/分辨率/DPI/主副屏）独立记住并恢复时钟、天气、图标收纳、设备电量、日历、性能、黄历、音频频谱、今日待办、倒数日、时光、番茄钟及桌面音乐控制的位置、尺寸与缩放。
- **高优先级开机自启**：在设置页提供一键注册/移除登录计划任务（`HaloDesk Startup (<User>)`，高于普通优先级），登录桌面即刻静默加载组件，并自动清除残留 `RUNASADMIN` 兼容标志。
- **原生亚克力材质**：为 Dock、灵动岛与全部桌面组件新增基于本地壁纸采样的 `Acrylic` 材质选项与模糊/着色调节。

### 多显示器与核心 Bug 修复
- **彻底修复拔插外接显示器组件偏移**：
  - 取消已定位组件在启动与多屏切换时的 `AvoidOverlap` 防重叠推挤，避免逐窗口接收 `WM_DISPLAYCHANGE` 时互相推偏并污染配置；
  - 修复 `Start()` / `WorkAreaChanged()` 跨 DPI 切换期间 `WM_DPICHANGED` 用系统临时矩形覆盖目标布局的问题，并增加 3 次 DPI 稳定重试与 `MonitorFromRect` 目标屏判定；
  - 为通用组件、时钟与日历统一加入始终重载拓扑布局与 250ms 稳定复检机制；
  - 补全设备电量、日历、性能、黄历、频谱、今日待办、桌面音乐控制的 `layoutKey`，并修复各 Session `Restore()` 期间未回写恢复坐标的问题。
- **任务栏提权与重启恢复修复**：当主进程由高优先级计划任务以提升权限启动时，自动通过 Explorer 令牌以 Medium IL 启动任务栏核心，消除 `0x80070005` / `0x800401E3` 接入错误，并优化 Explorer 重启后的自动重连。
- **桌面锁屏与通知稳定性**：修复锁定时禁止意外缩放、修复无线外设 HID 通用名称回退问题、修复系统托盘在早期登录阶段早于 `Shell_TrayWnd` 创建导致退出的问题。

### 性能优化与精简移除
- **大幅精简冗余模块**：移除静态/动态壁纸库与 `mpv`、云端账号/登录/同步、后台自动更新检查、云端灵动岛公告拉取、已停用的内置 Folia 3D 音乐可视化器与 Node 运行时、轮盘菜单及便签组件，消除一切后台云端联网与非必要依赖。
- **降低空闲 CPU 与绘制开销**：优化灵动岛空闲折叠重绘、Toast 通知忽略缓存、桌面层级定时检查周期（`250ms -> 1000ms`）、启动台拖拽与开关动画缩放路径、充电状态外设轮询去重以及 SMTC/外置歌词按需启停。

---

## 上游基线（Lumedesktop 1.1.7）

HaloDesk 继承了上游 `HloongDev/Lumedesktop` v1.1.7（`f1711d705f760070d8e2162026c8114359aaddac`）的原生 Win32 / Direct2D / WebView2 架构、Dock 与图标收纳交互、液态玻璃/磨砂玻璃材质（`LumeGlass.dll`）、TranslucentTB 任务栏核心、macOS 最小化动效、灵动岛与基础桌面组件。
