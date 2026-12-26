# HaloDesk 反重力接手说明

交接日期为 2026-12-27。**直接用反重力打开 `D:\lume_se-antigravity`**，该目录在 Orca 工作区之外。先读根目录的 [AGENTS.md](../AGENTS.md)，再读本文和 [原开发记录](HANDOFF.md)。在新目录的 PowerShell 7 中运行命令。

## 先核对版本

```powershell
Set-Location -LiteralPath 'D:\lume_se-antigravity'
git status --short --branch
git log -4 --oneline
git worktree list
git merge-base --is-ancestor 0df6377 HEAD
Get-FileHash '.\build-artifacts\native-rebuild\release\HaloDesk.exe','D:\Program Files\HaloDesk\HaloDesk.exe' | Format-List Path,Hash
```

| 位置 | 交接时状态 |
| --- | --- |
| 新工作区 | `D:\lume_se-antigravity`，本地分支 `YiRune/antigravity-next`，以后在这里继续开发 |
| 原 Orca 工作区 | `C:\Users\DARLINGYI\orca\workspaces\lume_se\scylla`，分支 `YiRune/feature-next`，交接时与新目录相同 |
| 主仓库 | `D:\lume_se` 保存共享 Git 元数据，保留此目录。本地 `main` 停在 `c9c4888`，其旧部署脚本指向旧产物 |
| 已发布 | GitHub YiRune/HaloDesk 的 v2.2.0 和 `origin/main` 均为 `6ac4919`。已含 Smooth 署名、发布文案和更新引导。用户已完成在线更新 |
| 已安装 | `4eff5af`，SHA-256 前 12 位为 `6BCEEA7A1004`，首次补注册仍有漏项 |
| 最新本地修复 | `0df6377`，SHA-256 前 12 位为 `C72F7A1A3B89`，已编译。后续交接提交仅改文档和检查脚本。未部署、未推送、未打包 |

用户可能已经手动部署过，接手时以文件哈希为准。仅看 2.2.0 版本号分不出这几版。若工作区和本机已是新版本，等待用户手测结果，避免重复部署或全量测试。

## 当前问题与待验收项

用户要求从共用机制解决漏图标，避免任何按应用名称、路径、硬件型号的特判。两张实机截图中，Windows 有 13 个图标，Smooth 有 11 个，少了 NVIDIA 和火绒。这两个名称只用于描述复现。实机数量会随进程变化，不要写死 13。

- 首次修复在 `platform/windows/control_center/rust/tray_host.rs` 与 `tray_recovery.rs`。接收窗口与 Explorer 都叫 `Shell_TrayWnd`。接管后请求应用重新注册，按实时窗口和数字 ID 核对遗漏项。有的应用不响应重发，单靠此路径不能保证完整。
- 最新修复在 `native-rebuild/platform/windows/control_center/`。看 `tray_explorer.cpp`、`tray_catalog.cpp`、`quick_panel.cpp`。用 `FindExplorerTaskbar()` 校验 Explorer，后台读取溢出区和主任务栏的 `Windows.UI.Composition.DesktopWindowContentBridge`。隐藏的顶层窗口可返回零项，子窗口仍有 `NotifyItemIcon`。复用早期版本的 UIA 和 WIC 代码。
- 按稳定键、完整标签、首行依次一对一合并。优先用 Smooth 原始注册和回调，按实际 UIA 节点补缺。禁止用注册表历史条目创建按钮。仅在能确认图像时使用 `IconSnapshot`，否则沿用 Smooth 的首字占位。面板打开期间每 2.5 秒复核，关闭后停止这个定时器。补充项在调用前重查 Explorer 进程、所属窗口及 UIA 运行时标识。
- 只读检查识别到 13 个实时节点，6 项可匹配注册表 PNG，其中包括截图第 11、12 项。模拟任意两条注册丢失共 78 种组合，均合并到 13 项。隔离桌面的 `lume-dock-tray_host-test` 通过。模拟结果不能代替新版本的实机验收。
- **等用户手测**。同一时刻比较原生与后台应用的数量、图形和重复项。检查提示、左键、右键、拖动顺序、应用退出后消失、重新启动和原生模式来回切换。补充项走 UIA 默认动作和上下文菜单，无法提供原始中键回调。若 Explorer 未公开按钮或 UIA 操作不受支持，仍可能缺项或操作失败。Windows 10、混合 DPI 多屏和刚登录时从未展开过的托盘尚未验证。不要自动点击用户桌面。
- 若仍缺项，先运行下面的只读命令，区别 Windows 未提供节点、节点合并错误和有按钮但图像缺失。避免修改用户托盘提升设置、模拟输入、重启 Explorer 或持续广播 `TaskbarCreated`。

## 最短操作路径

新工作区已备好运行文件、本机构建依赖和检查程序。CMake 缓存与目录绑定，首次重新编译会在新目录配置。不要从其他工作区复制 CMakeCache、Ninja 状态或对象文件。

```powershell
# 只做隔离验证，附带读取当前 Explorer 的图标数量和图像槽位
pwsh -NoProfile -File .\native-rebuild\tools\test-tray-inventory.ps1 -InspectExplorer

# 代码修改后才需要重新编译
pwsh -NoProfile -File .\native-rebuild\tools\test-tray-inventory.ps1 -Build
```

编译前切换代码页 65001。修改头文件后按 AGENTS.md 清理正式与测试两个目录受影响的对象，或用干净构建。UI 修改后必须重建 LumeShell。详见 [BUILDING.md](../BUILDING.md)。不并发写同一构建目录。

用户自行部署时，在管理员 PowerShell 7 执行下列命令。无参数只比对，`-Apply` 会先备份差异文件，再停启本机程序。请使用新工作区的脚本。

```powershell
pwsh -NoProfile -File 'D:\lume_se-antigravity\build-artifacts\deploy-v104.ps1' -Apply
pwsh -NoProfile -File 'D:\lume_se-antigravity\build-artifacts\deploy-v104.ps1' -Verify
```

## 交接与用户约定

- 中文简短沟通，逐项报告剩余数。额度有限，重复工作写脚本，默认最小范围静默验证，用户愿意手测。不得绕过 UAC，保护安装目录的 JSON、Data 和 Diagnostics。未经新的明确要求不要发版、推送或制作安装包。纯修复保留 `WHATS_NEW_VERSION`。
- 开始按钮原位，面板对齐图标。开始设置指向 Windows，固定项只从 Windows 读取。保持深色二级菜单和现有动画，不加灵动岛问候、剪贴板、播放器切换或进度拖动。保留原生托盘与控制中心联动切换。其他需求与历史验证见 HANDOFF.md。
- 原分支已整合，不要再把旧协作分支整段合入。若 Orca 清理了原来的 scylla 目录，直接使用新工作区。另有 `D:\lume_se\build-artifacts\antigravity-handoff\HaloDesk-after-v2.2.0.bundle`，只含正式版之后的本地增量。仅在工作区丢失且需要恢复时，在包含 v2.2.0 的仓库执行下列命令，恢复到单独分支并保留已有改动。

```powershell
$bundle = 'D:\lume_se\build-artifacts\antigravity-handoff\HaloDesk-after-v2.2.0.bundle'
git bundle verify $bundle
git fetch $bundle refs/heads/YiRune/feature-next:refs/heads/restore/halodesk-tray
```
