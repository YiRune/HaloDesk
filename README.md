<div align="center">

<img src="docs/assets/halodesk-icon.png" alt="HaloDesk Logo" width="120" height="120" />

# HaloDesk

### 轻量 · 本地优先 · 原生高性能的 Windows 桌面美化工作台

**Dock 启动台 · Windows 灵动岛 · 液态玻璃 / 亚克力桌面组件 · 透明任务栏 · 140+ 无线外设电量监控 · 多屏拓扑记忆**

[![Latest Release](https://img.shields.io/github/v/release/YiRune/HaloDesk?style=flat-square&color=0078D4)](https://github.com/YiRune/HaloDesk/releases/latest)
[![Downloads](https://img.shields.io/github/downloads/YiRune/HaloDesk/total?style=flat-square&color=2EA043)](https://github.com/YiRune/HaloDesk/releases)
[![Platform](https://img.shields.io/badge/Platform-Windows%2010%2F11%20x64-0078D4?style=flat-square)](https://github.com/YiRune/HaloDesk/releases/latest)
[![C++17](https://img.shields.io/badge/C%2B%2B17-Win32%20%2F%20Direct2D%20%2F%20WebView2-13478F?style=flat-square)](BUILDING.md)
[![License: AGPL-3.0](https://img.shields.io/badge/License-AGPL--3.0-2EA043?style=flat-square)](LICENSE)

[⬇️ 下载 HaloDesk-Setup-1.0.0.exe](https://github.com/YiRune/HaloDesk/releases/latest) · [📖 完整改进清单](IMPROVEMENTS.md) · [🔨 从源码构建](BUILDING.md) · [📝 更新日志](CHANGELOG.md)

</div>

---

## ✨ 一眼看懂

| | HaloDesk v1.0.0 | 上游 Lumedesktop v1.1.7 |
| :--- | :--- | :--- |
| **联网** | ✅ 100% 本地优先，零账号、零云同步、零更新弹窗、零后台公告 | 含壁纸库、账号登录、VIP、自动更新、远端公告 |
| **主程序** | **9.45 MB** | 11.73 MB |
| **UI 文件** | **267 个**（-62.9%） | 720 个 |
| **空闲内存** | Working Set **129–137 MB**（-22% ~ -26%） | 175.6 MB |
| **空闲 CPU** | **~5.68%**（单核参考） | ~10.0% |
| **无线外设电量** | ✅ 内置 140+ 驱动，桌面组件 / 灵动岛 / 控制中心全接入 | ❌ 无原生多品牌电量系统 |
| **多屏切换** | ✅ 完整拓扑记忆，拔插显示器不跑位 | 跨屏 / 混 DPI 易偏移 |

> 数据来源：Lume SE 阶段同配置实测对比，详见 [IMPROVEMENTS.md](IMPROVEMENTS.md) §2.4。

---

## 🖼️ 预览

![HaloDesk 桌面全景](docs/assets/screenshot-desktop.png)

![灵动岛与设备电量](docs/assets/screenshot-island.png)

![无线外设电量组件](docs/assets/screenshot-battery.png)

---

## 🚀 核心功能

<table>
<tr>
<td width="50%">

### 🧲 Dock 与启动台
macOS 风格 Dock：应用固定、运行状态、窗口缩略图预览、图标分组、回收站拖拽、原生 Shell 右键菜单、最小化动效。
高刷优化后，Dock 悬停单帧耗时 **12.41–26.45 ms → 1.81–2.03 ms**。

</td>
<td width="50%">

### 🌊 Windows 灵动岛
媒体控制与外置播放器实时歌词、QQ / 微信与系统通知、剪贴板 / 文件暂存、番茄计时、无线外设电量卡片、天气与系统信息。
微信 / QQ 藏在托盘里也能原生唤醒，不会假死。

</td>
</tr>
<tr>
<td width="50%">

### 🧩 11 款桌面组件
时间（10 种样式）、日历与待办、天气、**无线设备电量**、图标收纳、性能监控、倒数日、番茄钟、黄历、音频频谱、桌面音乐控制。
全组件支持液态玻璃 / 磨砂玻璃 / **亚克力** / 无材质。

</td>
<td width="50%">

### 🔋 无线外设电量监控
内置 **140+ 纯 C++17 驱动**（源自 BatteryHub），覆盖蓝牙、2.4G 接收器、HID/USB 鼠标、键盘、耳机、手柄与笔记本电池。
桌面组件 3 种样式（列表 / 环形网格 / 紧凑横条），支持真实 HID 产品名、设备别名与隐藏管理。

</td>
</tr>
<tr>
<td width="50%">

### 🖥️ 透明任务栏
集成 TranslucentTB 2026.2 核心：透明 / 磨砂 / 隐藏任务栏，Explorer 重启自动恢复。
高权限启动时自动降权至 Medium IL，避免 `0x80070005` / `0x800401E3`。

</td>
<td width="50%">

### 🖥️ 多屏拓扑记忆
按完整显示器拓扑（位置 / 分辨率 / DPI / 主副屏）独立保存每套布局，笔记本单屏 ↔ 外接双屏互不覆盖。
拔插显示器、混 DPI 切换不再推偏组件，250ms 稳定复检。

</td>
</tr>
</table>

### 🔒 轻量与隐私

- **零账号登录 · 零强制更新 · 零后台公告 · 零遥测** — 所有设置与日程只保存在本地
- **开机自启三档**：关闭 / 普通注册表自启 / **高优先级登录计划任务**（无 UAC 秒启）
- **精简 4,462 个冗余文件**（约 114 万行）：移除壁纸库与 mpv、云端账号、自动更新、Folia 3D 可视化与 Node 运行时、轮盘菜单与便签

---

## 🆕 相比上游的主要改进

| 模块 | HaloDesk 做了什么 |
| :--- | :--- |
| **无线外设电量监控** | 集成 BatteryHub（GPL-3.0）C++17 驱动引擎；独立桌面电量组件 + 灵动岛实时电量视图 + 低电量提醒；充电中不显示失真百分比，统一显示「充电中」 |
| **多显示器拓扑记忆** | `display-layouts.json` 按拓扑独立记录并恢复 13 类组件坐标、尺寸与缩放；修复 `WM_DPICHANGED` 覆盖、防重叠误推偏、状态锁死 |
| **高优先级开机自启** | 一键注册 `HaloDesk Startup (<User>)` 登录计划任务，消除开机延迟，自动清理 `RUNASADMIN` 冲突标志 |
| **全组件亚克力材质** | Dock、灵动岛与全部桌面组件新增本地壁纸采样 `Acrylic` 材质与模糊 / 着色调节 |
| **独立命名空间与迁移** | 独立 `HaloDesk.exe`、`HKCU\Software\HaloDesk`、`%LOCALAPPDATA%\HaloDesk`；首次启动自动无损迁移 Lume SE / Lume 配置，原目录不动 |

完整清单见 [IMPROVEMENTS.md](IMPROVEMENTS.md)。

---

## ⬇️ 安装

### 系统要求

| 项目 | 要求 |
| :--- | :--- |
| 系统 | Windows 10 / 11 x64 |
| 运行时 | Microsoft Edge WebView2 Runtime（Windows 11 默认内置） |
| 安装包 | `HaloDesk-Setup-1.0.0.exe` · 28.43 MB |

### 1. 直接安装（推荐）

1. 前往 [**Releases**](https://github.com/YiRune/HaloDesk/releases/latest) 下载最新 `HaloDesk-Setup-1.0.0.exe`
2. 校验 SHA-256：`FEB1B1CCF87E47ED5CA12F5F87400FEF035C5DFEB877630AA1397C380B7EB223`
3. 运行安装程序即可

### 2. 从 Lume SE / Lume 无缝迁移

首次运行 HaloDesk 时，会自动检测 `%LOCALAPPDATA%\LumeSE`（若无则检测 `%LOCALAPPDATA%\Lume`），**只读复制**偏好设置、桌面组件布局（含多屏 `display-layouts.json`）、日程待办、Dock 固定项与无线外设缓存至 `%LOCALAPPDATA%\HaloDesk`。

迁移不会修改或删除原目录；可在「设置 → 通用 → 用户数据目录」随时更改存储位置。

---

## 🔨 从源码构建

Windows 10/11 x64 · Visual Studio 2022 Build Tools（MSVC x64）· CMake ≥ 3.25 · Ninja · Inno Setup 6

```powershell
# 1. 在 VS 2022 x64 Native Tools 环境中配置并编译 Release
chcp 65001
cmake -S native-rebuild -B build-artifacts/native-rebuild/release --preset windows-release
cmake --build build-artifacts/native-rebuild/release --target LumeShell LumeIconHost LumeSetupShutdown lume-material-dll

# 2. 打包生成安装程序（输出至 release\HaloDesk-Setup-1.0.0.exe）
pwsh -NoProfile -ExecutionPolicy Bypass -File native-rebuild/tools/build-installer.ps1
```

详细步骤、依赖清单与测试方法见 [BUILDING.md](BUILDING.md)。
构建验证：Release 全量编译 0 错误 0 警告；`ctest` **15/15** 核心 C++ 单元测试通过。

---

## ❓ 常见问题

<details>
<summary><b>和上游 Lumedesktop 是什么关系？</b></summary>

HaloDesk 是基于 Lumedesktop v1.1.7 的独立社区分支，不是官方 fork。
已按 AGPL-3.0 §7(e) 启用独立名称、原创图标与独立运行命名空间，与上游无隶属或背书关系。

</details>

<details>
<summary><b>我的鼠标 / 键盘能显示电量吗？</b></summary>

看品牌与连接方式：蓝牙、2.4G 接收器、HID/USB 的无线鼠标、键盘、耳机、手柄大多支持（内置 140+ 驱动）。
部分设备走 2.4G 本身不上报电量，连官方驱动也读不到，这种换蓝牙模式一般就能读到。

</details>

<details>
<summary><b>拔掉外接显示器，组件会乱跑吗？</b></summary>

不会。HaloDesk 按完整显示器拓扑分别保存布局，单屏与多屏是两套独立布局，切换时自动恢复，250ms 稳定复检。

</details>

<details>
<summary><b>会上传我的数据吗？</b></summary>

不会。零账号、零云同步、零遥测，所有设置与日程只保存在本地 `%LOCALAPPDATA%\HaloDesk`。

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
