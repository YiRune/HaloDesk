<div align="center">

<img src="docs/assets/halodesk-icon.png" alt="HaloDesk Logo" width="128" height="128" />

# HaloDesk

### 轻量 · 本地优先 · 原生高性能的 Windows 桌面美化工作台

<p>
  <b>macOS 风格 Dock & 悬浮状态胶囊</b> · <b>Windows 灵动岛</b> · <b>11 款液态玻璃 / 亚克力组件</b><br />
  <b>140+ 无线外设电量监控</b> · <b>透明 / 隐藏任务栏</b> · <b>多屏拓扑记忆</b> · <b>强杀守护恢复</b>
</p>

<p>
  <a href="https://github.com/YiRune/HaloDesk/releases/latest"><img src="https://img.shields.io/github/v/release/YiRune/HaloDesk?style=for-the-badge&color=0078D4&label=RELEASE" alt="Latest Release" /></a>
  <a href="https://github.com/YiRune/HaloDesk/releases"><img src="https://img.shields.io/github/downloads/YiRune/HaloDesk/total?style=for-the-badge&color=2EA043&label=DOWNLOADS" alt="Downloads" /></a>
  <a href="https://github.com/YiRune/HaloDesk/stargazers"><img src="https://img.shields.io/github/stars/YiRune/HaloDesk?style=for-the-badge&color=F59E0B&label=STARS" alt="Stars" /></a>
  <a href="https://github.com/YiRune/HaloDesk/network/members"><img src="https://img.shields.io/github/forks/YiRune/HaloDesk?style=for-the-badge&color=6366F1&label=FORKS" alt="Forks" /></a>
</p>

<p>
  <img src="https://img.shields.io/badge/Windows-10%20%2F%2011%20x64-0078D4?style=flat-square&logo=windows&logoColor=white" alt="Windows" />
  <img src="https://img.shields.io/badge/C%2B%2B17-Native%20Win32%20%2F%20Direct2D-00599C?style=flat-square&logo=cplusplus&logoColor=white" alt="C++17" />
  <img src="https://img.shields.io/badge/UI-WebView2%20%2F%20Dual%20Theme-0EA5E9?style=flat-square" alt="WebView2" />
  <img src="https://img.shields.io/badge/Drivers-140%2B%20Wireless%20Devices-10B981?style=flat-square" alt="Drivers" />
  <img src="https://img.shields.io/badge/Refresh-120Hz%20VBlank-8B5CF6?style=flat-square" alt="120Hz" />
  <img src="https://img.shields.io/badge/Privacy-Local--First-14B8A6?style=flat-square" alt="Local First" />
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-AGPL--3.0-2EA043?style=flat-square" alt="License" /></a>
</p>

<br />

<p>
  <a href="https://github.com/YiRune/HaloDesk/releases/latest"><b>⬇️ 下载最新正式版</b></a>
  &nbsp;&nbsp;|&nbsp;&nbsp;
  <a href="RELEASE-NOTES-v2.4.0.md"><b>🚀 发行说明</b></a>
  &nbsp;&nbsp;|&nbsp;&nbsp;
  <a href="CHANGELOG.md"><b>📝 更新日志</b></a>
  &nbsp;&nbsp;|&nbsp;&nbsp;
  <a href="IMPROVEMENTS.md"><b>📖 改进清单</b></a>
  &nbsp;&nbsp;|&nbsp;&nbsp;
  <a href="BUILDING.md"><b>🔨 从源码构建</b></a>
</p>

<br />

