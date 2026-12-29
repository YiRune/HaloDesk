# HaloDesk 本地测试版

更新于 2026-12-28。当前集成工作区为 `halodesk-recovery`，共享版本库位于 `D:\lume_se\build-artifacts\test-versions`。已归档 t16 至 t19。11:46 实机部署 t19，直接回退点为 t18。旧交接中的 t01 至 t15 是事后补记的历史编号，单个程序不足以保证完整恢复。

## 交付测试版

从本工作区根目录使用 PowerShell 7。先在同一提交上完成测试并保存日志，把已验证内容和未验证内容分别写入更新日志。保存操作要求源码已提交、工作树干净，自动取下一个编号，用独立目录重新构建，避免污染日常和正式版构建。编号写入主程序的 ProductVersion 和 FileVersion 字符串。正式版更新渠道和常规构建保留项目版本。

```powershell
$tool = '.\native-rebuild\tools\test-version.ps1'
& $tool -Action list
& $tool -Action save -Note $changes -Verified $testEvidence -Pending $manualChecks
```

其中三个变量均需提供本轮实际内容。归档按版本号独立保存，包含 CHANGELOG.md、SOURCE.zip、version.json、version.sha256 和 payload。只在全部校验通过后公布目录。SOURCE.zip 是提交快照，工作区外的依赖缓存和用户设置不在其中。禁止重用旧编号或手动覆盖归档。

仅在 `save` 时，主控可用 `-CompleteVerification` 传入本地 PowerShell 脚本块。独立构建后它接收版本号和源码提交，核对同一份源码的并行测试记录，成功时返回一条非空的验证报告。失败、超时或无法匹配提交时应抛出异常，停止归档。保留初次失败与复测结果。

## 验证与恢复

以下以已归档的 t18 为例。验证、导出、演练和不带 `-Apply` 的预检均不写入安装目录。导出会创建一个全新的临时副本。演练在副本上检查损坏和缺件是否被拒绝，并核验复原结果。

```powershell
$tool = '.\native-rebuild\tools\test-version.ps1'
$id = 'v2.3.0-t18'
& $tool -Action verify -Version $id
& .\native-rebuild\tests\scripts\test-version-archive.ps1 -Version $id
& $tool -Action restore -Version $id
```

只有用户决定切换版本后，才在管理员 PowerShell 7 中执行以下命令。需有现存 HaloDesk 安装及原启动任务。

请从最新的 `halodesk-recovery` 工具目录执行，t17 和 t18 归档中的旧脚本早于 12 月 28 日的退出修复。新版预检显示已识别的 HaloDesk 进程和托盘线程。正式替换前脚本确认原进程已正常退出并等待辅助组件释放。若找不到托盘线程或退出超时，先从 HaloDesk 自身托盘菜单正常退出，再重试。勿强行结束进程。退出回归可使用 `native-rebuild/tests/scripts/test-runtime-shutdown.ps1`，需要先构建 `lume-installer-shutdown-test`。

```powershell
pwsh -NoProfile -File '.\native-rebuild\tools\test-version.ps1' -Action restore -Version v2.3.0-t18 -Apply
```

恢复前比对程序、图标宿主、材质、WebView2、Assets、任务栏运行时与双份 UI。保持本机 JSON 配置、Data 和 Diagnostics 不变。若目标布局与预期不符或受保护的 UI JSON 不兼容，操作会停止。变化文件先备份到本工作区 `build-artifacts/red`，按正常退出流程替换，检验安装与启动，失败时尝试恢复原件。恢复演练不代表真实桌面上的体验已通过。

## 历史入口

- t19 主程序与文件版本均为 `v2.3.0-t19`，提交 `f0acdbf`，主程序 SHA-256 前缀为 `8875AD84B554`。安装复检为 0 处差异。上面的命令当前对应回退到 t18。两版已进行临时目录双向演练。见 [交接记录](HANDOFF.md) 中的 t19 实机结果。

- t18 主程序与文件版本均为 `v2.3.0-t18`，提交 `5d6154f`，主程序 SHA-256 前缀为 `D730A8BE049A`。回退时将上面示例中的目标改为 `v2.3.0-t17`。两个版本已进行独立目录双向演练。t17 使用原有的合并开关，忽略 t18 另存的托盘选项。

- t17 主程序版本和文件版本均为 `v2.3.0-t17`，提交 `4218b7f`，主程序 SHA-256 前缀为 `1C9CB281C9EB`。使用上面的命令时按目的选择 t17 或 t16，切换前先去掉 `-Apply` 运行预检。更新日志保存在每个版本目录内的 `CHANGELOG.md`。

- 27 日正式版为 `56a3768`，t16 的源码交接点为 `f224e0e`。原版程序 SHA-256 前缀为 `FEBC7826BBFF`。t16 的编号是事后补记，程序属性仍为 2.3.0。
- 复盘在 `D:\lume_se\build-artifacts\orca-history\2026-12-27.md`。同级 `20261228` 目录保留对话正文、旧分支差异、八组历史索引差异和旧主程序。旧分支和原会话保持可追溯，历史包内的二进制仅用于比对。
- 对照上述八组索引，Win 键状态机在 t04 与 t05 间改变，托盘宿主在 t05、t09 和 t16 出现不同实现。Dock 的 frame_clock.h 和任务栏 taskbar_visibility.cpp 一直相同。仍需检查调用方、运行条件及实际表现。
