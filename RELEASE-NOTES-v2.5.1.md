# HaloDesk v2.5.1

发布日期 2026-12-30

这是一个聚焦桌面视觉质感、启动与切换稳态、中文输入与系统托盘可靠性的升级版本。全部 14 个组件与灵动岛同步切换为新一代 Smooth 磨砂玻璃与亚克力材质，桌面组件、Dock 与玻璃材质层由独立轻量呈现线程协同跟随，`Win+D` 保持零闪烁稳态。

## 重要变化

- **全组件 Smooth 磨砂玻璃与亚克力升级（M1/M2）**。磨砂玻璃改为共享 mip 链上的 16-tap 可分离二项核柔焦并配合烟熏对比度遮罩与 DPI 感知高光边缘，更省显卡且纯白背景下白字清晰；亚克力增加高饱和壁纸柔焦、纵向景深渐变与顶部 1px 高光边。
- **独立呈现线程与零闪烁 `Win+D`（W1/W2）**。全部桌面组件、Dock 与玻璃材质层由独立轻量 `DesktopDisplayHost` 呈现线程托管并与 `Progman`/`WorkerW` 宿主协同跟随，从应用返回桌面或空桌面按 `Win+D` 均保持稳定可见，主界面与热键零阻塞。
- **Smooth 开始菜单图标缓存秒开（B4）**。新增 96 项有界 LRU 图标缓存与首帧热目录直出，反复打开开始菜单即时呈现缓存图标，应用列表变化时自动刷新并清理。
- **Dock 固定区与运行区高对比分隔线（W2-A2）**。分隔线升级为双层对比描边，在无材质模式下覆盖纯白网页或浅色窗口时同样清晰可见。

## 完整体验升级与核心修复（相较 v2.5.0）

### 一、体验升级

- **M1 · 磨砂玻璃 16-tap mip 柔焦与可读性保护**：统一升级全部 14 个桌面组件与灵动岛的 Smooth 磨砂玻璃着色路径，引入 `lightForeground` 可读性保护、单调下沉渐变幕与 DPI 感知边缘高光；单测校验面板内部文字对比度 `minimum >= 4.5`。
- **M2 · 亚克力背景质感提升**：提升壁纸色彩饱和度与暗色面板分层，加入纵向景深渐变与 DPI 感知高光边。
- **W1 / W2 · 分离式 `DesktopDisplayHost` 与 `LumeGlass` `Progman` 绑定**：
  - 针对 Windows 11 Build 26300 `#32769` `EVENT_OBJECT_REORDER / OBJID_CLIENT`，在单次 UI 批次内以 `DeferWindowPos` 批量重排被抬升的 Explorer 宿主，消除 Dock 闪现再隐藏。
  - 将桌面组件、时钟、日历、Dock 与玻璃材质层的可视层迁移到独立轻量异步呈现线程，输入层与可视层解耦，确保 `Win+D` 与宿主切换期间 `LumeGlass` 始终随宿主与组层级有序排布且跨线程保持点击穿透。
- **B4 · Smooth 开始菜单热目录与 96 项 LRU 图标缓存**：保留暖目录首帧直出与有界 96 项图标 LRU 缓存，消除反复打开时的闪烁与重载延迟。
- **W2-A2 · Dock 分隔线高对比度升级**：固定区与运行区之间的分隔线改用双层对比描边，无材质模式与浅色窗口背景下依然清晰辨识。

### 二、缺陷修复与工程改进

- **B1 · 开机/重启 Explorer 竞态与微信直接唤起**：在托盘托管或隐藏系统任务栏前等待 Explorer 就绪，消除开机/重启后的状态竞态；改善 Smooth 托盘对微信等应用的直接唤起可靠性。
- **B2 · 全仓中文输入法预编辑重复渲染修复**：统一中文 IME 预编辑单次渲染并隔离开始菜单搜索输入，避免候选字/拼音双份绘制。
- **B3 · Smooth 托盘一致性与防饥饿**：补齐缺失的 `HWND_MESSAGE` 与 GUID 托盘图标，保留合法 Explorer 宿主，修复部分扫描下的防饥饿与动态悬停提示（tooltip）同步问题。
- **W2-B · 高 DPI 短距离拖拽材质余量修复**：按渲染显示器 DPI 动态缩放拖拽余量与透镜几何，消除 144 DPI（150%）等缩放比例下短距离拖动时的边缘裁切/错位。
- **构建与清单修复**：为 `lume-widget-ui` 增加 `MSVC` `INTERFACE` `Microsoft.Windows.Common-Controls` `6.0.0.0` manifest 依赖，修复 `DesktopDisplayHost` 消费方在 legacy `comctl32.dll` v5.82 环境下因 `GetWindowSubclass` 按名导入导致的 `0xc0000139` 加载失败。
- **F8 · 静默回归并行加速**：`test-quiet.ps1 -Suite All` 并行执行各测试组，完整静默回归（374 项测试）可在约 2 分钟内完成。

## 已知限制

- **安装包未数字签名**：请从官方 GitHub Releases 下载，运行前核对文件大小和 SHA-256。
- **实机差异**：多屏混合缩放、热插拔、`Win+D` 极端序列以及不同版本微信/QQ 的托盘交互仍建议结合本机实测确认。
- **150% DPI 下的两条遗留单测断言**：在 144 DPI 环境中，`lume-native-calendar-window-test`（第 652 行 `default DIP size`）与 `lume-native-widget-window-test`（第 970 行硬编码 `-7`/`-8` px 吸附间距断言）待后续小修对齐；对应 W2 `DesktopDisplayHost` 核心回归（`unowned calendar input and layered visual`、`SplitHitRegression()`）均已通过。

## 升级与下载

正式发布后，可在设置的「关于」页检查更新，或从 [HaloDesk 官方发布页](https://github.com/YiRune/HaloDesk/releases) 下载安装包。覆盖升级会保留现有偏好和待办数据。

安装包 [HaloDesk-Setup-2.5.1.exe](https://github.com/YiRune/HaloDesk/releases/download/v2.5.1/HaloDesk-Setup-2.5.1.exe)

文件大小 30456559 字节（29.05 MiB）

SHA-256 C6199CB3173581D906C830F30A466A52982FD22EB56AD1174AE57F255C8717B0