<table>
<tr>
<td align="center" width="12.5%"><img src="native-rebuild/ui/assets/dock/launchpad.png" width="36" height="36" alt="Launchpad" /><br /><sub><b>启动台</b></sub></td>
<td align="center" width="12.5%"><img src="native-rebuild/ui/assets/dock/control-center.png" width="36" height="36" alt="Control Center" /><br /><sub><b>控制中心</b></sub></td>
<td align="center" width="12.5%"><img src="native-rebuild/ui/assets/dock/system-tray.png" width="36" height="36" alt="System Tray" /><br /><sub><b>后台应用</b></sub></td>
<td align="center" width="12.5%"><img src="native-rebuild/ui/assets/icons/island-expanded/clock.png" width="36" height="36" alt="Clock" /><br /><sub><b>时钟日期</b></sub></td>
<td align="center" width="12.5%"><img src="native-rebuild/ui/assets/icons/island-expanded/calendar-weather.png" width="36" height="36" alt="Weather" /><br /><sub><b>天气日历</b></sub></td>
<td align="center" width="12.5%"><img src="native-rebuild/ui/assets/icons/island-expanded/music.png" width="36" height="36" alt="Music" /><br /><sub><b>媒体歌词</b></sub></td>
<td align="center" width="12.5%"><img src="native-rebuild/ui/assets/icons/island-expanded/todos.png" width="36" height="36" alt="Todos" /><br /><sub><b>待办日程</b></sub></td>
<td align="center" width="12.5%"><img src="native-rebuild/ui/assets/icons/island-expanded/system.png" width="36" height="36" alt="System" /><br /><sub><b>性能外设</b></sub></td>
</tr>
</table>

</div>

---

## ✨ v2.4.0 · 托盘与控制中心独立选择、Dock 整组窗口与任务栏体验升级

`v2.4.0` 在 `v2.3.0` 的 Smooth 面板（**Win** 搜索应用、**Win+A** 控制中心、时间日历与后台应用）基础上，新增两项独立切换开关、Dock 多窗口整组收放、图标收纳冷启动补图与启动器应用页预取、任务栏透明冲突提醒与恢复默认保护、实时保存进度，以及更稳妥的托盘预览交接与后台 QQ 唤醒。

| 入口 | 可以试试 |
| --- | --- |
| 托盘与控制中心 | 在 Dock 设置中分别开关 Windows 原生系统托盘与原生控制中心，四种组合自由搭配。 |
| Dock 多窗口 | 点击应用图标整组最小化或还原窗口（保留最大化状态）；悬停预览与缩略图仍按单窗操作。 |
| 图标收纳 | 共用图标缓存，按窗口登记可见路径并优先加载可见图标，短暂失败会按间隔重试补图。 |
| 启动器 | 应用页保持桌面与用户添加项范围，按保存顺序预取首页和下一页。 |
| 任务栏美化 | 透明化开启时切换隐藏方式或触发会改变隐藏的恢复默认会先提醒且不保存；成功发出设置后显示正在执行的操作。 |
| 开始 / 时间 / 额度环 | 沿用 `v2.3.0` 的智能应用与文件搜索、完整右键菜单、日历待办媒体与 AI 额度环。 |

详细说明、12 月 27–28 日按日对照及已知限制见 [RELEASE-NOTES-v2.4.0.md](RELEASE-NOTES-v2.4.0.md)。

<details>
<summary>预览更新引导界面（图为 v2.3.0 历史截图）</summary>

![HaloDesk v2.3.0 更新引导界面历史截图](docs/assets/whats-new-2.3.0.png)

更新后首次打开设置会展示 v2.4.0 新功能引导，关闭后可在「设置 → 关于 → 查看更新亮点」里再次打开。

</details>

