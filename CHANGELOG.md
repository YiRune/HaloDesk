# HaloDesk 更新记录

本记录汇总 **HaloDesk** 基于上游 [HloongDev/Lumedesktop](https://github.com/HloongDev/Lumedesktop) v1.1.7（`f1711d705f760070d8e2162026c8114359aaddac`）演进后的全部功能新增、架构精简、性能优化与缺陷修复。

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
