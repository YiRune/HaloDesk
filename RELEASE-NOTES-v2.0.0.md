# HaloDesk v2.0.0 发行说明

> **发布日期**：2026-12-24  
> **Git 基线**：`v1.0.3` (`a0dfc87`) → **`v2.0.0`** (`dcaeb4f`)  
> **改动规模**：110 个文件变更（`+10,951` / `-3,284` 行）

**HaloDesk v2.0.0** 是一次里程碑式的大版本更新：全新双主题工作台、可全面接棒 Windows 原生状态栏的 Dock 悬浮状态胶囊、直连原生控制中心、零闪现托盘静默唤醒、智能自动隐藏防遮挡、强杀/崩溃守护恢复以及 GitHub Releases 在线更新全部落地，并完成了一轮独立盲审的 P0/P1 收口修复。

---

## 📦 下载与校验

| 文件 | 大小 | SHA-256 |
| :--- | :--- | :--- |
| **`HaloDesk-Setup-2.0.0.exe`** | `28.48 MB` (`29,865,997 bytes`) | `EA9BE96A57E9F9402A714B94DF65E71F132DB009D5EB8A7DA425688A5B03D027` |

- **系统要求**：Windows 10 / 11 x64 + Microsoft Edge WebView2 Runtime（Win11 默认内置）
- **无损升级**：从 `v1.0.x` 或 Lume SE / Lume 直接运行安装程序覆盖升级即可，现有 `.json` 偏好设置、多屏布局、`Data\` 待办数据与日志会 **100% 保留**

---

## ✨ 重大新功能

### 1. 全新 HaloDesk 双主题设置工作台
- 支持 **曜石深色 / 雾白浅色 / 跟随系统** 三态切换
- 左侧常驻导航 + 扁平化单页设置 + 合并后的 Dock 设置页
- 完成 **27 个视图 × 深浅双主题 × 开关双状态 = 108 场景** 无头 WCAG 2.1 AA 对比度巡检并清零问题

### 2. Dock 右侧悬浮状态胶囊（全面接棒原生状态栏）
- 透明模式下右侧独立悬浮胶囊，随系统 `SystemUsesLightTheme` 自动切换浅/深色
- 集成布局：原生 `^` 系统托盘 ｜ `[Wi-Fi + 音量 + 电池]` 统一快捷控制板块（滚轮调音量、中键静音）｜ 无底色实时输入法指示（大写锁定就地切为琥珀色 `A`）｜ 双行时钟/日期与通知中心（未读红点）
- 电池内芯宽度随 `0%–100%` 实时变化，颜色语义优先级：**省电/节能模式（琥珀黄）> 低电量 ≤20%（红）> 充电/满电 ≥98%（绿）> 普通放电**；充电与插电满电统一显示小闪电

### 3. 直连 Windows 原生控制中心 & 纯原生托盘 `^` 静默唤醒
- 移除 450+ 行自绘控制中心后端，改为秒开 Windows 原生 `ControlCenterWindow` 并精准对齐悬浮岛正上方（底部留 6 DIP 间距，含锚点守护与 240ms 防重开防抖）
- 微信 / QQ 保留在真·原生 `^` 系统托盘中，完整保留**原生悬停消息预览**与**原生右键菜单**
- 新增 **`SilentOverflowCloak` 静默隐身唤醒**：点击 Dock 微信/QQ 时，以 `WS_EX_LAYERED | WS_EX_TRANSPARENT` + `alpha=0` 在完全隐身状态下完成 UIA 唤醒并即时关闭溢出窗，全程零闪现、零多开登录框

### 4. Dock「智能自动隐藏」防遮挡机制
- 可在 **Dock → 设置 → 显示** 中切换「桌面层 / 智能隐藏」
- 统一仅参考**最前前台窗口**判断是否遮挡：无遮挡正常显示，重叠或同屏最大化时自动隐藏并释放玻璃层
- 鼠标移至屏幕底边前景置顶唤出，操作/拖拽/开浮层期间保持可见，移开约 `180ms` 自动收回

### 5. 强制退出 / 崩溃自动守护恢复（`ExitGuard`）
- `HaloDeskIconHost.exe` 新增 `--exit-guard` 零 CPU 阻塞守护进程
- 主进程异常退出或被 `taskkill /F` 强杀时，**0.8s 内自动恢复**全部桌面图标、主副屏原生任务栏、任务栏自动隐藏状态及被静默隐身的溢出窗

### 6. 设置窗口原生体验与 Dock 完整兼容
- 关闭热隐藏（`HideForClose` + WebView2 `TrySuspend`），隐藏 60s 后自动释放 WebView2（省 ~220 MB RAM）
- 支持原生 8 边拖框缩放并持久化边界、子页标题栏拖拽与双击最大化、`WM_NCCALCSIZE` 最大化裁剪
- 最小化不从 Dock 运行区消失；点击运行/固定区支持前台最小化与无损还原（保留当前设置子页不跳首页）；右键支持关窗

### 7. GitHub Releases 在线更新系统
- 设置页手动检查更新，直连 `YiRune/HaloDesk` 最新 Release，解析原生 `digest: "sha256:..."`
- 支持受限白名单 HTTPS 302 跳转、流式 SHA-256 校验与静默覆盖升级，100% 保留用户配置

### 8. 名龙星球 MX302 Pro 无线鼠标电量适配
- 新增 Nordic nRF54L `FF00:0002` `0x06` 报告解码（`VID=A8A4 PID=1002`），有线 `PID=1001` 与 2.4G 接收器自动合并为同一设备

---

## 🐛 核心修复与独立盲审收口

### Dock 唤出、层级与游戏兼容
- 修复 `fully-hidden` 模式下残留 `rcWork` 导致最大化窗口底边唤不出 Dock（新增物理底边判定与 `6px` 回弹容差，兼容高回报率鼠标微抖）
- 统一全屏拦截与自动隐藏遮挡为仅参考最前窗口，修复游戏 `Alt+Tab` 切出小窗无法唤出 Dock
- 修复全屏游戏切回桌面开托盘/右键菜单导致 Dock 与组件消失
- 修复智能隐藏置顶卡死、收回动画竞态、右键/托盘浮层误触发自动隐藏
- 修复 Dock 窗口预览层级被遮挡（新增 `SyncPreviewZOrder()`，并支持右上角 `×` 直关且悬停保持图标放大）
- 修复右键开始按钮弹到原生任务栏（改为自绘锚定菜单）及菜单打开期间放大效果回落问题
- 修复游戏/智能隐藏态最小化窗口未缩回 Dock（同步重编 32/64 位最小化钩子，增加 DX/Vulkan 全黑帧回退）

### 任务栏、托盘与通知
- 将降权 `LumeTaskbarCore.exe` 状态文件迁至 `%LocalAppData%\HaloDesk\taskbar-status\`，关闭任务栏透明从 `42s` 超时降至 **`1.23s`**
- 修复多屏、锁屏解锁、Explorer 重启后任务栏露头及 `ABS_AUTOHIDE` 状态迁移 Bug，统一以 Windows 原生 `ABM_GETSTATE / ABM_SETSTATE` 为唯一事实源
- 补齐灵动岛忽略/删历史或点 `^` 后托盘红点精准清除联动

### 无线外设、前端安全与独立盲审（P0 / P1）
- 修复 MX302 Pro 被动推送单次漏包导致误显休眠暗沉（改为连续缺失 ≥2 次且 ≥180s 才置暗）
- 修复双主题 13 类严重对比度缺陷、搜索结果页 DOM XSS 漏洞（`state.query` 转义）、`titlebar.js` 关闭定时器竞态与 `ForceWindowForeground` 挂死风险
- **[P0]** 修复旧托盘 `IsPromoted` 恢复逻辑写死 `0` 误隐藏用户常驻图标
- **[P1]** 补齐 `SilentOverflowCloak` 3 项边界与崩溃兜底（不误关已手动打开的 `^`、完整还原分层属性与标记、`RestoreTaskbarsOnCrash` 兜底恢复）
- **[P1]** 修复 `AutoHide` 临时唤醒退出误覆写 Windows 自动隐藏开关
- **[P1]** 修复任务栏终端错误被环境事件绕过退避、补齐 `ShutdownNativeControls()` 退出取消
- **[P1]** 修复 QQ 通知通道 `"denied"` 中间态撕裂竞态（`lume-island-notification-receiver-test` 连续 5/5 稳定通过）
- **[P1]** 收紧状态目录 reparse point 检查、`ExitGuard` 句柄继承与 SHA-256 摘要匹配

---

## ⚡ 性能与内存优化
- **零拷贝渲染**：`NativeWidgetWindow` 改用 `LockTarget` + `FinishTo` + `PresentLocked` 路径
- **按需释放**：Launchpad 隐藏释放重型缓冲区；WebView2 隐藏 60s 自动释放（省 ~220 MB RAM）；新增空闲工作集裁剪 `TrimProcessWorkingSet()`
- **单 MTA 线程收敛遥测与音频**：所有 Dock 遥测/音频读写收敛至 `TelemetryWorker`，彻底消除中键静音 WASAPI 死锁
- **消除空转**：未读红点脉动 `2.4s` 后静置（告别 180Hz 空转烧 CPU），无线设备轮询智能退避

---

## ✅ 验证结果
- Release 编译 `/W4 /WX` 零警告零错误
- **13/13** 核心 C++ 回归测试全部通过（含 `lume-application-settings-update-test`、`lume-weather-provider-test`、`lume-window-layer-policy-test`、`lume-ui-integrity-test` 等）
- 前端单测与 108 场景无头 WCAG 2.1 AA 对比度巡检全绿

---

> 完整历史变更见 [CHANGELOG.md](CHANGELOG.md) · 开源许可 AGPL-3.0 见 [LICENSE](LICENSE) · 第三方致谢见 [THIRD-PARTY.md](THIRD-PARTY.md)
