<div align="center">

<img src="docs/assets/halodesk-icon.png" alt="HaloDesk Logo" width="112" height="112" />

# HaloDesk

### 轻量 · 本地优先 · 原生高性能的 Windows 桌面美化工作台

**双主题工作台 · Dock 悬浮状态胶囊 · 原生控制中心对接 · Windows 灵动岛 · 液态玻璃 / 亚克力组件 · 140+ 无线外设电量监控**

[![Latest Release](https://img.shields.io/github/v/release/YiRune/HaloDesk?style=flat-square&color=0078D4&label=Release)](https://github.com/YiRune/HaloDesk/releases/latest)
[![Downloads](https://img.shields.io/github/downloads/YiRune/HaloDesk/total?style=flat-square&color=2EA043&label=Downloads)](https://github.com/YiRune/HaloDesk/releases)
[![Stars](https://img.shields.io/github/stars/YiRune/HaloDesk?style=flat-square&color=F59E0B&label=Stars)](https://github.com/YiRune/HaloDesk/stargazers)
[![Platform](https://img.shields.io/badge/Windows-10%20%2F%2011%20x64-0078D4?style=flat-square)](https://github.com/YiRune/HaloDesk/releases/latest)
[![C++17](https://img.shields.io/badge/C%2B%2B17-Win32%20%2F%20Direct2D%20%2F%20WebView2-13478F?style=flat-square)](BUILDING.md)
[![License: AGPL-3.0](https://img.shields.io/badge/License-AGPL--3.0-2EA043?style=flat-square)](LICENSE)

<br />

[**⬇️ 下载 HaloDesk-Setup-1.0.4.exe**](https://github.com/YiRune/HaloDesk/releases/latest) &nbsp;·&nbsp; [**📝 更新日志**](CHANGELOG.md) &nbsp;·&nbsp; [**📖 完整改进清单**](IMPROVEMENTS.md) &nbsp;·&nbsp; [**🔨 从源码构建**](BUILDING.md)

</div>

---

## 🎉 v1.0.4 亮点速览

<table>
<tr>
<td width="50%">

- 🎨 **全新双主题设置工作台** — 曜石深色 / 雾白浅色 / 跟随系统三态切换，扁平化单页设置，108 场景无头 WCAG 2.1 AA 对比度巡检清零
- 🏝️ **Dock 右侧悬浮状态胶囊** — 原生 `^` 托盘、`[Wi-Fi + 音量 + 电池]` 统一快捷控制块、实时输入法/大写指示、时钟与通知中心未读红点
- 🪟 **直连 Windows 原生控制中心** — 精简 450+ 行自绘后端，精准锚定悬浮岛正上方；微信/QQ 静默隐身唤醒（`SilentOverflowCloak`），零闪现、完整保留悬停消息预览

</td>
<td width="50%">

- 🧠 **智能自动隐藏 & 游戏兼容** — 仅参考最前前台窗口判定遮挡，底边置顶唤出、移开 `180ms` 自动收回；完美区分全屏游戏与最大化桌面应用
- 🛡️ **崩溃 / 强杀守护恢复（`ExitGuard`）** — 异常退出 `0.8s` 内自动还原桌面图标、主副屏原生任务栏、自动隐藏状态与溢出窗
- 🔄 **GitHub Releases 在线更新** — 手动检查更新，流式 SHA-256 校验，静默覆盖升级并 100% 保留全部配置与待办数据

</td>
</tr>
</table>

> 更多细节与独立盲审 P0/P1 修复清单，请查看 [**CHANGELOG.md**](CHANGELOG.md)。

---

## ✨ 一眼看懂：HaloDesk vs 上游

| 对比维度 | HaloDesk `v1.0.4` | 上游 Lumedesktop `v1.1.7` |
| :--- | :--- | :--- |
| **隐私与联网** | ✅ **100% 本地优先**，零账号、零云同步、零遥测（仅手动检查更新直连 GitHub Releases） | 含壁纸库、账号登录、VIP、后台公告 |
| **主程序体积** | **9.50 MB**（零拷贝渲染 + 精简自绘控制中心后端） | 11.73 MB |
| **UI 文件数** | **270 个校验文件**（`-62.5%`） | 720 个 |
| **内存与流畅度** | ✅ 零拷贝渲染 · WebView2 隐藏 60s 自动释放（省 ~220 MB）· 空闲工作集裁剪 | 常驻高占用，缺乏自动释放策略 |
| **替代原生状态栏** | ✅ 右侧悬浮状态胶囊 + 原生控制中心锚定 + 静默托盘唤醒 | ❌ 仅基础 Dock |
| **防遮挡与守护** | ✅ 智能自动隐藏 + `ExitGuard` 强杀 `0.8s` 自动恢复图标/任务栏 | ❌ 异常退出易留残留 |
| **无线外设电量** | ✅ 内置 **140+ 驱动**（含名龙星球 MX302 Pro 等），组件 / 灵动岛全接入 | ❌ 无原生多品牌电量系统 |
| **多屏切换** | ✅ 完整拓扑记忆，拔插显示器 / 混 DPI 不跑位 | 跨屏 / 混 DPI 易偏移 |

---

## 🖼️ 实机预览

<div align="center">

![HaloDesk 桌面全景](docs/assets/screenshot-desktop.png)
<sub><b>桌面全景</b> · Dock 启动台、液态玻璃 / 亚克力组件与桌面布局</sub>

<br /><br />

<table>
<tr>
<td width="50%" align="center">
<img src="docs/assets/screenshot-island.png" alt="灵动岛与设备电量" />
<br /><sub><b>Windows 灵动岛</b> · 媒体控制、通知聚合、快捷工具与电量卡片</sub>
</td>
<td width="50%" align="center">
<img src="docs/assets/screenshot-battery.png" alt="无线外设电量组件" />
<br /><sub><b>无线外设电量组件</b> · 140+ 驱动，多设备实时电量与状态语义色</sub>
</td>
</tr>
</table>

</div>

---

## 🚀 核心功能一览

<table>
<tr>
<td width="50%">

### 🧲 Dock 与悬浮状态胶囊
- macOS 风格 Dock：固定应用、运行态、窗口预览（悬停保持放大、右上角 `×` 直关）、图标分组、回收站实时空/满桶与原生 Shell 右键菜单
- **智能自动隐藏**：按最前前台窗口判定遮挡，支持底边唤出与 `6px` 触底回弹容差（适配高回报率鼠标）
- **悬浮状态胶囊**：原生 `^` 托盘、`[Wi-Fi + 音量 + 电池]`（滚轮调音量 / 中键静音）、无底色中英/大写指示、时钟与未读红点

</td>
<td width="50%">

### 🌊 Windows 灵动岛
- 媒体控制与外置播放器实时歌词
- QQ / 微信与系统通知聚合、忽略/点 `^` 红点精准清除
- **静默隐身唤醒**：点击 Dock 微信/QQ 时零闪现完成原生托盘唤醒，完整保留原生悬停消息预览与右键菜单
- 剪贴板 / 文件暂存、番茄计时、无线外设电量卡片与天气系统信息

</td>
</tr>
<tr>
<td width="50%">

### 🧩 11 款桌面组件
- 时间（10 种样式）、日历与待办、天气、**无线设备电量**、图标收纳、性能监控、倒数日、番茄钟、黄历、音频频谱、桌面音乐控制
- 全组件支持 **液态玻璃 / 磨砂玻璃 / 亚克力 / 无材质**
- 图标收纳支持 VBlank 120Hz 临界阻尼平滑滚动、半透明浮动滚动条，以及各标签页独立隐藏图标名称

</td>
<td width="50%">

### 🔋 无线外设电量监控
- 内置 **140+ 纯 C++17 驱动**（源自 BatteryHub），覆盖蓝牙、2.4G 接收器、HID/USB 鼠标、键盘、耳机、手柄与笔记本电池
- 已适配 **名龙星球 MX302 Pro**（Nordic nRF54L `FF00:0002` `0x06` 报告，有线/无线自动合并）
- 智能防误判休眠：被动漏包需连续缺失 ≥2 次且 ≥180s 才置暗；支持列表 / 环形网格 / 紧凑横条 3 种样式

</td>
</tr>
<tr>
<td width="50%">

### 🖥️ 透明 / 隐藏任务栏
- 集成 TranslucentTB 2026.2 核心，支持透明 / 磨砂 / 完全隐藏，Explorer 重启、锁屏解锁、多屏热插拔自动恢复
- 高权限启动自动降权至 Medium IL，消除 `0x80070005` / `0x800401E3`；状态迁移秒级生效
- 统一以 Windows 原生 `ABM_GETSTATE / ABM_SETSTATE` 为唯一事实源

</td>
<td width="50%">

### 🖥️ 多屏拓扑记忆 & 守护恢复
- `display-layouts.json` 按完整显示器拓扑（位置 / 分辨率 / DPI / 主副屏）独立保存与恢复布局，拔插外接屏不偏移
- **`ExitGuard` 守护进程**：0% CPU 阻塞守护，强制退出 / 崩溃 `0.8s` 内自动恢复全部桌面图标、原生任务栏与溢出窗
- **高优先级开机自启**：登录计划任务无 UAC 秒启

</td>
</tr>
</table>

---

## 🔒 轻量、安全与工程质量

- **零账号 · 零云同步 · 零遥测** — 所有设置、布局与日程仅保存在本地 `%LOCALAPPDATA%\HaloDesk`
- **手动触发更新检查** — 直连 GitHub Releases，受限白名单 HTTPS 跳转 + 流式 SHA-256 校验
- **严格构建与验证** — Release `/W4 /WX` 零警告零错误；**13/13** 核心 C++ 回归测试通过；前端 108 场景 WCAG 2.1 AA 对比度巡检清零
- **精简瘦身** — 相比上游精简 4,462 个冗余文件（约 114 万行），移除壁纸库与 mpv、云端账号、Folia 3D 与 Node 运行时、轮盘菜单与便签

---

## ⬇️ 安装与升级

### 系统要求

| 项目 | 要求 |
| :--- | :--- |
| 操作系统 | Windows 10 / 11 x64 |
| 运行时 | Microsoft Edge WebView2 Runtime（Windows 11 默认内置） |
| 安装包 | `HaloDesk-Setup-1.0.4.exe` · **28.48 MB** |
| SHA-256 | `BBA82969694F87DD0BBFC145A631945158EC76DB858B7E68CA329F449A938391` |

### 1. 全新安装 / 覆盖升级（推荐）

1. 前往 [**Releases**](https://github.com/YiRune/HaloDesk/releases/latest) 下载 `HaloDesk-Setup-1.0.4.exe`
2. 核对 SHA-256：`BBA82969694F87DD0BBFC145A631945158EC76DB858B7E68CA329F449A938391`
3. 直接运行安装程序即可（覆盖升级会完整保留现有 `.json` 偏好、`Data\` 待办数据与日志）

### 2. 从 Lume SE / Lume 无缝迁移

首次运行 HaloDesk 会自动检测 `%LOCALAPPDATA%\LumeSE`（若无则检测 `%LOCALAPPDATA%\Lume`），**只读复制**偏好设置、多屏布局 `display-layouts.json`、日程待办、Dock 固定项与无线外设缓存至 `%LOCALAPPDATA%\HaloDesk`，原目录保持不动。

---

## 🔨 从源码构建

依赖：Windows 10/11 x64 · Visual Studio 2022 Build Tools（MSVC x64）· CMake ≥ 3.25 · Ninja · Inno Setup 6

```powershell
# 1. 在 VS 2022 x64 Native Tools 环境中配置并编译 Release
chcp 65001
cmake -S native-rebuild -B build-artifacts/native-rebuild/release --preset windows-release
cmake --build build-artifacts/native-rebuild/release --target LumeShell LumeIconHost LumeSetupShutdown lume-material-dll

# 2. 打包生成安装程序（输出至 release\HaloDesk-Setup-1.0.4.exe）
pwsh -NoProfile -ExecutionPolicy Bypass -File native-rebuild/tools/build-installer.ps1 -Version 1.0.4
```

详细步骤、依赖清单与测试命令见 [**BUILDING.md**](BUILDING.md)。

---

## ❓ 常见问题

<details>
<summary><b>和上游 Lumedesktop 是什么关系？</b></summary>

HaloDesk 是基于 Lumedesktop v1.1.7 的独立社区分支，并非官方 fork。已按 AGPL-3.0 §7(e) 启用独立名称、原创图标与独立运行命名空间，与上游无隶属或背书关系。

</details>

<details>
<summary><b>点击 Dock 上的微信 / QQ 会把系统托盘弹出来吗？</b></summary>

不会。`v1.0.4` 采用静默隐身唤醒（`SilentOverflowCloak`），在完全隐身状态下完成原生 UIA 唤醒并即时关闭溢出窗，全程零闪现；同时微信/QQ 留在原生 `^` 中，手动点击 `^` 依然保留完整悬停消息预览和原生右键菜单。

</details>

<details>
<summary><b>强制结束进程后，桌面图标或任务栏会丢失吗？</b></summary>

不会。`HaloDeskIconHost.exe --exit-guard` 守护进程会在异常退出或 `taskkill /F` 后 `0.8s` 内自动恢复全部桌面图标、主副屏原生任务栏、自动隐藏状态与溢出窗。

</details>

<details>
<summary><b>我的无线鼠标 / 键盘能显示电量吗？</b></summary>

内置 140+ 纯 C++17 驱动，覆盖主流蓝牙、2.4G 接收器及 USB/HID 设备（如罗技、雷蛇、雷柏、名龙星球 MX302 Pro 等）。少数 2.4G 接收器本身不上报电量（官方驱动同样读不到），切换蓝牙模式通常即可显示。

</details>

<details>
<summary><b>拔掉外接显示器，组件会乱跑吗？</b></summary>

不会。HaloDesk 按完整显示器拓扑分别保存布局，单屏与多屏各自独立，切换时自动恢复并做 250ms 稳定复检。

</details>

---

## 📄 许可协议与致谢

- 本项目整体按 **GNU Affero General Public License v3.0（AGPL-3.0）** 授权，完整条款见 [LICENSE](LICENSE)。
- 全部第三方开源库、驱动、运行时、数据与字体资源的许可及署名清单见 [THIRD-PARTY.md](THIRD-PARTY.md)。
- 诚挚感谢 [HloongDev/Lumedesktop](https://github.com/HloongDev/Lumedesktop)、[krisgfx9/Wireless-Device-Battery-Monitor](https://github.com/krisgfx9/Wireless-Device-Battery-Monitor)（BatteryHub）、[TranslucentTB](https://github.com/TranslucentTB/TranslucentTB)、[Folia Major](https://github.com/chthollyphile/folia-major) 及所有上游开源社区贡献者。

<details>
<summary>上游来源与商标声明（AGPL-3.0 第 7 条合规）</summary>

**HaloDesk** 是基于开源项目 [HloongDev/Lumedesktop](https://github.com/HloongDev/Lumedesktop)（v1.1.7，提交 `f1711d705f760070d8e2162026c8114359aaddac`）进行深度精简、性能重构与功能增强后的**独立社区分支**，遵循 **GNU Affero General Public License v3.0（AGPL-3.0）** 开源发布。

为严格尊重上游依据 AGPL-3.0 §7(e) 保留的 `Lume` 商标与视觉标识权，本项目已完整启用独立名称 **HaloDesk**、独立原创图标与独立运行命名空间，与上游 Lume 项目无隶属或背书关系。

</details>

<div align="center">

<sub>如果 HaloDesk 让你的 Windows 桌面更清爽好用，欢迎点一个 ⭐ Star 支持一下！</sub>

</div>