> **感谢 [fursonek](https://github.com/fursonek) 和 [Smooth](https://github.com/fursonek/smooth) 的贡献者。** HaloDesk 移植了 Smooth 的面板、玻璃合成和动效代码。下方的[引用说明](#smooth-source)列出了上游版本、具体模块和本地改动。

## 🖼️ 实机预览

<div align="center">

<img src="docs/assets/screenshot-desktop.png" alt="HaloDesk 桌面全景" width="100%" />
<br /><sub><b>🖥️ 桌面全景</b> — Dock 启动台、液态玻璃 / 亚克力组件、高刷图标收纳与纯净桌面布局</sub>

<br /><br />

<img src="docs/assets/screenshot-dock-status.png" alt="Dock 与右侧悬浮状态胶囊实机效果" width="100%" />
<br /><sub><b>🧲 Dock 与悬浮状态胶囊</b> — 图中为 Windows 原生托盘模式，设置中可选</sub>

<br /><br />

<table>
<tr>
<td width="50%" align="center">
<img src="docs/assets/screenshot-workbench-dark.png" alt="曜石深色设置工作台" />
<br /><sub><b>🌑 曜石深色工作台</b> — 全新扁平化单页设置与左侧常驻导航</sub>
</td>
<td width="50%" align="center">
<img src="docs/assets/screenshot-workbench-light.png" alt="雾白浅色设置工作台" />
<br /><sub><b>☀️ 雾白浅色工作台</b> — 108 场景 WCAG 2.1 AA 对比度巡检清零</sub>
</td>
</tr>
<tr>
<td width="50%" align="center">
<img src="docs/assets/screenshot-status-island.png" alt="悬浮状态胶囊特写" />
<br /><sub><b>🏝️ 悬浮状态胶囊特写</b> — 原生 <code>^</code>、Wi-Fi/音量/电量闪电、无底色 <code>微 中</code> 与时钟</sub>
</td>
<td width="50%" align="center">
<img src="docs/assets/screenshot-battery-live.png" alt="实机无线外设三环电量" />
<br /><sub><b>🔋 无线外设电量（实机）</b> — 本机电池、MCHOSE G87 与 <b>MLOONG MX302 Pro</b></sub>
</td>
</tr>
<tr>
<td width="50%" align="center">
<img src="docs/assets/screenshot-island.png" alt="灵动岛与设备电量" />
<br /><sub><b>🌊 Windows 灵动岛</b> — 媒体控制、实时歌词、通知聚合与电量卡片</sub>
</td>
<td width="50%" align="center">
<img src="docs/assets/screenshot-clock-weather.png" alt="时钟与天气组件实机" />
<br /><sub><b>🕒 时钟与天气组件（实机）</b> — 大号清晰时钟与本地离线天气预报</sub>
</td>
</tr>
<tr>
<td width="50%" align="center">
<img src="docs/assets/screenshot-settings-dock.png" alt="Dock 设置页" />
<br /><sub><b>⚙️ Dock 设置页（深色）</b> — 桌面层 / 智能隐藏、悬浮岛与外观调节</sub>
</td>
<td width="50%" align="center">
<img src="docs/assets/screenshot-settings-island.png" alt="灵动岛设置页" />
<br /><sub><b>⚙️ 灵动岛设置页（浅色）</b> — 浅色主题清晰可读，组件一键配置</sub>
</td>
</tr>
</table>

</div>

---

## 🚀 核心功能全景

### 🧲 Dock 与右侧悬浮状态胶囊

<table>
<tr>
<td width="110" align="center">
<img src="native-rebuild/ui/assets/dock/launchpad.png" width="44" height="44" alt="Launchpad" /><br />
<img src="native-rebuild/ui/assets/dock/control-center.png" width="32" height="32" alt="Control Center" />
<img src="native-rebuild/ui/assets/dock/system-tray.png" width="32" height="32" alt="Tray" />
</td>
<td>

- **macOS 风格交互**：应用固定、运行态、窗口缩略图预览（悬停保持放大、右上角 `×` 直关、中键新开窗口）、图标分组、回收站实时空/满桶与原生 Shell 右键菜单
- **原生级状态胶囊**：滚轮悬停调音量、中键静音；电池内芯按 `0%–100%` 动态变化（**省电黄 > 低电红 > 充电/满电绿**，统一小闪电）；无底色输入法 `微 中/英`，开启大写锁定就地切为琥珀色 `A`
- **流畅与防遮挡**：双层高对比分隔线，适配浅/深色壁纸；MSIX / Microsoft Store 打包应用高清图标原生提取；`fully-hidden` 模式下无视残留工作区缩进，全底边顺滑唤出

</td>
</tr>
</table>

### 🌊 Windows 灵动岛

<table>
<tr>
<td width="110" align="center">
<img src="native-rebuild/ui/assets/icons/island-expanded/music.png" width="34" height="34" alt="Music" />
<img src="native-rebuild/ui/assets/icons/island-expanded/clock.png" width="34" height="34" alt="Clock" /><br />
<img src="native-rebuild/ui/assets/icons/island-expanded/calendar-weather.png" width="34" height="34" alt="Calendar" />
<img src="native-rebuild/ui/assets/icons/island-expanded/todos.png" width="34" height="34" alt="Todos" />
<img src="native-rebuild/ui/assets/icons/island-expanded/system.png" width="34" height="34" alt="System" />
</td>
<td>

- **媒体与歌词**：SMTC 媒体控制 + 外置播放器实时歌词同步，按需启停零空转
- **消息与托盘联动**：QQ / 微信与系统通知聚合；忽略/删历史或点 `^` 精准清除对应托盘红点；点击 Dock 微信/QQ 走隐身 UIA 唤醒，彻底告别弹托盘和多开登录框
- **效率小工具** 支持番茄计时、无线外设电量卡片、天气与系统状态速览。

</td>
</tr>
</table>

### 🧩 11 款桌面组件 · 全材质支持

> 全组件均支持 **液态玻璃（Liquid Glass）/ 磨砂玻璃 / 亚克力（Acrylic）/ 无材质**，搭配本地壁纸采样与模糊/着色调节。

| 图标 | 组件 | 核心亮点 |
| :---: | :--- | :--- |
| <img src="native-rebuild/ui/assets/icons/island-compact/clock.png" width="22" height="22" alt="" /> | **时间与时钟** | 10 种时钟样式，多种字号与排版自由搭配 |
| <img src="native-rebuild/ui/assets/icons/island-compact/calendar.png" width="22" height="22" alt="" /> | **日历与今日待办** | 月历视图、任务分组、色标筛选、子任务与独立编辑器 |
| <img src="native-rebuild/ui/assets/icons/island-compact/weather.png" width="22" height="22" alt="" /> | **天气预报** | 本地离线城市库、条件缓存、体感/风速/降水/日出日落 |
| <img src="native-rebuild/ui/assets/icons/island-compact/battery.png" width="22" height="22" alt="" /> | **无线设备电量** | 列表 / 环形网格 / 紧凑横条 3 种样式，别名、隐藏管理与低电量提醒 |
| <img src="native-rebuild/ui/assets/icons/island-compact/files.png" width="22" height="22" alt="" /> | **图标收纳** | **120Hz VBlank 临界阻尼平滑滚动**、半透明浮动进度条、**各标签页独立隐藏图标名** |
| <img src="native-rebuild/ui/assets/icons/island-compact/cpu.png" width="22" height="22" alt="" /> | **性能监控** | 实时 CPU / 内存 / 磁盘 / 网络速率低开销采集 |
| <img src="native-rebuild/ui/assets/icons/island-compact/dayProgress.png" width="22" height="22" alt="" /> | **倒数日 & 时光** | 重要日程倒计时，日/周/月/季/年进度可视化 |
| <img src="native-rebuild/ui/assets/icons/island-compact/lunar.png" width="22" height="22" alt="" /> | **黄历** | 农历、节气与每日宜忌，纯本地离线计算 |
| <img src="native-rebuild/ui/assets/icons/island-compact/memory.png" width="22" height="22" alt="" /> | **番茄钟** | 专注 / 休息节拍计时与通知提醒 |
| <img src="native-rebuild/ui/assets/icons/island-compact/network.png" width="22" height="22" alt="" /> | **音频频谱 & 桌面音乐** | 实时频谱动效与桌面级快捷播控 |

### 🔋 无线外设电量监控（140+ 驱动）

| 连接方式 | 支持设备类型 | 贴心细节 |
| :---: | :--- | :--- |
| **蓝牙 / BLE · 2.4G 接收器 · HID / USB** | 无线鼠标、键盘、耳机、手柄、笔记本电池 | 真实 HID 产品名识别、设备别名、隐藏管理、品牌配色 |
| **已新增实机适配** | **名龙星球 MX302 Pro**（Nordic nRF54L `FF00:0002`） | 有线 `PID=1001` 与 2.4G `PID=1002` 自动合并为同一设备 |
| **防误判休眠算法** | 被动推送协议外设 | 单次漏包不乱变暗，需 **连续缺失 ≥2 次且 ≥180s** 才置为休眠暗沉态 |

### 🖥️ 透明任务栏 · 多屏记忆 · 守护恢复

<table>
<tr>
<td width="33.3%" valign="top">

**🖥️ 透明 / 隐藏任务栏**  
集成 TranslucentTB 2026.2 核心：透明 / 磨砂 / 完全隐藏。高权限启动自动降权至 Medium IL；状态迁移 `42s → 1.23s`；Explorer 重启、锁屏解锁与多屏热插拔自动复隐。

</td>
<td width="33.3%" valign="top">

**🗺️ 多屏拓扑记忆**  
`display-layouts.json` 按完整显示器拓扑（位置 / 分辨率 / DPI / 主副屏）独立保存与恢复布局。笔记本单屏 ↔ 外接双屏互不覆盖，拔插显示器不再推偏组件。

</td>
<td width="33.3%" valign="top">

**⚡ 高优先级开机自启**  
一键注册登录计划任务 `HaloDesk Startup (<User>)`，消除开机延迟、无 UAC 秒启，自动清理 `RUNASADMIN` 冲突标志，配合 `ExitGuard` 安心常驻。

</td>
</tr>
</table>

---

## ⚡ 性能、架构与工程质量

<div align="center">

| 指标 | HaloDesk `v2.4.0` | 说明 |
| :--- | :---: | :--- |
| **主程序体积** | **`11.24 MiB`** | `11,789,824` 字节原生 Release 主程序 |
| **校验 UI 文件数** | **`266 个`** | SHA-256 逐文件完整性清单校验（含 `ui-recovery` 双备份） |
| **渲染路径** | **零拷贝 + 120Hz VBlank** | `LockTarget` + `FinishTo` + `PresentLocked`；静止 `HQ-Cubic` 锐利显示 |
| **内存管理** | **按需释放** | WebView2 隐藏 60s 自动释放（省 ~220 MB）；Launchpad 隐藏释放缓冲；空闲工作集裁剪 |
| **线程与稳态** | **零阻塞 · 零空转** | 单 MTA `TelemetryWorker` 收敛遥测/音频（消除 WASAPI 死锁）；红点脉动 2.4s 静置 |
| **质量门禁** | **13/13 PASS** | MSVC Release `/W4 /WX` 零警告零错误；108 场景无头 WCAG 2.1 AA 对比度清零 |

</div>

<p align="center">
  <img src="https://img.shields.io/badge/C%2B%2B17-00599C?style=flat-square&logo=cplusplus&logoColor=white" alt="C++17" />
  <img src="https://img.shields.io/badge/Rust-1.90-CE422B?style=flat-square&logo=rust" alt="Rust 1.90" />
  <img src="https://img.shields.io/badge/Win32_API-0078D4?style=flat-square&logo=windows&logoColor=white" alt="Win32" />
  <img src="https://img.shields.io/badge/Direct2D_%2F_DirectWrite-512BD4?style=flat-square" alt="Direct2D" />
  <img src="https://img.shields.io/badge/DXGI_VBlank-76B900?style=flat-square" alt="DXGI" />
  <img src="https://img.shields.io/badge/WebView2-0EA5E9?style=flat-square" alt="WebView2" />
  <img src="https://img.shields.io/badge/CMake-064F8C?style=flat-square&logo=cmake&logoColor=white" alt="CMake" />
  <img src="https://img.shields.io/badge/Ninja-1F2937?style=flat-square" alt="Ninja" />
  <img src="https://img.shields.io/badge/Inno_Setup_6-374151?style=flat-square" alt="Inno Setup" />
</p>

---

## ⬇️ 安装与升级

| 项目 | 信息 |
| :--- | :--- |
| **操作系统** | Windows 10 / 11 x64 |
| **依赖运行时** | Microsoft Edge WebView2 Runtime（Windows 11 默认内置） |
| **最新安装包** | [HaloDesk-Setup-2.4.0.exe](https://github.com/YiRune/HaloDesk/releases/download/v2.4.0/HaloDesk-Setup-2.4.0.exe)（`30273324` 字节，`28.87 MiB`，未数字签名） |

SHA-256 4EEABCB9ED4E427395A18E0DD8975DC0238D6CA39EBD9FA8F11C7EF32860BEAD

1. 已安装 HaloDesk 的用户可通过「设置 → 关于 → 检查更新」在线升级。
2. 手动安装可从 [Releases](https://github.com/YiRune/HaloDesk/releases) 或上方链接下载 `HaloDesk-Setup-2.4.0.exe`，运行 `Get-FileHash .\HaloDesk-Setup-2.4.0.exe -Algorithm SHA256` 核对上方校验值后再运行。
3. 本版安装包未数字签名，Windows SmartScreen 提示时请确认下载来源为官方 GitHub Releases 页面。覆盖升级保留现有偏好和待办数据，首次从 Lume SE 或 Lume 迁移时会复制旧配置，原目录不动。

---

## 🔨 从源码构建

使用 Windows 10/11 x64、Visual Studio 2022 Build Tools（MSVC x64）、CMake ≥ 3.25、Ninja 和 Inno Setup 6。CMake 会为 Smooth 模块查找或下载 Rust 1.90 工具链。

```powershell
# 1. 在 VS 2022 x64 Native Tools 环境中配置并编译 Release
chcp 65001
cmake -S native-rebuild -B build-artifacts/native-rebuild/release --preset windows-release
cmake --build build-artifacts/native-rebuild/release --target LumeShell LumeIconHost LumeSetupShutdown lume-material-dll

# 2. 打包生成安装程序（输出至 release\HaloDesk-Setup-2.4.0.exe）
pwsh -NoProfile -ExecutionPolicy Bypass -File native-rebuild/tools/build-installer.ps1 -Version 2.4.0
```

详细依赖与测试命令见 [**BUILDING.md**](BUILDING.md)。

---

## ❓ 常见问题

<details>
<summary><b>🖱️ 点击 Dock 上的微信 / QQ 会把系统托盘弹出来吗？</b></summary>

默认使用 Smooth 托盘时，可以从「后台应用」直接操作托盘图标。右键图标会打开应用自己的菜单。切换到 Windows 原生模式后，托盘和控制中心都由系统接管。

</details>

<details>
<summary><b>🛡️ 强制结束进程后，桌面图标或任务栏会丢失吗？</b></summary>

不会。`HaloDeskIconHost.exe --exit-guard` 会在异常退出或 `taskkill /F` 后 `0.8s` 内自动恢复全部桌面图标、主副屏原生任务栏、自动隐藏状态与溢出窗。

</details>

<details>
<summary><b>🔋 我的无线鼠标 / 键盘能显示电量吗？</b></summary>

内置 140+ 纯 C++17 驱动，覆盖主流蓝牙、2.4G 接收器及 USB/HID 设备（如罗技、雷蛇、雷柏、名龙星球 MX302 Pro 等）。极少数 2.4G 接收器本身不上报电量（官方驱动也读不到），切换蓝牙模式通常即可显示。

</details>

<details>
<summary><b>🖥️ 拔掉外接显示器，组件会乱跑吗？</b></summary>

不会。HaloDesk 按完整显示器拓扑独立保存单屏与多屏布局，切换时自动恢复并做 250ms 稳定复检。

</details>

<details>
<summary><b>🔒 会上传我的数据吗？</b></summary>

不会。零账号、零云同步、零遥测，所有设置、布局与日程仅保存在本地 `%LOCALAPPDATA%\HaloDesk`。仅当你手动点击「检查更新」时，才会直连 GitHub Releases API。

</details>

---

## 📄 许可协议、来源与致谢

<a id="smooth-source"></a>

### Smooth 的代码引用与适配

感谢 **[fursonek/smooth](https://github.com/fursonek/smooth)** 将 Windows 桌面面板和动画实现开源。HaloDesk 从 [Smooth v0.5.0 的提交 `54532c4`](https://github.com/fursonek/smooth/commit/54532c464760170e32c128003fa35e560bff170e) 引入了以下代码。

- **合成与动画**　保留上游 [`smooth-compose`、`smooth-motion`、`smooth-shapes`](native-rebuild/vendor/smooth/crates) 三个 Rust 库，用于玻璃合成、弹簧动画、几何和配色。上游许可为 MIT 或 Apache-2.0。
- **面板和系统托盘**　移植了上游 `shell`、`core` 和 `platform` 的部分 GPL-3.0-only 代码，涉及开始菜单、控制中心、时间与通知页、托盘、额度信息和 Dock 动效。
- **HaloDesk 适配**　通过 [Win32 宿主与 Rust 界面](native-rebuild/platform/windows/control_center) 接入现有 Dock，增加中文输入、Windows 固定项读取、快捷按钮跨页排序、待办联动和原生面板切换。

各文件的上游路径、修改范围及许可见[移植清单](native-rebuild/vendor/smooth/SOURCES.md)、[GPL-3.0 原文](native-rebuild/vendor/smooth/LICENSE-GPL-3.0)和 [MIT 原文](native-rebuild/vendor/smooth/LICENSE-MIT)。

<details>
<summary><b>📊 与上游 Lumedesktop v1.1.7 的精简对比（点击展开）</b></summary>

| 维度 | HaloDesk `v2.0.0` | 上游 Lumedesktop `v1.1.7` |
| :--- | :--- | :--- |
| 定位与隐私 | 100% 本地优先，零账号 / 零云同步 / 零遥测 | 含壁纸库、账号登录、VIP、后台公告 |
| 精简与体积 | 主程序 **9.50 MB** · UI **270 个**校验文件 · 精简 **4,462 个**冗余文件 | 主程序 11.73 MB · UI 720 个文件 |
| 独有核心能力 | 双主题工作台、悬浮状态胶囊、原生控制中心对接、静默托盘唤醒、智能自动隐藏、`ExitGuard` 守护恢复、140+ 无线外设电量、多屏拓扑记忆、SHA-256 在线更新 | 基础 Dock、灵动岛与桌面组件 |

</details>

<details>
<summary><b>⚖️ 上游来源与商标声明（AGPL-3.0 第 7 条合规）</b></summary>

**HaloDesk** 是基于开源项目 [HloongDev/Lumedesktop](https://github.com/HloongDev/Lumedesktop)（v1.1.7，提交 `f1711d705f760070d8e2162026c8114359aaddac`）进行深度精简、性能重构与功能增强后的**独立社区分支**，遵循 **GNU Affero General Public License v3.0（AGPL-3.0）** 开源发布。

为严格尊重上游依据 AGPL-3.0 §7(e) 保留的 `Lume` 商标与视觉标识权，本项目已完整启用独立名称 **HaloDesk**、独立原创图标与独立运行命名空间，与上游 Lume 项目无隶属或背书关系。

</details>

- 本项目整体按 **GNU Affero General Public License v3.0（AGPL-3.0）** 授权，完整条款见 [LICENSE](LICENSE)。
- 全部第三方开源库、驱动、运行时、数据与字体资源的许可及署名清单见 [THIRD-PARTY.md](THIRD-PARTY.md)。
- 诚挚感谢 [HloongDev/Lumedesktop](https://github.com/HloongDev/Lumedesktop)、[krisgfx9/Wireless-Device-Battery-Monitor](https://github.com/krisgfx9/Wireless-Device-Battery-Monitor)（BatteryHub）、[TranslucentTB](https://github.com/TranslucentTB/TranslucentTB)、[Folia Major](https://github.com/chthollyphile/folia-major) 及所有上游开源社区贡献者。

<div align="center">

<br />

<sub>如果 HaloDesk 让你的 Windows 桌面更清爽、更顺手，欢迎点一个 ⭐ Star 支持一下！</sub>

</div>
