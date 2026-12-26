# Smooth

上游为 [fursonek/smooth](https://github.com/fursonek/smooth/tree/54532c464760170e32c128003fa35e560bff170e)，版本 v0.5.0，提交 `54532c464760170e32c128003fa35e560bff170e`。

Copyright (c) 2026 Smooth contributors. HaloDesk 于 2026-12-26 适配下列 Rust 源码，并将窗口、绘制与交互接入 C++ 和 WebView2。

| 上游文件 | HaloDesk 中的使用与改动 |
| --- | --- |
| [crates/motion/src/lib.rs](https://github.com/fursonek/smooth/blob/54532c464760170e32c128003fa35e560bff170e/crates/motion/src/lib.rs) | `core/ui/smooth_motion.h` 的三种阻尼解、反向时的速度连续性、按压与分波参数。使用现有 FrameClock。 |
| `crates/compose/src/{glass,play}.rs`、`crates/shapes/src/color.rs` | 取局部光晕的衰减曲线与颜色混合方式，使用 WidgetCanvas、系统主题及 HaloDesk 的材质组件绘制。 |
| [crates/shell/src/views/quick.rs](https://github.com/fursonek/smooth/blob/54532c464760170e32c128003fa35e560bff170e/crates/shell/src/views/quick.rs)、`crates/shapes/src/geom.rs` | [Rust 布局模块](../../platform/windows/control_center/rust/quick.rs)保留主面板、混音器、托盘网格和五个子页的几何计算。改用定长控件列表和可见行裁剪，按 HaloDesk 现有功能调整快捷入口，加入输入法。 |
| `crates/shell/src/{ui,overlay,surface}.rs`、`views/quick.rs` | `quick_panel.cpp`、`quick_panel_view.cpp` 接入原生窗口、Direct2D、点击反馈与从状态胶囊展开的动画。保留 Windows 自带的 Win+A、托盘溢出窗口以及系统设置入口。 |
| `crates/platform/src/{audio,net,power}.rs` | `panel_outputs.cpp`、`panel_wireless.cpp`、`panel_power.cpp` 适配音频输出、无线设备和电源模式。通过 HaloDesk 后台队列执行，复核设备标识，首次连接和配对转到 Windows。 |
| `crates/shell/src/views/{bar,menu,start,mod}.rs`、`surface.rs` | Dock 状态区、预览、启动台和灵动岛的交互、内容过渡和弹出层设计。保留 HaloDesk 的输入法、收藏、智能隐藏与多显示器行为。设置页通过 CSS、Web Animations 和 View Transitions 实现同类反馈。 |

上游 shell 和 platform 按 [GPL-3.0-only](LICENSE-GPL-3.0) 提供。motion、compose 和 shapes 的双许可代码在此选用 [MIT](LICENSE-MIT)。以上许可文本随源码保留。

HaloDesk 使用现有 Win32 宿主和 Direct2D 绘制。通过 Windows UI Automation 访问 Explorer 已公开的托盘项，调用前重新验证身份。音频、无线设备和显示器控制走 Windows 接口。未引入上游的系统外壳替换逻辑、二进制文件或品牌资源。
