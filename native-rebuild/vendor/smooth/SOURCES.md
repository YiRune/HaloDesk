# Smooth

上游为 [fursonek/smooth](https://github.com/fursonek/smooth/tree/54532c464760170e32c128003fa35e560bff170e)，版本 `v0.5.0`（Rust edition `2021`，`rust-version = "1.90"`），提交 `54532c464760170e32c128003fa35e560bff170e`（本地对照快照 `build-artifacts/smooth-54532c464760170e32c128003fa35e560bff170e`）。

Copyright (c) 2026 Smooth contributors. HaloDesk 于 2026-12-26 接入以下 Rust crate、适配 `shell`/`platform` 文件及 C++ 实现，窗口宿主、系统调用与设置页仍由 HaloDesk 现有 Win32/Direct2D/WebView2 承担。

## 1. 本地 vendored crates（`native-rebuild/vendor/smooth/crates/`）

以下三个 crate 与上游提交 `54532c464760170e32c128003fa35e560bff170e` 同目录文件逐文件核对无差异（`git diff --no-index` 退出码 `0`）：

| Crate | 版本 | 包含源码 | `Cargo.toml` 声明许可 | 随附许可文件 |
| --- | --- | --- | --- | --- |
| `smooth-compose` | `0.5.0` | `src/{effect,gfx,glass,lib,painter,parts,play,thumbs}.rs` | `MIT OR Apache-2.0` | `crates/compose/LICENSE-MIT`、`LICENSE-APACHE` |
| `smooth-motion` | `0.5.0` | `src/lib.rs` | `MIT OR Apache-2.0` | `crates/motion/LICENSE-MIT`、`LICENSE-APACHE` |
| `smooth-shapes` | `0.5.0` | `src/{color,geom,lib}.rs` | `MIT OR Apache-2.0` | `crates/shapes/LICENSE-MIT`、`LICENSE-APACHE` |

未引入 `crates/core`、`crates/platform`、`crates/shell` 整个 crate，也未引入上游二进制文件、`crates/shell/res/smooth.ico` 或 `crates/shell/res/smooth.manifest`。

## 2. Cargo 静态库 `halodesk_smooth`（`platform/windows/control_center/rust/`）

由 `cmake/QuickPanelRust.cmake`（被 `cmake/Dock.cmake` 引入）以 `x86_64-pc-windows-msvc`、`RUSTFLAGS=-Ctarget-feature=+crt-static`、`--release --locked` 构建为静态库 `halodesk_smooth.lib`（固定工具链 Rust `1.90.0`），链接系统库 `ws2_32`、`userenv`、`bcrypt`、`ntdll`、`advapi32`、`synchronization`、`kernel32`。

- **直接本地 crate 依赖**（`Cargo.toml`）：`smooth-compose`、`smooth-motion`、`smooth-shapes`（`../../../../vendor/smooth/crates/*`）。
- **外部注册表依赖**（`Cargo.lock`）：`windows 0.62.2`、`windows-core 0.62.2`、`windows-collections 0.3.2`、`windows-future 0.3.2`、`windows-numerics 0.3.1`、`windows-implement 0.60.2`、`windows-interface 0.59.3`、`windows-link 0.2.1`、`windows-result 0.4.1`、`windows-strings 0.5.1`、`windows-threading 0.2.1`、`serde 1.0.230`、`serde_core 1.0.230`、`serde_derive 1.0.230`、`proc-macro2 1.0.107`、`quote 1.0.47`、`syn 2.0.119`、`syn 3.0.10`、`unicode-ident 1.0.27`。
- **crate 内 Rust 源码**：

| 文件 | 来源与许可标注 | 用途与主要改动 |
| --- | --- | --- |
| `bar.rs` | Smooth `54532c4`，`GPL-3.0-only`（2026-12-26） | 状态胶囊两端内容布局、图标与百分比辅助，调用 `smooth_compose::painter::Shared` 与 `smooth_shapes`。 |
| `quick.rs` | Smooth `54532c4`，`GPL-3.0-only`（2026-12-26） | 快捷面板主视图、混音器、托盘网格与子页几何布局（使用 `smooth_shapes`），适配 HaloDesk 动作与状态字段。 |
| `start.rs` | Smooth `54532c4`，`crates/shell/src/views/start.rs`，`GPL-3.0-only`（2026-12-27） | 开始菜单的搜索、应用网格和页脚。新增固定区、可滚动的分类卡片和分组详情。 |
| `home.rs` | Smooth `54532c4`，`crates/shell/src/views/{home,bar}.rs`，`GPL-3.0-only`（2026-12-27） | 移植时钟、媒体卡、计时和通知视图。接入共享待办和农历，日历默认展开，进度只读，移除剪贴板和播放器切换。 |
| `menu.rs`、`flyouts.rs` | Smooth `54532c4`，`crates/shell/src/{views/menu,layout,overlay}.rs`，`GPL-3.0-only`（2026-12-27） | 同窗子菜单、开始页分类浮窗与输入层级。 |
| `tray_grid.rs` | HaloDesk 对 Smooth 合成和动效库的适配 | 以托盘注册标识复用图层，处理拖动让位和松手归位。 |
| `usage.rs` | Smooth `54532c4`，`crates/shell/src/views/{bar,widgets}.rs`，`GPL-3.0-only`（2026-12-27） | 悬浮岛按服务绘制同心额度环，详情列出每个额度窗口的剩余量和重置时间。 |
| `surface.rs` | Smooth `54532c4`，`GPL-3.0-only`（2026-12-26） | 单一玻璃容器、合成器动画、分页与列表交叉淡入（使用 `smooth_compose::{glass,parts,play}`、`smooth_motion`、`smooth_shapes`）。 |
| `ui.rs` | Smooth `54532c4`，`GPL-3.0-only`（2026-12-26） | 控件绘制、点击热区声明与 Segoe Fluent Icons 字形常量（使用 `smooth_compose`、`smooth_shapes`）。 |
| `views.rs` | Smooth `54532c4`，`crates/shell/src/views/mod.rs`，`GPL-3.0-only`（2026-12-26 / 2026-12-27） | `Surface` 路由（原地更新/内容切换/整页切换），以及 `What::Tip` 尺寸、色块、圆角与绘制。 |
| `tip.rs` | Smooth `54532c4`，`crates/shell/src/{layout,overlay,input}.rs` 与 `views/bar.rs`，`GPL-3.0-only`（2026-12-27） | 保留上游托盘提示 `What::Tip`、9 DIP 间距、`layout::above` 定位、进出场动效与离开队列清理。宿主首次悬停等待 150 ms，提示可见时换图标等待 65 ms。 |
| `lib.rs` | HaloDesk 桥接源码（未标注上游文件头） | 单一 UI 线程合成目标与 C ABI 导出，异常转 `HRESULT`。 |
| `snapshot.rs` | HaloDesk 桥接源码（未标注上游文件头） | 单次同步调用有效的 UTF-16 与预乘 BGRA 快照解码。 |
| `state.rs` | HaloDesk 桥接源码（未标注上游文件头） | 静态库内部自有视图数据与 `Command` 枚举。 |
| `tray.rs`、`tray_host.rs` | Smooth `54532c4`，`crates/platform/src/tray.rs`，`GPL-3.0-only`（2026-12-26） | 托盘消息解析、增删改、GUID 身份、版本化点击回调、兼容转发和接收窗口。改用独立线程生命周期、合并通知和每次注册独有的令牌。 |
| `tray_image.rs` | Smooth `54532c4`，`crates/platform/src/image.rs`，`GPL-3.0-only`（2026-12-26） | 从应用传入的 HICON 提取预乘像素，兼容掩码与单色图标。 |
| `layout.rs` | Smooth `54532c4`，`crates/core/src/layout.rs`，`GPL-3.0-only` | 原文件及测试原样移入。`lib.rs` 调用 `grow`，按 `shell/src/layout.rs` 的边距和相对位置计算展开方向。 |
| `tray_menu.rs` | Smooth `54532c4`，`crates/core/src/tray_menu.rs`，`GPL-3.0-only` | 原文件及测试原样移入。右键菜单焦点转换由 `tray_host.rs` 与 `quick_panel.cpp` 按上游 `shell/src/app.rs` 衔接。 |

## 3. C++ 实现与改动出处

以下来源、许可与日期均按各文件顶部实际注释记录（`lume-control-center` 源码均列于 `cmake/Dock.cmake`）：

| HaloDesk 文件 | 文件头标注的上游来源 | 标注许可与说明 |
| --- | --- | --- |
| `core/ui/smooth_motion.h` | `crates/motion/src/lib.rs` | `MIT`（`vendor/smooth/LICENSE-MIT`）；三种阻尼解与连续速度，接入现有 `FrameClock`。 |
| `platform/windows/control_center/quick_panel.cpp` | `crates/shell/src/{surface,overlay}.rs`、`views/quick.rs` | `GPL-3.0-only`。Win32 宿主复用同一状态胶囊展开控制中心和后台应用。 |
| `platform/windows/control_center/clock_page.cpp` | `crates/shell/src/views/home.rs`、`crates/core/src/date.rs` | `GPL-3.0-only`。使用 HaloDesk 的日历模型处理日期导航和待办。 |
| `platform/windows/dock/dock_notifications.cpp` | `crates/platform/src/notify.rs` | `GPL-3.0-only`。复用 Dock 通知监听线程，只在时间页请求通知正文。 |
| `platform/windows/control_center/quick_panel_view.{h,cpp}` | 无直接移植声明（桥接 `halodesk_smooth` ABI） | 线程亲和的 Windows 快照与动作桥接层，布局/绘制/动画由 Rust 静态库持有。 |
| `platform/windows/control_center/panel_outputs.{h,cpp}` | `crates/platform/src/audio.rs`、`crates/shell/src/views/quick.rs` | `GPL-3.0-only`；音频输出枚举/切换与未公开音频策略客户端移植。 |
| `platform/windows/control_center/panel_power.{h,cpp}` | `crates/platform/src/power.rs`（L35-L105: `Mode`/`plans`/`set_mode`/`set_plan`），参考 `crates/shell/src/views/quick.rs` | `GPL-3.0-only`；电源方案通过 `powrprof.lib`，overlay 模式动态解析 `powrprof.dll` 导出，不含电池/亮度逻辑。 |
| `platform/windows/control_center/panel_brightness.cpp` | `crates/platform/src/power.rs` | `GPL-3.0-only`。按显示目标绑定内屏、WMI、HDR 或 DDC/CI 通道。 |
| `platform/windows/control_center/panel_wireless.{h,cpp}` | `crates/platform/src/net.rs`、`crates/shell/src/views/quick.rs` | `GPL-3.0-only`；异步扫描、已知网络切换、临时配置首次连接和蓝牙设备发现配对。 |
| `platform/windows/control_center/panel_picker.{h,cpp}` | `crates/shell/src/{pick,acts,input}.rs` | `GPL-3.0-only`；用户显式点击后启动屏幕取色器。 |
| `platform/windows/control_center/panel_session_menu.{h,cpp}` | `crates/shell/src/views/menu.rs`（`Menu::Power`）、`acts.rs`、`crates/platform/src/util.rs` | `GPL-3.0-only`；电源会话菜单。 |
| `platform/windows/control_center/panel_shortcut.{h,cpp}`、`panel_shortcut_machine.h` | `crates/platform/src/keys.rs` | `GPL-3.0-only`。Win+A 与单按 Win 的独立路由和组合键处理。 |
| `platform/windows/control_center/panel_start.{h,cpp}` | `crates/platform/src/{apps,image}.rs` | `GPL-3.0-only`。枚举和启动 Windows 应用，按需提取图标。HaloDesk 另从 Windows 导出的开始布局读取顺序。 |
| `platform/windows/control_center/panel_usage.{h,cpp}`、`panel_feed.{h,cpp}` | `crates/core/src/{usage,date}.rs`、`crates/shell/src/jobs.rs`、`crates/platform/src/agents.rs` | `GPL-3.0-only`。限制本地额度数据的读取量，在后台汇总有效窗口。 |
| `platform/windows/control_center/panel_accent.{h,cpp}` | `crates/shell/src/jobs.rs`、`crates/platform/src/wallpaper.rs` | `GPL-3.0-only`。壁纸采样经 `hd_panel_accent` 交给上游 `smooth_shapes::color::accent`。 |
| `platform/windows/control_center/start_page.{h,cpp}`、`panel_start_identity.h`、`panel_antigravity.{h,cpp}`、`panel_usage_process.{h,cpp}` | HaloDesk 自有扩展 | 开始菜单的分组投影、固定项补充和图标缓存，以及 Antigravity CLI 额度适配。 |
| `platform/windows/control_center/panel_backend.h`、`panel_actions`、`panel_access`、`panel_project`、`panel_vpn`、`panel_hotspot`、`panel_toggles` | HaloDesk Windows 接口封装 | 系统快捷操作。布尔属性的接口签名参考 [GPII ISettingItem](https://github.com/GPII/windows/blob/d5a5a66059c308729ca6f8099e06819f77fdddb9/settingsHelper/SettingsHelperLib/ISettingItem.h)。 |
| `platform/windows/control_center/panel_devices.{h,cpp}`、`tray_catalog.{h,cpp}`、`system_controls.{h,cpp}` | HaloDesk 自身接口封装 | `tray_catalog` 将 Rust 托盘快照转换为界面数据，管理拖放预览与匿名顺序键。 |
| `platform/windows/dock/dock_spring.h` | `crates/shell/src/{overlay,surface}.rs`、`crates/compose/src/{play,glass}.rs`（并复用 `smooth_motion.h`） | `GPL-3.0-only`；保留 Dock/启动台共用的逐帧弹簧接口。 |
| `platform/windows/dock/dock_window.cpp`（L46 起） | `crates/shell/src/views/{bar,widgets}.rs`、`crates/shell/src/{overlay,surface,ui,render}.rs`、`crates/shapes/src/color.rs`、`crates/compose/src/{painter,play,glass}.rs` | `GPL-3.0-only`；在 Dock DIP 坐标下适配状态区、变换与绘制。 |
| `platform/windows/dock/launchpad_window.cpp` | `crates/shell/src/{layout,overlay,surface,input,ui}.rs`、`views/{start,bar,mod}.rs` | `GPL-3.0-only`；适配到 Win32/D2D 保留玻璃时间轴、原生 EDIT、分页网格与四边 Dock。 |
| `platform/windows/dynamic_island/island_motion.h` | `crates/shell/src/{surface,views/mod}.rs`、`crates/compose/src/{glass,play}.rs` | `GPL-3.0-only`；灵动岛内容与材质过渡参数。 |
| `platform/windows/dynamic_island/island_window.cpp`（L213、L1056） | `crates/shell/src/surface.rs`、`crates/compose/src/glass.rs`、`crates/shell/src/views/{bar,home}.rs` | `GPL-3.0-only`；采样曲线与媒体 HUD 适配。 |
| `platform/windows/dock/dock_sources.cpp` | `crates/platform/src/net.rs` | `GPL-3.0-only`，按当前 Windows Internet 连接配置读取网络类型与信号。 |

启动台和收纳使用的 `platform/windows/material/smooth_launchpad.h` 与 `materials/frosted-glass.h` 参考 `crates/shapes/src/color.rs` 的深色调色板及 `crates/compose/src/glass.rs` 的边缘和阴影。两处上游来源均为 `MIT OR Apache-2.0`，本地适配到现有材质渲染通道。

`platform/windows/control_center/rust/popup.rs` 直接用 `smooth-compose` 的 `Glass` 和 `Backdrop::Live` 合成 Dock 自绘菜单及其 Win32 前景。`quick_tiles.rs` 用同一合成库为每个快捷命令保留独立图层。`motion.rs` 在 `smooth-motion` 的弹簧参数上适配三档弹性设置。以上两个上游库的许可均为 `MIT OR Apache-2.0`。

## 4. 随附许可文本

- 上游根 `Cargo.toml`（`54532c464760170e32c128003fa35e560bff170e`）声明 `license = "GPL-3.0-only"`（`smooth-shell` 与 `smooth-platform` 均使用 `license.workspace = true`），许可文本位于 [LICENSE-GPL-3.0](LICENSE-GPL-3.0)。
- `smooth-compose`、`smooth-motion`、`smooth-shapes` 各声明 `license = "MIT OR Apache-2.0"`，对应文本保留在各自 crate 目录的 `LICENSE-MIT`、`LICENSE-APACHE` 及顶层 [LICENSE-MIT](LICENSE-MIT)。
- 本文仅客观记录文件来源、依赖与许可标注，不包含法律意见或合规结论。
