<p align="center">
  <img src="docs/assets/halodesk-icon.png" alt="HaloDesk Logo" width="112" height="112" />
</p>

<h1 align="center">HaloDesk</h1>

<p align="center">
  <strong>轻量、本地优先、原生高性能的 Windows 10/11 桌面美化工作台</strong><br/>
  Dock 启动台 · Windows 灵动岛 · 液态玻璃 / 亚克力桌面组件 · 透明任务栏 · 140+ 无线外设电量监控 · 多屏拓扑记忆
</p>

<p align="center">
  <img alt="Platform" src="https://img.shields.io/badge/Platform-Windows%2010%2F11%20x64-0078D4?style=flat-square" />
  <img alt="Language" src="https://img.shields.io/badge/C%2B%2B17-Win32%20%2F%20Direct2D%20%2F%20WebView2-13478F?style=flat-square" />
  <img alt="License" src="https://img.shields.io/badge/License-AGPL--3.0-2EA043?style=flat-square" />
</p>

---

> **上游来源与商标声明（AGPL-3.0 第 7 条合规）**  
> **HaloDesk** 是基于开源项目 [HloongDev/Lumedesktop](https://github.com/HloongDev/Lumedesktop)（v1.1.7，提交 `f1711d705f760070d8e2162026c8114359aaddac`）进行深度精简、性能重构与功能增强后的**独立社区分支**，遵循 **GNU Affero General Public License v3.0（AGPL-3.0）** 开源发布。  
> 为严格尊重上游依据 AGPL-3.0 §7(e) 保留的 `Lume` 商标与视觉标识权，本项目已完整启用独立名称 **HaloDesk**、独立原创图标与独立运行命名空间，与上游 Lume 项目无隶属或背书关系。

---

## 核心特性

- **原生 Dock、启动台与最小化动效**
  - 应用固定、实时运行状态与窗口缩略图预览、图标分组、回收站拖拽、Windows 原生 Shell 右键菜单、系统控制中心与 macOS 风格最小化/还原动效。
- **Windows 灵动岛（Dynamic Island）**
  - 媒体控制与外置播放器实时歌词、QQ/微信与系统通知接入、快捷剪贴板/文件暂存、专注番茄计时、无线外设电量卡片与天气/系统信息紧凑组件。
- **11 款原生 Win32 / Direct2D 桌面组件**
  - **时间（10 种样式）**、**日历与日程待办**、**天气（MET Norway + GeoNames 本地城市库）**、**无线设备电量**、**桌面图标收纳**、**系统性能监控**、**倒数日**、**番茄钟**、**黄历**、**音频频谱**、**桌面音乐控制**。
  - 全组件支持 **液态玻璃（Liquid Glass）**、**磨砂玻璃（Frosted Glass）**、**亚克力（Acrylic）** 与 **无材质** 渲染，支持多显示器独立拓扑布局记忆与自动贴边吸附。
- **透明任务栏与桌面图标管理**
  - 集成 TranslucentTB 2026.2 核心，支持透明/磨砂/隐藏任务栏与权限自动降权启动，适配 Explorer 重启恢复。
- **极致轻量与隐私友好**
  - 零账号登录、零强制更新弹窗、零后台云端公告推送、零遥测上报；全部设置与日程仅保存在本地。

---

## 相比上游 Lumedesktop v1.1.7 的主要改进

### 新增功能
| 模块 | 说明 |
|---|---|
| **无线外设电量监控（140+ 驱动）** | 集成开源 [BatteryHub](https://github.com/krisgfx9/Wireless-Device-Battery-Monitor)（GPL-3.0）C++17 驱动引擎，原生支持蓝牙、2.4G 接收器、HID/USB 无线鼠标、键盘、耳机与手柄电量读取；新增独立桌面电量组件与灵动岛实时电量视图、低电量提醒、真实 HID 产品名识别与单设备显示过滤 |
| **多显示器拓扑布局记忆与热插拔修复** | 按完整显示器拓扑（分辨率/位置/DPI/主副屏）独立记录并恢复全部桌面组件坐标、尺寸与缩放；修复拔插外接显示器或混 DPI 切换时的防重叠误推偏、`WM_DPICHANGED` 过渡矩形覆盖、状态锁死与组件启动坐标不同步问题 |
| **高优先级登录计划任务自启** | 支持在普通 `Run` 注册表自启外一键注册登录即启计划任务（`HaloDesk Startup (<User>)`），消除开机启动延迟并自动隔离 `RUNASADMIN` 兼容标志与任务栏 COM 提权冲突 |
| **全组件亚克力材质** | 为 Dock、灵动岛与全部桌面组件新增本地壁纸亚克力模糊材质（`Acrylic`）及独立调节参数 |
| **独立命名空间与无损自动迁移** | 独立可执行文件（`HaloDesk.exe` / `HaloDeskIconHost.exe`）、注册表（`HKCU\Software\HaloDesk`）与数据目录（`%LOCALAPPDATA%\HaloDesk`）；首次启动自动非破坏性迁移既有 `%LOCALAPPDATA%\LumeSE`（或 `%LOCALAPPDATA%\Lume`）配置，原目录丝毫不改 |

### 性能与稳定性优化
- **深度精简体积与后台负载**：彻底移除静态/动态壁纸库与 `mpv` 播放器、云端账号与同步、后台更新轮询、云端公告推送、已停用的内置 Folia 3D 音乐可视化与 Node 运行时、轮盘菜单与便签模块（共精简 4,400+ 文件 / 约 114 万行历史冗余代码）。
- **低空闲 CPU / GPU 占用**：
  - 灵动岛空闲折叠时跳过软件 D2D 重绘与分层窗口上传；
  - 通知监听缓存已忽略 Toast ID 避免 WinRT 异常风暴；
  - 桌面层级策略定时器由 `250ms` 放宽至 `1000ms`，状态无变化时跳过全窗口遍历；
  - 无线外设充电期间消除无意义双轮询；
  - 启动台拖拽与开关动画改用快速线性缩放并延迟冗余表面上传，显著提升多图标高刷流畅度；
  - 系统媒体会话采用自适应轮询，外置歌词与桌面音乐 1Hz 定时器按需启停。
- **高权限兼容性加固**：透明任务栏核心自动通过 Explorer 令牌降权至 Medium IL 启动，彻底避免提权环境下的 XAML 任务栏接入失败（`0x80070005` / `0x800401E3`）。

---

## 安装与数据迁移

### 直接安装（推荐）
1. 前往本仓库 [Releases](https://github.com/YiRune/HaloDesk/releases) 下载最新 `HaloDesk-Setup-1.0.0.exe`；
2. 校验安装包 SHA-256 与 Release 说明一致；
3. 运行安装程序（需要系统已安装 [Microsoft Edge WebView2 Runtime](https://developer.microsoft.com/microsoft-edge/webview2/)，Windows 11 默认内置）。

### 从 Lume SE / Lume 无缝迁移
- 若本机此前使用过 Lume SE 或原版 Lume，首次运行 **HaloDesk** 时会自动检测 `%LOCALAPPDATA%\LumeSE`（若不存在则检测 `%LOCALAPPDATA%\Lume`），**只读复制**全部偏好设置、桌面组件布局（含多屏 `display-layouts.json`）、日程待办、Dock 固定项及无线外设缓存至 `%LOCALAPPDATA%\HaloDesk`。
- 迁移过程不会修改或删除原有目录；可在「设置 → 通用 → 用户数据目录」随时更改数据存储位置。

---

## 从源码构建

HaloDesk 支持在 Windows 10/11 x64 下使用 **Visual Studio 2022 Build Tools（MSVC x64）**、**CMake >= 3.25**、**Ninja** 与 **Inno Setup 6** 构建。详细步骤、依赖清单与测试方法请参阅 [`BUILDING.md`](BUILDING.md)。

```powershell
# 1. 在 VS 2022 x64 Native Tools 环境中配置并编译 Release
chcp 65001
cmake -S native-rebuild -B build-artifacts/native-rebuild/release --preset windows-release
cmake --build build-artifacts/native-rebuild/release --target LumeShell LumeIconHost LumeSetupShutdown lume-material-dll

# 2. 打包生成安装程序（输出至 release\HaloDesk-Setup-1.0.0.exe）
pwsh -NoProfile -ExecutionPolicy Bypass -File native-rebuild/tools/build-installer.ps1
```

---

## 许可协议与致谢

- 本项目整体按 **GNU Affero General Public License v3.0（AGPL-3.0）** 授权，完整条款见 [`LICENSE`](LICENSE)。
- 全部第三方开源库、驱动、运行时、数据与字体资源的许可及署名清单见 [`THIRD-PARTY.md`](THIRD-PARTY.md)。
- 诚挚感谢 [HloongDev/Lumedesktop](https://github.com/HloongDev/Lumedesktop)、[krisgfx9/Wireless-Device-Battery-Monitor](https://github.com/krisgfx9/Wireless-Device-Battery-Monitor)、[TranslucentTB](https://github.com/TranslucentTB/TranslucentTB)、[Folia Major](https://github.com/chthollyphile/folia-major) 及所有上游开源社区贡献者。
