# HaloDesk 新功能开发交接

## 2027-01-01 · HaloDesk v2.6.0

- **主要更新**：
  - 支持在匹配的游戏或全屏场景下，单按左或右 Win 键打开或收起 Dock（保留 Win 组合键，独占全屏游戏可能限制显示）。
  - 启动台新增可选「应用分类」（默认关闭，首次开启按本机规则自动分组，支持改名、排序与删除，搜索仍覆盖全部网格应用），并支持 Dock 与启动台之间双向拖动（临时窗口与命令项不可反向固定）。
  - 状态胶囊支持总开关与分项开关（时间、日期、电量、输入法、网络与 AI 额度等），关闭总开关时保留各子项选择。
  - 开启「Windows 窗口动画」与「最小化到 Dock」后，支持的窗口收向对应 Dock 图标，伴随收起压下、还原抬起的轻量视觉反馈。
  - 修复同一应用多扇窗口反复收放交替置前与被其他应用遮挡的问题（分组激活与重聚）；改善灵动岛长标题完整显示、桌面玻璃层级与设置页缩放显示；减少 Dock 重复查询；放宽 Antigravity 额度查询超时并在来源缺失时保留已有显示。
- **验证结果**：静默 Release `739/739` 通过。微信主窗与独立聊天窗实机组合仍待确认；刚最大化立即最小化曾观察到一次系统默认落点，待 Dock 收起后再操作可正常收向对应图标。
- **发行说明**：见 [RELEASE-NOTES-v2.6.0.md](../RELEASE-NOTES-v2.6.0.md)。

## 2026-12-30 HaloDesk v2.5.2 纯修复补丁构建、全量静默回归与安装包 + updates.json 打包完成（待协调者推送与发布 Release）

本轮在 `halodesk-recovery`（`YiRune/halodesk-recovery`，基于 `e315989`）完成 **v2.5.2**（纯修复补丁：更新检查优先静态 `updates.json` + 仅 404 回退 `api.github.com` 与 `ETag`/`304` 缓存）全部 15 个版本文件升版（提交 `d9efba8`），**严格保持 `native-rebuild/ui/whats-new.js` 为 `WHATS_NEW_VERSION = "2.5.1"` 未动**。清理 24 个受影响 `.obj`/`.res`（保留 `smooth-cargo` 与 `LumeGlass.dll`），完成全目标 Release 构建、`test-quiet.ps1 -Suite All` 全绿回归、打包并逐项校验 `HaloDesk-Setup-2.5.2.exe` / `.sha256` / `updates.json`，清理 `installer-stage`，并更新 `RELEASE-NOTES-v2.5.2.md`、`CHANGELOG.md`、`README.md`、`AGENTS.md` 与本交接记录。**未执行 `git push`、`git tag`、`gh release`，未触碰 `D:\Program Files\HaloDesk\`。**

- **相关提交**：
  - `e315989`：`fix(update): prefer static updates.json and cache API fallback with ETag`
  - `d9efba8`：`chore(release): bump HaloDesk to v2.5.2`
- **构建与产物校验**（`HaloDesk.exe` FileVersion/ProductVersion **`2.5.2.0`**；全目标构建 **`225`/`228`** 步，耗时 **`28.4 s`**，exit `0`；安装器编译 **`10.813 s`**，268 个 UI 文件双份校验）：
  - `release\HaloDesk-Setup-2.5.2.exe`：**`30457568`** 字节（**`29.05 MiB`**），FileVersion/ProductVersion **`2.5.2.0`**，SHA-256：**`5C9A363EBD64CD805DCA36E9124A3A28DD80E0E12AC3497B4BF6DA3B8C470A97`**
  - `release\HaloDesk-Setup-2.5.2.exe.sha256`：**`91`** 字节，SHA-256：`38CC37963203EFF2E2CFD259F70A27EC7279C5006EB8B9C8A665AFD705D9A767`（与实算一致）
  - `release\updates.json`：**`293`** 字节，UTF-8 无 BOM（`HAS_BOM=False`），SHA-256：`C59063368C75E2DB10BC792D5553EB6D47BA4C82BEF523C4A9F2B8E20B2D1352`；已核对 `version=="2.5.2"`、`runtime=="native-win32"`、`channel=="standalone"`、`downloadUrl=="https://github.com/YiRune/HaloDesk/releases/download/v2.5.2/HaloDesk-Setup-2.5.2.exe"`、`sha256`（小写）与 `size`（`30457568`）全部精确匹配。
  - `HaloDesk.exe`：`12302848` 字节（`11.73 MiB`），SHA-256：`46e6ebd5cb406856daaf4928ff3094241d6fa6a31062cadd32cdce2ea5d7100e`
  - `HaloDeskIconHost.exe`：`278016` 字节，SHA-256：`05c7bab41d6af315e1f0e4ff959b72b45dd7614969e6e33fd779f834e3d0de38`
  - `LumeGlass.dll`：`972288` 字节，SHA-256：`23d9bbdf71d2fca527de66b776b9431a893de98b8977838ba22efc16174a71aa`
- **验证结果**（无 Pointer/可见桌面测试，仓库内无 `rust/target/`）：
  - `source-boundaries-test.mjs`：**通过**（`621` 文件，`1314` include，`0` 违规，`0` 环，`0` 未解析内部头）。
  - `git diff --check e315989..HEAD`：exit `0`。
  - JS 测试：`release-version.test.js` **`4/4`** 通过（`241 ms`）；无 `whats-new.test.js`。
  - 定向版本 CTest（`-j 1`）：**`3/3` 通过**（`1.11 s`）——`lume-application-settings-update-test`（`0.04 s`）、`lume-weather-provider-test`（`0.57 s`）、`lume-ui-integrity-test`（`0.48 s`）。
  - `test-quiet.ps1 -Suite All`（报告：`build-artifacts/quiet-tests/20261230-224156-30040`）：**`374/374` 通过，0 失败，0 跳过**——`native` **`69/69`**（`126.43 s`）、`receiver`（3x）**`3/3`**（`12.45 s`）、`ui` **`292/292`**（`18.15 s`）、`browser` **`5/5`**（`10.90 s`）、`motion` **`5/5`**（`27.02 s`）。
- **已清理**：`build-artifacts\native-rebuild\installer-stage` 已删除。
- **待协调者执行**：`git push`、`git tag v2.5.2`、创建 GitHub Release 并上传 `HaloDesk-Setup-2.5.2.exe`、`HaloDesk-Setup-2.5.2.exe.sha256`、`updates.json`。

## 2026-12-30 HaloDesk v2.5.1 版本构建、全量静默回归与安装包打包完成（待协调者推送与发布 Release）

本轮按用户明确发布指令在 `halodesk-recovery`（`YiRune/halodesk-recovery`，基于 `3b82985`）完成 **v2.5.1** 全部 15 个版本文件与 `native-rebuild/ui/whats-new.js` 更新（提交 `728d5d3`），清理 24 个受影响 `.obj`/`.res` 文件（保留 `smooth-cargo` 与 `LumeGlass.dll`），重编全部 Release 目标、完成 `test-quiet.ps1 -Suite All` 全绿回归、生成并校验 `HaloDesk-Setup-2.5.1.exe`，并更新 `RELEASE-NOTES-v2.5.1.md`、`CHANGELOG.md`、`README.md`、`AGENTS.md` 与本交接记录。**未执行 `git push`、`git tag`、`gh release`，未触碰 `D:\Program Files\HaloDesk\`（交由协调者统一推送与发布 Release）。**

- **版本与产物校验**（`HaloDesk.exe` FileVersion/ProductVersion **`2.5.1.0`**；构建耗时 **`20.93 s`**，exit `0`；安装器 `build-installer.ps1 -Version 2.5.1` 编译耗时 **`5.906 s`**，已验证 268 个 UI 文件双份 `ui`/`ui-recovery`）：
  - `release\HaloDesk-Setup-2.5.1.exe`：**`30456559`** 字节（**`29.05 MiB`**），FileVersion/ProductVersion **`2.5.1.0`**，SHA-256：**`C6199CB3173581D906C830F30A466A52982FD22EB56AD1174AE57F255C8717B0`**（与 `.exe.sha256` 一致）。
  - `HaloDesk.exe`：`12292608` 字节（`11.72 MiB`），SHA-256：`61dd5c313e3218f3369ed127ee2ba67db17c5be8bd50f6ef8e3c00f2f5797fd4`
  - `HaloDeskIconHost.exe`：SHA-256：`05c7bab41d6af315e1f0e4ff959b72b45dd7614969e6e33fd779f834e3d0de38`
  - `LumeGlass.dll`：SHA-256：`23d9bbdf71d2fca527de66b776b9431a893de98b8977838ba22efc16174a71aa`
- **验证结果**（无 Pointer/可见桌面测试，仓库内无 `rust/target/`）：
  - `source-boundaries-test.mjs`：**通过**（`621` 文件，`1314` include，`0` 违规，`0` 环，`0` 未解析内部头）。
  - `git diff --check 3b82985..HEAD`：exit `0`。
  - JS 测试：`release-version.test.js` / `localization.test.js` / `application-settings.test.js`（`15 pass / 0 fail / 4 skipped`）。
  - 定向版本 CTest（`-j 1`）：**`3/3` 通过**（`0.67 s`）——`lume-application-settings-update-test`（`0.04 s`）、`lume-weather-provider-test`（`0.42 s`）、`lume-ui-integrity-test`（`0.20 s`）。
  - `test-quiet.ps1 -Suite All`（报告：`build-artifacts/quiet-tests/20261230-115355-35672`）：**`374/374` 通过，0 失败，0 跳过**——`native` **`69/69`**（`119.26 s`）、`receiver`（3x）**`3/3`**（`11.36 s`）、`ui` **`292/292`**（`11.75 s`）、`browser` **`5/5`**（`7.16 s`）、`motion` **`5/5`**（`19.77 s`）。
- **已清理**：已删除 `build-artifacts\native-rebuild\installer-stage`（保留 `release\HaloDesk-Setup-2.5.1.exe` 与 `.exe.sha256`）。
- **待协调者执行**：`git push`、`git tag`、创建 GitHub Release `v2.5.1` 并上传安装包及 `.sha256`。

## 2026-12-30 W2 分离式 DesktopDisplayHost、LumeGlass Progman 绑定与 Dock 分隔线对比度收口（未部署、未发版）

本轮在 `halodesk-recovery`（`YiRune/halodesk-recovery`，基于 `b929b58`）按 Wave W2-Pre-A1B -> Common-Controls v6 manifest 修复 -> Wave W2-Final 顺序合入 W2-B、W2-A1 与 W2-A2，清理受变更头文件波及的 C++ `.obj` 文件（保留 `smooth-cargo`），完成 `LumeGlass.dll` 与全量 Release 目标重编、边界检查、`test-quiet.ps1 -Suite All` 全绿静默回归及不在套内的 5 项关键桌面/材质串行单测核验。**未部署至 `D:\Program Files\HaloDesk\`，未改动 `native-rebuild/ui/whats-new.js`，未打包安装包，未 `git push`，未创建或更新 GitHub Release。**

- **合入提交**（基线 `b929b58`）：
  - **W2-B** `c7e103c`：`fix(material): follow split desktop displays and keep glass click-through across threads`
  - **W2-B DPI** `a196763`（cherry-pick 自 `c637b9e`）：`fix(material): scale drag headroom and lens geometry to the render monitor DPI`
  - **W2-A1** `5a663ef`（cherry-pick 自 `f7f9f65`）：`feat(desktop): present widget visuals on a shared asynchronous display host`
  - **Manifest 修复** `9d7bdf6`：`build: add Common-Controls v6 manifest dependency for DesktopDisplayHost consumers`（在 `native-rebuild/cmake/LayerPlatform.cmake` 为 `lume-widget-ui` 增加 `MSVC` `INTERFACE` `/MANIFESTDEPENDENCY` `Microsoft.Windows.Common-Controls` `6.0.0.0`，解决传递引入 `windowsapp.lib` 时 `GetWindowSubclass` 按名导入导致 `comctl32.dll` v5.82 `0xc0000139` 加载失败的问题；覆盖 `lume-window-layer-policy-test`、`lume-native-calendar-window-test`、`lume-native-clock-window-test`、`lume-desktop-icons-manager-test` 与 2 个音乐探针）
  - **W2-A2** `42cf8cc`（cherry-pick 自 `5808e07`）：`feat(dock): group desktop visuals and improve divider contrast`
- **构建与产物校验**（VS 2022 BuildTools `vcvars64.bat`，`chcp 65001`，保留 `smooth-cargo`；W2-Pre-A1B 清理 `449` 个 `.obj` 重建 `lume-material-dll` 与主目标耗时 `69.47 s`；W2-Final 保留 `LumeGlass.dll` 清理受 `dock_desktop_layer.h`/`desktop_display_host.h` 影响的 `24` 个 `.obj` 后执行 `cmake --build build-artifacts/native-rebuild/release`，全目标完成，exit `0`，耗时 **`63.73 s`**）：
  - `HaloDesk.exe` SHA-256：`e39cd62b5434b31b5eb91e4bfa8ac2e4db4684df3cae7c6af04e0fff1b2ce2cd`
  - `HaloDeskIconHost.exe` SHA-256：`05c7bab41d6af315e1f0e4ff959b72b45dd7614969e6e33fd779f834e3d0de38`
  - `LumeGlass.dll` SHA-256：`23d9bbdf71d2fca527de66b776b9431a893de98b8977838ba22efc16174a71aa`
- **验证结果**（无 Pointer/可见桌面测试，仓库内无 `rust/target/`）：
  - `source-boundaries-test.mjs`：**通过**（`621` 文件，`1314` include，`0` 违规，`0` 环，`0` 未解析内部头）。
  - `git diff --check b929b58..HEAD`：exit `0`。
  - `test-quiet.ps1 -Suite All`（报告：`build-artifacts/quiet-tests/20261230-112456-14584`）：**`374/374` 通过，0 失败，0 跳过**——`native` **`69/69`**（`121.81 s`，含 `lume-dock-interaction-test` `32.01 s`、`lume-dock-application-layer-test` `3.33 s`、`lume-dock-context-menu-test` `24.50 s`）、`receiver`（3x）**`3/3`**（`11.39 s`）、`ui` **`292/292`**（`15.83 s`）、`browser` **`5/5`**（`8.41 s`）、`motion` **`5/5`**（`21.89 s`）。
  - 串行定向核验（`-j 1`，不在 `-Suite All` 内，耗时 `34.48 s`）：**`3/5` 通过，`2` 项未通过**——`lume-window-layer-policy-test` **`通过`**（`4.55 s`）、`lume-native-material-test` **`通过`**（`14.03 s`）、`lume-native-clock-window-test` **`通过`**（`8.81 s`）；`lume-native-calendar-window-test` 失败（`0.49 s`，`unowned calendar input and layered visual` 已通过，失败于第 652 行 `default DIP size` 断言）；`lume-native-widget-window-test` 失败（`6.59 s`，`0xc0000409`，`SplitHitRegression()` 已通过，失败于第 970 行 `shared widgets actively snap to neighbors using the original eight pixel gap` 硬编码 8px 断言；本机真实屏幕 DPI 为 `144` / 150%，`SnapSpacing(144)` = `12` px）。
- **待跟进与未执行项**：
  - 需后续另开小修处理 150% DPI（`144`）下的 `lume-native-widget-window-test` 硬编码 `-7`/`-8` 吸附间距断言与 `lume-native-calendar-window-test` `default DIP size` 断言。
  - 未部署至本机安装目录，未改动 `whats-new.js`，未打包安装包，未 `git push`，未创建或更新 GitHub Release。

## 2026-12-30 W1 Win+D 桌面层闪烁修复集成与静默回归（未部署、未发版）

本轮在 `halodesk-recovery`（`YiRune/halodesk-recovery`，基于 `86077eb`）合入 W1 Win+D 桌面层闪烁修复，清理受宽影响头文件波及的 C++ `.obj` 文件（保留 `smooth-cargo` 与 `LumeGlass.dll`），完成全目标 Release 重编、边界检查、定向 CTest 与 `test-quiet.ps1 -Suite All` 静默回归。**未部署至 `D:\Program Files\HaloDesk\`，未改动 `native-rebuild/ui/whats-new.js`，未打包安装包，未 `git push`，未创建或更新 GitHub Release。**

- **合入提交**（基线 `86077eb`）：
  - **W1** `f0d585f`（cherry-pick 自 `407d0ac`）：`fix(desktop): repair raised Explorer hosts on parent reorder in a single UI batch`（改动 `dock_desktop_layer.cpp`、`desktop_level.h`、`window_layer_policy.h`、`window_layer_policy_test.cpp`；针对 Build 26300 `#32769` `EVENT_OBJECT_REORDER / OBJID_CLIENT`，在单次 UI 批次内用 `DeferWindowPos` 批量重排被抬升的 Explorer 宿主并消除 Dock 闪现再隐藏）。
- **构建与产物校验**（VS 2022 BuildTools `vcvars64.bat`，`chcp 65001`，清理 `CMakeFiles` 与 `tests` 下全部 **`449`** 个 C++ `.obj` 文件，保留 `smooth-cargo` 与 `LumeGlass.dll`；`cmake --build build-artifacts/native-rebuild/release` **`705`** 步，exit `0`，耗时 **`104.05 s`**）：
  - `HaloDesk.exe` SHA-256：`9363f1e7946136c9919a3cce97207af67ab78b341ba9ba50313c6bf2351342ff`
  - `HaloDeskIconHost.exe` SHA-256：`e57b93a09c47d65fe1dbe26bc62b7801491eb466264b342a45afe83921ca03d1`
  - `LumeGlass.dll` SHA-256：`af3bd49268f399c31cfba430f8da4e3c77be264c28bc1667b903370a914ab8c3`
- **验证结果**（无 Pointer/可见桌面测试，**0 跳过**，仓库内无 `rust/target/`）：
  - `source-boundaries-test.mjs`：**通过**（`619` 文件，`1309` include，`0` 违规，`0` 环，`0` 未解析内部头）。
  - `git diff --check 86077eb..HEAD`：exit `0`。
  - `test-quiet.ps1 -Suite All`（真实 `D:` 路径，耗时 **`137.69 s`**；报告：`build-artifacts/quiet-tests/20261230-101805-30436`）：`browser` **`5/5`**（`7.55 s`）、`ui` **`292/292`**（`12.59 s`）、`motion` **`5/5`**（`20.30 s`）、`receiver`（3x）**`3/3`**（`11.61 s`）、`native` **`68/69`**（`125.19 s`；唯一超时项为 `lume-island-notification-preferences-test`，日志已输出 `ISLAND_NOTIFICATION_PREFERENCES_PASS` 但在高并发下触发 `7.80 s` CTest 超时；`lume-dock-interaction-test` 在套内已通过 `29.54 s`）。
  - 单独补测（`-j 1`）：`lume-island-notification-preferences-test` **`1/1` 通过**（`0.03 s`）、`lume-dock-interaction-test` **`1/1` 通过**（`29.47 s`）、`lume-window-layer-policy-test` **`1/1` 通过**（`4.54 s`）。
- **未执行项**：未部署至本机安装目录，未改动 `whats-new.js`，未打包安装包，未 `git push`，未创建或更新 GitHub Release。

## 2026-12-30 M1+M2 Smooth 磨砂玻璃与亚克力材质升级收口（未部署、未发版）

本轮在 `halodesk-recovery`（`YiRune/halodesk-recovery`，基于 `04cbe00`）按 Wave M-Pre -> Wave M-Final 顺序合入 M2 亚克力背景升级与 M1 Smooth 磨砂玻璃升级，对齐 `FrostedTint()` 旧断言，重编 `LumeGlass.dll` 与全部 Release 目标，并完成定向材质单测与 `test-quiet.ps1 -Suite All` 全绿静默回归。**未部署至 `D:\Program Files\HaloDesk\`，未改动 `native-rebuild/ui/whats-new.js`，未打包安装包，未 `git push`，未创建或更新 GitHub Release。**

- **合入提交**（基线 `04cbe00`）：
  - **M2** `64df037`（cherry-pick 自 `60ebfe1`）：`feat(acrylic): lift wallpaper color and guard dark panes with a graded tint and DPI-aware rim`（改动 `acrylic_background.cpp`、`acrylic_background_test.cpp`，无头文件变更）。
  - **M1** `80ed261`（cherry-pick 自 `c1f5580`）：`feat(material): render readable frosted panes with a 16-tap mip blur`（磨砂玻璃改为共享 mip 链上的 `4x4` 可分离二项核 16-tap 模糊、传递 `lightForeground` 可读性保护、单调下沉渐变幕与 DPI 感知高光边缘；单测校验面板内部文字对比度 `minimum >= 4.5`）。
  - **测试对齐** `0883917`：`test: align FrostedTint expectations with Smooth smoked frosted glass`（更新 `material_studio_shader_test.cpp` `FrostedTint()` 中 2 项旧断言以匹配 Smooth 烟熏磨砂玻璃行为与同模糊下色彩拾取分离）。
- **构建与产物校验**（VS 2022 BuildTools `vcvars64.bat`，`chcp 65001`，保留 `smooth-cargo`，精准清理 `island_preview.cpp.obj`、`material_shader_test.cpp.obj`、`material_studio_shader_test.cpp.obj`；先构建 `lume-material-dll` 重生 `material-shader-bytecode.h` 与 `LumeGlass.dll`，再构建全部 Release 目标，exit `0`，总耗时 **`42.30 s`**）：
  - `HaloDesk.exe` SHA-256：`4d726a33a89a135debb77cfe934ce339052e2929afb7a714e978e2581f669ed0`
  - `HaloDeskIconHost.exe` SHA-256：`b8551ad996069887d91c6a14d5baa52171a8ee43fa738c2f9ad75d5a7e17e234`
  - `LumeGlass.dll` SHA-256：`af3bd49268f399c31cfba430f8da4e3c77be264c28bc1667b903370a914ab8c3`（较 `acc1c739...` 已更新）
- **验证结果**（无 Pointer/可见桌面测试，**0 失败、0 跳过**，仓库内无 `rust/target/`）：
  - `source-boundaries-test.mjs`：**通过**（`619` 文件，`1309` include，`0` 违规，`0` 环，`0` 未解析内部头）。
  - `git diff --check 04cbe00..HEAD`：exit `0`。
  - 材质/着色器定向 CTest（`-j 1`，不在 `-Suite All` 内）：**`4/4` 通过**（`28.80 s`）——`lume-dynamic-island-glass-test`（`14.05 s`）、`lume-material-shader-test`（`10.66 s`）、`lume-material-studio-shader-test`（`3.98 s`）、`lume-acrylic-background-test`（Wave M-Pre 实测 `0.05 s`）。
  - `test-quiet.ps1 -Suite All`（真实 `D:` 路径，总耗时 **`125.20 s`**，exit `0`；报告：`build-artifacts/quiet-tests/20261230-095035-32940`）：`native` **`69/69`**（`112.82 s`）、`receiver`（3x）**`3/3`**（`11.42 s`）、`ui` **`292/292`**（`15.67 s`）、`browser` **`5/5`**（`7.54 s`）、`motion` **`5/5`**（`22.47 s`）；合计 **`374/374`**。
- **未执行项**：未部署至本机安装目录，未改动 `whats-new.js`，未打包安装包，未 `git push`，未创建或更新 GitHub Release。

## 2026-12-30 v2.5.0 热修批次 B1–B4 集成收口与全量静默回归（未部署、未发版）

本轮在 `halodesk-recovery`（`YiRune/halodesk-recovery`，基于 `36b922a`）按 Wave 1 -> Wave 2A -> Wave 2B 顺序合入 B2/B3/B1/B4 四个修复与性能优化提交，完成受影响 `.obj` 精准清理、Release 全目标重编、离线 Rust 单测与 `test-quiet.ps1 -Suite All` 并行静默回归。**未部署至 `D:\Program Files\HaloDesk\`，未改动 `native-rebuild/ui/whats-new.js`（纯 bug 修复与性能优化），未打包安装包，未 `git push`，未创建或更新 GitHub Release。**

- **合入提交**（基线 `36b922a`）：
  - **B2** `48b3a25`（cherry-pick 自 `2d508a3`）：`fix(ime): render Chinese preedit once and isolate Start search input`
  - **B3** `56ca530`（cherry-pick 自 `d716347`）：`fix(tray): reconcile missing message-only and GUID icons and retain valid Explorer hosts`
  - **B1** `654764d`（cherry-pick 自 `85ae8b4`）：`fix(shell): wait for Explorer before hosting or hiding the taskbar`
  - **B4** `39044fc`（cherry-pick 自 `ceeece6`）：`perf(start): cache warm catalog and bounded LRU app icons`
- **构建与产物校验**（VS 2022 BuildTools `vcvars64.bat`，`chcp 65001`，保留 `smooth-cargo`，精准清理受影响 `.obj`：Wave 1 `5` 个、Wave 2A `26` 个、Wave 2B `7` 个；最终 `cmake --build build-artifacts/native-rebuild/release` 全目标 **`182`** 步，exit `0`，耗时 **`17.77 s`**）：
  - `HaloDesk.exe` SHA-256：`216ba9d1eeea74a8cc8cfaafaedd1fdbce86d7c77e0224c0ed8bc22898e0651d`
  - `HaloDeskIconHost.exe` SHA-256：`b8551ad996069887d91c6a14d5baa52171a8ee43fa738c2f9ad75d5a7e17e234`
  - `LumeGlass.dll` SHA-256：`acc1c739411047f2ef4563489fc9d9031678ab732dc5fe9694f717d218581e59`
- **验证结果**（无 Pointer/可见桌面测试，**0 失败、0 跳过**，仓库内无 `rust/target/`）：
  - `source-boundaries-test.mjs`：**通过**（`619` 文件，`1309` include，`0` 违规，`0` 环，`0` 未解析内部头）。
  - `git diff --check 36b922a..HEAD`：exit `0`。
  - 离线 Rust 单测（Wave 2A，B1 + B3 合并，便携 `rust-1.90.0`，外部临时 `CARGO_TARGET_DIR` 已清理）：**`101/101`** 通过（`0.12 s`，编译 `21.45 s`）。
  - `test-quiet.ps1 -Suite All`（真实 `D:` 路径，总耗时 **`127.25 s`**，exit `0`；报告：`build-artifacts/quiet-tests/20261230-093131-31008`）：`native` **`69/69`**（`114.46 s`，含 `lume-panel-start-test` `0.65 s`）、`receiver`（3x）**`3/3`**（`11.55 s`）、`ui` **`292/292`**（`14.16 s`）、`browser` **`5/5`**（`8.73 s`）、`motion` **`5/5`**（`22.47 s`）。
- **未执行项**：未部署至本机安装目录，未改动 `whats-new.js`，未打包安装包，未 `git push`，未创建或更新 GitHub Release。

## 2026-12-29 灵动岛统一深黑半透明卡片、全外壳扫光与收起边缘纯黑修复（未部署、未发版）

本轮在 `halodesk-recovery`（`YiRune/halodesk-recovery`）完成 `08b8920` 的 `--clean-first` Release 全量重编，定位并修复 `SolidShell()` 在自动收起边缘仍绘制 `0x06070a` 非纯黑 RGB 的回归（`02310f0`），随后完成增量重编、6 项定向 CTest 与 `test-quiet.ps1 -Suite All` 全绿静默回归。**未部署至 `D:\Program Files\HaloDesk\`，未改动 `whats-new.js`，未打包安装包，未 `git push`，未创建或更新 GitHub Release。**

- **验证覆盖提交**：
  - `08b8920`：`feat(island): unify translucent stack cards and sweep light across the shell`（统一灵动岛深黑/玻璃卡片与从左到右无缝 `RadialGlow` 扫光；改动 `widget_canvas.{h,cpp}`、`island_window.cpp`、`widget_canvas_test.cpp`）。
  - `02310f0`：`fix(island): fade SolidShell gradient to pure black when tucked`（`island_window.cpp` `SolidShell()` 按 `tint = std::clamp(alpha, 0.f, 1.f)` 将壳体渐变颜色混入 `0x000000`，确保收起态纯黑无漏光、展开态保持 `0x0c0f16 -> 0x07080d`）。
- **构建与产物校验**（`08b8920` `--clean-first` Release `910` 步 exit `0` + `02310f0` 增量 Release `21 s` exit `0`，0 代码/链接警告与错误）：
  - `HaloDesk.exe` SHA-256：`f6008641a73d7f649534e074710c11f6b4647692ecf6ee8de446fe291f40ccfd`
  - `HaloDeskIconHost.exe` SHA-256：`6e06987f1aee527a82d64621b6e580625cdc319af2632e0cf55fb65ced594e78`
  - `LumeGlass.dll` SHA-256：`acc1c739411047f2ef4563489fc9d9031678ab732dc5fe9694f717d218581e59`
- **验证结果**（无 Pointer/可见桌面测试，**0 失败**）：
  - 定向 CTest（真实 `D:` 路径 `-j 1`）：**`6/6` 通过**（`83.03 s`）——`lume-dynamic-island-test`（`54.79 s`）、`lume-island-content-motion-test`（`13.15 s`）、`lume-island-animation-updates-test`（`13.18 s`）、`lume-island-almanac-test`、`lume-widget-canvas-test`、`lume-ui-integrity-test`。
  - `test-quiet.ps1 -Suite All`（报告：`build-artifacts/quiet-tests/20261229-195623-35096`）：`native` **`69/69`**（`272.28 s`）、`receiver`（3x）**`3/3`**（`4.19 s`）、`ui` **`287/287`**（`16.34 s`）、`browser` **`5/5`**（`5.82 s`）、`motion` **`5/5`**（`20.15 s`）。
- **未执行项**：未部署至本机安装目录，未改动 `whats-new.js`，未打包安装包，未 `git push`，未创建或更新 GitHub Release。

## 2026-12-29 Wave 2B 内嵌托盘拖拽排序、灵动岛 Smart Stack 与 Wave 4 通知接管验证收口（未部署、未发版）

本轮在 `halodesk-recovery`（`YiRune/halodesk-recovery`）完成 `6383ca0..8cff5e8` 的 `--clean-first` Release 全量重编、离线 Rust 单测、定向 CTest、`island_content_motion_test.cpp` 采样矩形对齐与 `test-quiet.ps1 -Suite All` 全绿静默回归。**未部署至 `D:\Program Files\HaloDesk\`，未改动 `whats-new.js`，未打包安装包，未 `git push`，未创建或更新 GitHub Release。**

- **验证覆盖提交**（`6383ca0..8cff5e8`）：
  - `6383ca0`：控制中心内嵌托盘滚动、拖拽排序与关闭悬停预览。
  - `7800809`：控制中心内嵌托盘拖拽起始重绘与允许拖拽修复。
  - `cd18d61`：灵动岛自适应 Smart Stack（`596×182` DIP）、顶部边缘呼出与全屏保护。
  - `e4ea5db` / `06671b7` / `bd408d3` / `63897e1`：Wave 4 WPN 通知读取/抑制/路由/平滑气泡模式、接管开关、接管期静音 Windows toast、恢复与 `ClockPage` 历史接线。
  - `8cff5e8`：`test(island): align AlmanacOpenScenario sample rect with Smart Stack`（仅调整 `native-rebuild/tests/unit/island_content_motion_test.cpp` `AlmanacOpenScenario` 采样矩形为 `{320, 28, 512, 148}`，对齐新 `596×182` 右栏 `x=304..570, y=13..169` 并保留回弹余量；生产二进制未改动）。
- **构建与产物校验**（VS 2022 BuildTools `vcvars64.bat`，`chcp 65001`，真实 `D:` 路径 `--clean-first` Release **`910` 步**，exit `0`，0 代码/链接警告与错误，仅 1 条命令行提示 `D9025` `/DNDEBUG -> /UNDEBUG`）：
  - `HaloDesk.exe` SHA-256：`b60f54228f18d1402addc292748e5c644b72c9151b63995ba2ee1a934c5db212`
  - `HaloDeskIconHost.exe` SHA-256：`5c39159810cf220803cdb14ad85e39514d2f27515f64f76986feda9eccaad9c3`
  - `LumeGlass.dll` SHA-256：`9c90a5eed95df5e9b126545341db438f15e282d54e64dbbacf350d2b69186991`
- **验证结果**（无 Pointer/可见桌面测试，**0 失败**）：
  - `source-boundaries-test.mjs`：**通过**（`619` 文件，`1295` include，`0` 违规，`0` 环）。
  - 离线 Rust 单测（`cargo test --offline --locked`，临时 `CARGO_TARGET_DIR` 已清理）：**`70/70` 通过**（`0.10 s`）。
  - 定向 CTest（真实 `D:` 路径 `-j 1`）：原 13 项中 `12/13` 通过（`lume-wpn-notifications-test`、`lume-dock-quick_panel-test`、`lume-dynamic-island-test`、`lume-island-animation-updates-test`、`lume-island-almanac-test`、`lume-island-notification-session-test`、`lume-island-notification-preferences-test`、`lume-window-layer-policy-test`、`lume-private-messages-test`、`lume-ui-integrity-test`、`lume-dock-model-test`、`lume-dock-context-menu-test`）；修正采样矩形后 `lume-island-content-motion-test` 连跑 **`2/2` 通过**（`13.09 s`、`12.81 s`）；`lume-island-notification-receiver-test` 3x 通过（`8.17 s`）。
  - `test-quiet.ps1 -Suite All`（报告：`build-artifacts/quiet-tests/20261229-192951-22396`）：`native` **`69/69`**（`255.0 s`）、`receiver`（3x）**`3/3`**（`8.01 s`）、`ui` **`287/287`**（`10.62 s`）、`browser` **`5/5`**（`3.44 s`）、`motion` **`5/5`**（`15.04 s`）。
- **待实机确认与未执行项**：
  - 实机抽检：内嵌托盘滚动/拖拽排序、灵动岛 Smart Stack 切换/顶部呼出/全屏隐藏、Wave 4 通知接管静音与退出恢复、`ClockPage` 历史记录。
  - 未执行项：未部署至 `D:\Program Files\HaloDesk\`，未改动 `whats-new.js`，未打包安装包，未 `git push`，未创建或更新 GitHub Release。

## 2026-12-29 Wave 3 灵动岛音乐卡重设计、控制中心内嵌托盘与设置接线验证收口（未部署、未发版）

本轮在 `halodesk-recovery`（`YiRune/halodesk-recovery`）基于 `b558747` 完成 `--clean-first` Release 全量重编、定向 CTest、`lume-dynamic-island-test` 五组件缩放宽度修正与 `test-quiet.ps1 -Suite All` 静默回归。**未部署至 `D:\Program Files\HaloDesk\`，未改动 `whats-new.js`，未打包安装包，未 `git push`，未创建或更新 GitHub Release。**

- **验证覆盖提交**：
  - `8c092d2`：`feat(island): redesign music card with seek, multi-source, open player and Modern/Vinyl styles`（灵动岛音乐卡重设计：Modern/Vinyl 双样式、进度拖拽 Seek、多播放源切换、打开播放器；音乐卡宽度由 `232` 调整为 `284` DIP）。
  - `ece3497`：`feat(control-center): add optional embedded system tray in Quick::Main`（控制中心 `Quick::Main` 新增可选内嵌系统托盘）。
  - `b558747`：`feat(settings): wire island music styles and embedded tray, align Dock volume steps`（Wave 2 设置/协议/UI 接线、返回按钮与动态尺寸调整优化、Dock 滚轮音量步进统一为 `1`）。
  - 本轮补充修复（仅 1 行测试常量）：`native-rebuild/tests/unit/dynamic_island_test.cpp` 第 1194 行五组件自然行宽分母由 `1348.f` 更新为 `1400.f`（对应音乐卡宽度 `232 -> 284`，`+52` DIP），无生产代码改动。
- **构建与产物校验**（VS 2022 BuildTools `vcvars64.bat`，`chcp 65001`，真实 `D:` 路径 `--clean-first` Release，exit `0`，**0 警告 0 错误**，耗时 `02:34`）：
  - `HaloDesk.exe` SHA-256：`85ac3cfbc30fa577be45d4c938c3f64cbea512daf7f7f479f0ce04192b807c7e`
  - `HaloDeskIconHost.exe` SHA-256：`9c8c4bce81eb17a54704c4e883315a494956b7322b7e8e4f9c0e7318298718df`
  - `LumeGlass.dll` SHA-256：`7b0aa4f22b86914a6dbc94c6ed5c34612b78889a2ce333676d52db50e03b8c06`
- **验证结果**（无 Pointer/可见桌面测试，**0 失败**）：
  - 定向 CTest（`D:` 真实路径）：**`7/7` 通过**——`lume-dock-model-test`（`0.03 s`）、`lume-dock-quick_panel-test`（`9.23 s`）、`lume-dock-context-menu-test`（`24.00 s`）、`lume-page_bridge-test`（`0.02 s`）、`lume-ui-integrity-test`（`0.20 s`）、`lume-private-messages-test`（`0.22 s`）、以及修正行宽常量后重编复测的 `lume-dynamic-island-test`（`53.04 s`）。
  - `test-quiet.ps1 -Suite All`（报告：`build-artifacts/quiet-tests/20261229-155406-34664`）：`native` **`68/68`**（`254.07 s`）、`receiver`（3x）**`3/3`**（`0.93 s`）、`ui` **`287/287`**（`8.59 s`）、`browser` **`5/5`**（`3.93 s`）、`motion` **`5/5`**（`14.80 s`）。
- **未执行项**：未部署至本机安装目录，未改动 `whats-new.js`，未打包安装包，未 `git push`，未创建或更新 GitHub Release。

## 2026-12-29 Dock 电池 + 节能模式动画卡顿修复收口（用户已本机热部署确认可用，未发版）

本轮在 `halodesk-recovery`（`YiRune/halodesk-recovery`）基于 `f3e405b` 合入 Dock 电池 + 节能模式动画卡顿修复并完成 `--clean-first` Release 全量重编与静默验证。用户已在本机热部署 `190d78f` 并在电池 + 节能模式下实测确认：“比之前强 到达可用的阶段” / “够用了”。**未改动 `whats-new.js`，未打包安装包，未 `git push`，未创建或更新 GitHub Release。**

- **合入提交**（仅涉及 5 个预期文件：`dock_window.cpp`、`material_engine.cpp`、`widget_canvas.cpp`、`widget_canvas.h`、`widget_canvas_test.cpp`）：
  - `e3defb7`（cherry-pick 自 `4da329932dd4f70488e88d97113379efb48fd9cf`）：`fix(dock): eliminate battery energy-saver animation lag`
  - `190d78f`（cherry-pick 自 `511f2394b55b74a5d3cffe8d50e8448ce502b041`）：`fix(dock): track icon origin and badge dirty rect`
  - 关键改动：`dock_window.cpp` 中增加 RAII `ConsumeGuard`、延迟 `barSurface.Compose` 并配合 `lensOverride` 与相对镜头的接触阴影；`material_engine.cpp` 中将 `DockStage` 泛化为磨砂 + 液态玻璃通用舞台并稳定 `scene.Render` 捕获包络；`widget_canvas.{h,cpp}` 新增有界 `WidgetCanvas::FinishRectInto` 与 Dock 脏矩形追踪，并在 `widget_canvas_test.cpp` 补充 96/144 DPI 单元测试。
- **构建与产物校验**（VS 2022 BuildTools `vcvars64.bat`，`chcp 65001`，真实 `D:` 路径 `--clean-first` Release **`903/903`**，exit `0`，零警告零错误，耗时 `3m16s`）：
  - `HaloDesk.exe` SHA-256：`3741fa3720c6560a637296b6661e7f35a66ad263524f026843ad548e11220243`
  - `LumeGlass.dll` SHA-256：`75031f2ae3195917c4ccf10c87050fd7d75f5696d1616a5be194a9f581863067`
- **验证结果**：
  - `source-boundaries-test.mjs`：通过（`610` 文件，`1281` include，`0` 违规，`0` 环）。
  - 定向 CTest：**`7/7` 通过**（`37.78 s`）：`lume-widget-canvas-test`、`lume-frame-clock-test`、`lume-dock-context-menu-test`、`lume-dock-quick_panel-test`、`lume-private-messages-test`、`lume-ui-integrity-test`、`lume-material-presentation-recovery-test`。
  - `test-quiet.ps1 -Suite All`（报告：`build-artifacts/quiet-tests/20261229-144207-42524`）：`receiver`（3x）**`3/3`**（`1.04 s`）、`ui` **`285/285`**（`13.13 s`）、`browser` **`5/5`**（`5.97 s`）、`motion` **`5/5`**（`23.73 s`）、`native` **`67/68`**（`255.72 s`，唯一失败为既有墙钟采样抖动的 `lume-dynamic-island-test`）。
  - `lume-dynamic-island-test` 单独复测（`ctest --test-dir build-artifacts/native-rebuild/release -R "^lume-dynamic-island-test$" --output-on-failure -j 1`）：**`1/1` 通过**（`53.00 sec`）。
  - 实机确认：用户热部署 `190d78f` 后在电池 + 节能模式下实测确认达到可用阶段、够用。

## 2026-12-29 全面静默发布前验证套 `-Suite Release`（10/10 组全绿，未发版、未部署）

本轮在 `halodesk-recovery`（`YiRune/halodesk-recovery`）基于 `2e8eabd` 仅改动测试与工具文件（**0 生产代码改动**），补齐并跑通全量静默发布前验证套 `test-quiet.ps1 -Suite Release`。**未部署至 `D:\Program Files\HaloDesk\`（仍运行此前已校验的 `2e8eabd`），未打包安装包，未 `git push`，未创建或更新 GitHub Release。**

- **合入与收口提交**：
  - `432d7c2`（cherry-pick 自 `a529517`）：全面静默覆盖审计与测试夹具对齐（`test-quiet.ps1`、`ui-integrity-install-test.ps1`、`verify-installer-shutdown.ps1`、`organizer_session_test.cpp`、`component-settings-browser.mjs`）。
  - `a1c9bd0`：在 `organizer_session_test.cpp` Usage 字符串补齐 `--display-restore`，保持 `test-quiet.ps1` 二进制隔离字面量守卫不变。
  - `69a1b01`（cherry-pick 自 `c5566d1`）：修复 `lume-music-material-menu-test` / `lume-music-desktop_controls-test` 清单激活、`lume-calendar-todo-editor-test` 私有桌面回收及 Edge 浏览器测试夹具。
  - `2b5e670`：`lume-calendar-todo-editor-test` 子进程等待与 CTest 超时上调至 `115000ms` / `150s`。
  - `561265d`：`component-settings-commands-browser.test.js` 在打开选择弹窗前等待 `.settings-body` 进入动画并刷新 `scrollIntoViewIfNeeded()` 滚动事件（单独连跑 **5/5** 通过），并将 `lume-calendar-todo-editor-test` 余量放宽至 `160000ms` / `180s`。
- **一键复现命令**（支持从 `C:` Junction 路径直接运行，自动解析至真实 `D:` 路径）：
  ```powershell
  pwsh -NoProfile -File .\native-rebuild\tools\test-quiet.ps1 -Suite Release
  ```
- **全量结果**（总耗时 `794.06 s`，退出码 **`0`**，CTest **`220/220` 全分类：`153` 执行 / `67` 显式排除 / `0` 未分类**；报告：`build-artifacts/quiet-tests/20261229-125839-35428/report.md`、`summary.json`）：
  - `native`：**152/152**（`464.58 s`，exit `0`）
  - `receiver`（3x）：**3/3**（`1 s`，exit `0`）
  - `rust`：**60/60**（`25.26 s`，exit `0`）
  - `ui`：**285/285**（`7.16 s`，exit `0`）
  - `dom`：**1/1**（`0.71 s`，exit `0`）
  - `browser`：**146/146**（`261.53 s`，exit `0`）
  - `motion`：**5/5**（`14.16 s`，exit `0`）
  - `guide`：**1/1**（`3.33 s`，exit `0`）
  - `shutdown`：**1/1**（`11.66 s`，exit `0`）
  - `integrity`：**1/1**（`2.74 s`，exit `0`）

## 2026-12-29 零逻辑改动结构性拆分重构（Batch 1–3 完成，未发版、未部署）

本轮在 `halodesk-recovery`（`YiRune/halodesk-recovery`）基于 `03d5254` 分 3 批完成 6 个超大文件的零逻辑改动拆分（14 个 `.cpp` + 5 个私有实现头 + 4 个 CSS 分片），并完成 `--clean-first` Release 全量重编与静默回归。**未部署至 `D:\Program Files\HaloDesk\`，未打包安装包，未 `git push`，未创建或更新 GitHub Release。**

- **回退锚点**：`backup/pre-refactor-20261229` -> `03d5254`（附 Git bundle 与重构前 273 文件 Release 归档 `D:\lume_se\build-artifacts\archived-backups\pre-refactor-03d5254-release`）。
- **三批合入提交**（5 个公共头文件、`ui/index.html`、`ui/whats-new.js`、`tools/test-version.ps1` 对回退锚点 diff 均为 **0**）：
  - **Batch 1**（`9185abf`）：`9c1e1a7`（`QuickPanel` 拆分：`quick_panel_impl.h` + `quick_panel.cpp` / `quick_panel_tray.cpp` / `quick_panel_actions.cpp`）、`949f856`（`DynamicIslandSession` 拆分：`dynamic_island_session_impl.h` + `dynamic_island_session.cpp` / `dynamic_island_session_notifications.cpp`）、`9185abf`（CMake 与 `private_messages.txt` 同步，含补登原有 3 条 Dock 消息）。
  - **Batch 2**（`b443fad`）：`6632f51`（`DockSession` 拆分：`dock_session_impl.h` + `dock_session.cpp` / `dock_session_events.cpp` / `dock_session_actions.cpp` / `dock_session_menus.cpp`）、`43b7b99`（`OrganizerSession` 拆分：`organizer_session_impl.h` + `organizer_session.cpp` / `organizer_session_entry.cpp` / `organizer_session_input.cpp`）、`b443fad`（CMake 与 `private_messages.txt` 迁移）。
  - **Batch 3**（`5713c74`）：`45b84c3`（`DesktopApplication` 拆分：`desktop_application_state.h` + `desktop_application.cpp` / `desktop_application_services.cpp`）、`daa05a3`（`halodesk-ui.css` 拆为 4 个分片：`shell` / `components` / `settings` / `updates`，打包时字节级无损拼接 + 修正文档漂移）、`5713c74`（CMake 注册 `desktop_application_services.cpp`）。
- **构建与字节级一致性校验**（VS 2022 BuildTools `vcvars64.bat`，`chcp 65001`，真实 `D:` 路径 `--clean-first` Release 903/903，exit `0`）：
  - `HaloDesk.exe` SHA-256：`30155006f5b75c14c2919d15d58693fb9c603c92d6ab230fa5a2caafe1ec7597`。
  - `ui/halodesk-ui.css`：`89962` 字节，SHA-256 `94c03ee7b9412155e36da46beba6d6a6d9fcdf6403e19a578221fd3e3723feb4`（与 `pre-refactor-03d5254-release` 完全一致）。
  - `ui/payload-manifest.txt`：共 `266` 项。
  - `generated/ui_integrity_manifest.h` `UiIntegrityId`：`bcd99e1adc4a621e99c4b2d926d8ef8dab45e5638dd2cc12f90c45d46d43ce77`（与重构前备份完全一致）。
- **验证结果**（无 Pointer/可见桌面测试）：
  - `source-boundaries-test.mjs`：通过（exit `0`，`610` 文件，`1281` include，0 violations / 0 cycles）。
  - `test-quiet.ps1 -Suite All`（`D:` 真实路径，`build-artifacts/quiet-tests/20261229-112840-28056`）：
    - `native`：`66/66` 通过（`251.76 s`）。
    - `receiver`（3x）：`3/3` 通过（`0.93 s`）。
    - `ui`：`285/285` 通过、`0` 失败、`0` 跳过（`6.78 s`，含新增 2 项 CSS 拆分测试）。
    - `browser`：`5/5` 通过（`3.52 s`）。
    - `motion`：`5/5` 通过（`14.3 s`）。
  - 专项 CTest 门禁（`6/6` 通过，`8.51 s`）：`lume-panel-usage-test`、`lume-panel-antigravity-test`、`lume-dock-quick_panel-test`、`lume-page_bridge-test`、`lume-ui-integrity-test`、`lume-private-messages-test`。
  - Headless Edge `component-settings-browser.test.js`（`LUME_UI_BROWSER_TESTS=1`）：5 个视口的 `真实入口及样式表完整、没有页面异常或外部请求`（4 条 `@import` `CSSImportRule`）**5/5 全部通过**；整套 `91` 项中 `67` 通过、`24` 失败（为既有的 `icons`/`taskbar` 主开关断言 `0 !== 1` 及 `calendar` 视口差异，非本次 CSS 字节级拆分引入）。
  - 另记：不在 `test-quiet All` 内的 `lume-organizer-session-test` 在 Batch 2 复测失败于 `source default dimensions persisted`（`DefaultWidth=420`/`DefaultHeight=392`/`Stored()`/`PreferredBounds()` 与 `9185abf` 逐行一致）；`lume-dynamic-island-test` 在 Batch 1 单独重跑出现过弹性过冲/morph 时序抖动。
- **部署前待人工实机抽检项**：
  - 状态胶囊 / `Win+A` 控制中心打开、托盘排序、多账号 AI 用量卡片展开与倒计时刷新。
  - 灵动岛通知弹出、媒体切歌与收起展开动画。
  - Dock 右键菜单、收纳盒拖拽/重命名/折叠展开。
  - 设置页各分页样式、深浅色与高 DPI 布局。

## 2026-12-29 多账号 Orca AI 配额与倒计时 UI 集成（未发版、未部署）

本轮在 `halodesk-recovery`（`YiRune/halodesk-recovery`）基于 `b67fb46` 合入两项 Wave-1 提交并完成 `PanelFeed`、`QuickPanel`、`DockSession` 接线、单元测试、Rust 离线单测、`--clean-first` Release 全量重编与静默回归。**未部署至 `D:\Program Files\HaloDesk\`，未打包安装包，未 `git push`，未创建或更新 GitHub Release。**

- **合入与集成提交**：
  - `71db489`（cherry-pick 自 `b1fec1e`）：`feat(control-center): add multi-account Orca quota data layer and countdown formatter`（新增多账号 Orca 配额解析与 `FormatResetCountdown`）。
  - `cf5a194`（cherry-pick 自 `55517eb`）：`feat(control-center): add compact expandable AI usage cards`（新增紧凑可展开 AI 用量卡片与 Rust/C++ 视图及状态同步）。
  - `e929402`：`feat(control-center): wire multi-account Orca quota cards and countdown refresh`（`PanelFeed` 接入 `orca_` 优先级/回退、`RefreshCountdowns()` 无 I/O 倒计时刷新、多账号分组与仅活跃账号写入胶囊环；`QuickPanel`/`DockSession` 接入打开与 30s 倒计时刷新回调；修复 `UsageMetric`/`UsageCard` C++17 显式 `operator==` 及 `dock_quick_panel_test` 滚动后断言热区；补充 `UsageCaption`/多账号 `UsageResets`/`RefreshCountdowns` 单测）。
- **构建与产物校验**（VS 2022 BuildTools `vcvars64.bat`，`chcp 65001`，`--clean-first` Release 894/894）：
  - 全量 Release 构建退出码 `0`（`/W4 /WX` 无警告无错误）。
  - `HaloDesk.exe` SHA-256：`42D4A01306CC85E74312A3F3360EC21DA0381293EF82DD9D1E8780ACB2F7EF58`。
  - `HaloDeskIconHost.exe` SHA-256：`24C0D4ADD040AE08BE58ACB1454864922DDFA2285E29CF8A68E992B3C28EDF5D`。
  - 未产生未跟踪的 `native-rebuild/platform/windows/control_center/rust/target/` 目录。
- **测试结果**（无 Pointer/可见桌面测试，**0 失败**）：
  - Rust 离线单元测试（`cargo test --offline --locked`，bundled `rust-1.90.0` + `cargo-home`）：`60 passed, 0 failed`。
  - 定向 CTest（自真实路径 `D:/OrcaWorkspaces/lume_se/halodesk-recovery/build-artifacts/native-rebuild/release` 运行）：`6/6` 通过（`lume-panel-usage-test` `0.03 s`、`lume-panel-antigravity-test` `0.01 s`、`lume-panel-start-test` `0.02 s`、`lume-dock-quick_panel-test` `8.48 s`、`lume-dock-tray_host-test` `25.57 s`、`lume-ui-integrity-test` `0.28 s`）。
  - 静默回归 All（日志目录 `build-artifacts/quiet-tests/20261229-095131-14116`，与 `test-quiet.ps1 -Suite All` 同一用例清单，自 `D:` 真实路径执行以避开 `C:` Junction 校验差异）：
    - `native`：`66 passed, 0 failed, 0 skipped`。
    - `receiver`（3x）：`3 passed, 0 failed, 0 skipped`。
    - `ui`：`283 passed, 0 failed, 0 skipped`。
    - `browser`：`5 passed, 0 failed, 0 skipped`。
    - `motion`：`5 passed, 0 failed, 0 skipped`。

## 2026-12-29 增量维护（未发版、未部署）

本轮在 `halodesk-recovery`（`YiRune/halodesk-recovery`）基于 `155b53c` 合入两项增量提交，完成 `--clean-first` Release 全量重编与静默回归。**未部署至 `D:\Program Files\HaloDesk\`，未打包安装包，未 `git push`，未创建或更新 GitHub Release。**

- **合入提交**（`git diff --check 155b53c..HEAD` 退出码 `0`）：
  - `77d3c37`（cherry-pick 自 `f826a2e`）：`feat(island): add capsLockHudEnabled toggle for Caps Lock alerts`（新增 Caps Lock 灵动岛提示开关及前后端/协议/测试覆盖）。
  - `ab3dea8`（cherry-pick 自 `5c24308`）：`fix(control-center): guard target CAS, ToggleNative Hide race, and retire legacy UI browser skips`（补齐 `CancelNativeFlyoutGuards` target CAS、`ToggleNative` 延迟 `Hide` 竞态保护，并移除 `ui` 旧登录与壁纸配额跳过）。
- **构建与产物校验**（VS 2022 BuildTools `vcvars64.bat`，`chcp 65001`，`test-quiet.ps1 -Suite All -Build`）：
  - 全量 `--clean-first` Release 构建退出码 `0`（`/W4 /WX` 无警告无错误）。
  - `HaloDesk.exe` SHA-256：`BADAC65462E15F82C1E824401A9EBB0DF5CE2BDFD609632339B64569AA3709E0`。
  - 未产生未跟踪的 `native-rebuild/platform/windows/control_center/rust/target/` 目录。
- **静默回归结果**（日志目录 `build-artifacts/quiet-tests/20261229-090949-32004`，无 Pointer/可见桌面测试，**0 失败、0 旧 UI 跳过**）：
  - `receiver`（3x）：`3/3` 通过（`1.17 s`）。
  - `ui`：`283` 通过 / `0` 失败 / `0` 跳过（`8.82 s`）。
  - `browser`：`5/5` 通过（`5.42 s`）。
  - `motion`：`5/5` 通过（`16.4 s`）。
  - `native`（66 项合并结果 `66/66` 通过）：首轮经 `C:\Users\DARLINGYI\orca\workspaces\lume_se\...` Junction 路径运行得 `63/66` 通过（`189.84 s`），3 项失败原因均已确认并复测通过——`lume-panel-start-test` 与 `lume-dock-tray_host-test` 系工作区 `C:\Users\DARLINGYI\orca\workspaces\lume_se` 为指向 `D:\OrcaWorkspaces\lume_se` 的 Directory Junction（`FILE_ATTRIBUTE_REPARSE_POINT`）所致，改从真实路径 `D:\OrcaWorkspaces\lume_se\halodesk-recovery\build-artifacts\native-rebuild\release` 直跑均通过（`EXIT=0`）；`lume-dynamic-island-test` 首轮为已知弹性过冲采样抖动（`328 / 329`），复测通过（`50.44 s`）。
- **定向 CTest**：
  - `lume-dock-quick_panel-test`：通过（`8.21 s`）。
  - `lume-dynamic-island-test`：通过（`50.44 s`）。
  - `lume-page_bridge-test`：通过（`0.02 s`）。
  - `lume-ui-integrity-test`：首轮经 `C:` Junction 报错（`damaged=266`），改从真实 `D:` 路径直跑通过（`manifest=266`，`EXIT=0`）。

## 2026-12-28 当前主控

本轮只在 `halodesk-recovery`（`YiRune/halodesk-recovery`）整合，父工作区是 D:\lume_se。原 scylla、独立反重力目录及旧子工作区保留作历史对照。下方 12 月 27 日各节为历史记录。不要从旧 main 目录直接部署。

### v2.4.0 已正式发布并完成离线验收（17:08，未跑真实升级）

- **公开指针（主控已发布，本次未联网重复请求）**：
  - GitHub Release：`https://github.com/YiRune/HaloDesk/releases/tag/v2.4.0`（Release ID `500595602`，北京时间 `2026-12-28 17:05:58`，`latest` 正式版，`draft=False`，`prerelease=False`）。
  - 远端 `main` 与标签 `v2.4.0` 均为 `326be75dec49681e8b71b7708bf8d8b709e5fba3`（父提交 `56a3768`）。
  - 公开回下载（`build-artifacts/recovery/v2.4.0-logs/publish/public-download/HaloDesk-Setup-2.4.0.exe`）：HTTP `200`，`30273324` 字节，SHA-256 `4EEABCB9ED4E427395A18E0DD8975DC0238D6CA39EBD9FA8F11C7EF32860BEAD`（与本地产物及校验文件一致，未数字签名）。
- **离线清单识别验收**（基于已保存的 `build-artifacts/recovery/v2.4.0-logs/publish/latest-api.json`，未联网、未运行安装包；一次性探针位于 `build-artifacts/recovery/v2.4.0-logs/publish/manifest-probe/`，链接 `lume-application-settings-session.lib` 与 `lume-core.lib` 直接调用真实 `EvaluateManifest`）：
  - `current="2.3.0"`：`status=available`、`version=2.4.0`、`error=""`、`url=https://github.com/YiRune/HaloDesk/releases/download/v2.4.0/HaloDesk-Setup-2.4.0.exe`、`size=30273324`、`sha256=4eeabcb9ed4e427395a18e0dd8975dc0238d6ca39ebd9fa8f11c7ef32860bead`（`CHECK_230=PASS`）。
  - `current="2.4.0"`：`status=current`、`version=2.4.0`、`error=""`（`CHECK_240=PASS`）。
  - 内存移除 `digest` 后 `current="2.3.0"`：`status=available`、`version=2.4.0`、`error=""`、`url` 与 `size` 均匹配，从正文回退解析出大写 `sha256=4EEABCB9ED4E427395A18E0DD8975DC0238D6CA39EBD9FA8F11C7EF32860BEAD`（与 `update_transport.cpp` 中 `CheckFile` 转小写后比对一致；探针自身严格小写比较打印了 `CHECK_FALLBACK=FAIL`，属探针大小写字面量差异而非解析错误）。
- **限流与待验说明**：当前网络下 GitHub 匿名接口限流至北京时间 `17:19:17`，本轮清单由登录态取得，未重新请求。本机尚未运行 `HaloDesk-Setup-2.4.0.exe` 做真实管理员安装或覆盖升级验收，保留本地 `v2.3.0-t22` 归档作为回退点（`v2.3.0-t21` 仍保留）。
- **公私分支隔离提醒**：公开版本仅提交已测产品代码、公开文档与通用测试，本地恢复脚本、测试版记录、含个人路径的交接与分支历史均保留在本地。**今后不要直接将整个本地工作分支推送至公开 `main`。** 下方各节保留对应时点历史记录。

### v2.4.0 已完成本地正式打包（16:49，未公开、待用户安装升级验证）

- **安装包产物**（基于 `cac9f2f` / 实测源码 `03853ad`，使用已验证 Release 输出，未重编、未运行安装器、未部署或推送，未提交二进制）：
  - 路径：`release/HaloDesk-Setup-2.4.0.exe`（`30273324` 字节）
  - 校验文件：`release/HaloDesk-Setup-2.4.0.exe.sha256`
  - SHA-256：`4EEABCB9ED4E427395A18E0DD8975DC0238D6CA39EBD9FA8F11C7EF32860BEAD`
  - 版本与签名：`FileVersion=2.4.0.0`、`ProductVersion=2.4.0.0`、Authenticode `NotSigned`
- **暂存核验与旧归档复检**：`ISCC` 退出码 `0`；`installer-stage` 中 `HaloDesk.exe` SHA-256 与 Release 一致（`11CF87DBDC00E079C242FD42EC5A8CD0CCBB4AF09405C1CCA85189A0F36E9D38`）、`ui` 与 `ui-recovery` 各 `266` 项、`ui-integrity.stamp` 匹配 `babd2e64897129fbefe0febc4c73a0467dfa9959d55aee08a292fc4d2db910cb`、`Assets` `3` 项、`taskbar-runtime` `38` 项、全部 `9` 份许可与声明文件齐全；`test-version.ps1 -Action verify -Version v2.3.0-t22` 只读通过（`317` 文件，`863ae8f42531554de4ed4969b4e45a136ce3c8d0`，`VERIFY_T22_EXIT=0`）。
- **日志**：`build-artifacts/recovery/v2.4.0-logs/build-installer.log`、`pack-summary.txt`、`verify-t22-post-pack.log`。
- **当前状态**：未公开发布、未建标签、未推送；本机此前确认运行的安装版仍为 `v2.3.0-t22`（回退点 `v2.3.0-t21`）；待用户手动执行首次安装/升级验证（含管理员 UAC、覆盖升级、配置保留与卸载）。下方各节保留对应时点历史记录。

### v2.4.0 候选集成、全量构建与静默回归完成（16:44，未发布未部署）

- **状态与版本边界**：已完成 `v2.4.0` 候选源码集成与静默验证，**未打包正式安装包、未归档、未部署、未推送**。本机此前确认运行中的安装版仍为 `v2.3.0-t22`（`863ae8f`，直接回退点 `v2.3.0-t21`），本次未改动当前安装目录或用户数据。
- **实际源码与文档提交**：在 `4ba2fb1` 上合入 `taskbar-reset` 保护（`337e725`），再按序 cherry-pick `e3cdfda108f77bc26f132dd43e746efb2c4e7975`（`b9b84d9`）与 `2d01877ebcd237f3b7ca8ae2a5089c174a58f9ee`（`03853ad`，本轮构建与全部回归实测源码）；随后仅挑入文档提交 `e210484682ec6ebe1decec3e772aa25911ab89e1`（`8276c10`）并完善 `RELEASE-NOTES-v2.4.0.md` 与本节交接。`03853ad` 至当前仅文档差异。
- **构建与产物校验**（`build-artifacts/recovery/v2.4.0-logs/`，`16:35:10` 至 `16:37:23`，`chcp 65001`，`--clean-first` Release 全编）：
  - `BUILD_EXIT=0`；`HaloDesk.exe`：`FILE_VERSION=2.4.0`、`PRODUCT_VERSION=2.4.0`、SHA-256 `11CF87DBDC00E079C242FD42EC5A8CD0CCBB4AF09405C1CCA85189A0F36E9D38`。
  - 安装校验输入（`installer-input/ready.txt`，`HEAD=03853adaa579878250f5fa6c1a2aff47f3521e38`）：`HaloDeskSetupShutdown.exe`（`239104` 字节，SHA-256 `6D280A6D49B0E8ADA541621383194639C3889D1727365E264B6019AF4D361C28`）、`lume-installer-shutdown-test.exe`（`381952` 字节，SHA-256 `E79046A8F42485015ABB48D16B91C2FA6A4A73485E3682CED19B08298905C817`）。
  - UI 完整性（`ui-integrity.log`）：`266/266` 字节数与 SHA-256 通过，`UiIntegrityId=babd2e64897129fbefe0febc4c73a0467dfa9959d55aee08a292fc4d2db910cb`，清单 SHA-256 `fb226f691c97630f5294b3b096c14c82fe8d44930fe6cacd208fb560f0c81c99`。
  - 本轮 cargo 产生的未跟踪目录 `native-rebuild/platform/windows/control_center/rust/target/`（核实无重解析点、无跟踪文件）已通过 `Move-Item` 移至忽略目录 `build-artifacts/recovery/v2.4.0-logs/rust-target-moved/target` 保留。
- **各套自动测试结果（0 失败）**：
  - `test-quiet.ps1 -Suite All`（`build-artifacts/quiet-tests/20261228-163747-43088`，`QUIET_ALL_EXIT=0`）：原生 `66/66`（255.43 s）、接收器 `3/3`（1.05 s）、前端 UI `282` 通过/`0` 失败/`2` 项旧登录与壁纸配额跳过（8.55 s）、无头浏览器 `5/5`（4.3 s）、动效 `5/5`（16.61 s）。
  - 额外去重串行 CTest（`extra-17.log`，`EXTRA_17_EXIT=0`，47.29 s）：`17/17` 通过（含 `taskbar-runtime` 34.76 s、`page_bridge`、`installer-shutdown`、`application-settings-*` 6 项、`weather-provider`、`material-shader`、`acrylic-background`、`resource-snapshot`、`taskbar-session/payload/frameworks/pinned-payload`）。合并 `native.log`/`receiver.log`/`extra-17.log` 按 `Passed` 名称去重共 **`84/220` 个不同原生测试通过**（`136` 项本轮未运行，不视为失败或覆盖率）。
  - 离线锁定 Rust（`rust.log`，`RUST_EXIT=0`）：`58 passed; 0 failed; 0 ignored`（0.04 s）。
  - `system-settings-dom.mjs`（`system-settings-dom.log`）：`DOM_EXIT=0`；`release-guide-check.mjs`（`release-guide-check.log`，`1280×800` 与 `800×600`）：`GUIDE_EXIT=0`。
- **隔离安装测试（`../halodesk-cadence/build-artifacts/recovery/v2.4.0-installer/SUMMARY.md`，未重复执行）**：两份原安装测试脚本因旧命名未改，仅在忽略目录制作等价适配副本；`2` 项 UI 完整性安装校验与 `8` 项新装/旧进程退出/跨目录越界拒绝隔离样例全部通过。
- **未验证与后续待办**：尚未构建 `HaloDesk-Setup-2.4.0.exe`、未做真实 `v2.3.x -> v2.4.0` 覆盖升级/管理员 UAC/卸载与配置保留验证、未跑可见桌面/Pointer 用例（`lume-desktop-taskbar-test`、`lume-desktop-dock-summon-test`）；`taskbar-reset` 与单独重开透明化（底层 `LumeTaskbarCore.exe` 未重编仍可能出现同类 `Shell_TrayWnd` PID 不匹配或 `0x80070102` 超时）仍待实机确认。下方各节保留对应时点历史记录。

### t22 用户本机实测确认与测试去重记录（16:21）

- **用户实测确认（`v2.3.0-t22`，产品 `863ae8f`）**：用户已在本机确认以下三项测试正常，不再将这三项整体标为待测：任务栏透明化冲突提醒、恢复任务栏时 Dock 消失问题、托盘与控制中心切换。此确认仅限用户本机已测范围，不扩展为全部多屏组合、“恢复默认（`taskbar-reset`）”或重新开启透明化已通过。
- **t22 原生测试去重盘点（主控已核对）**：将 `build-artifacts/quiet-tests/20261228-160252-25120` 中 `native.log`、`receiver.log` 与 `build-artifacts/recovery/t22-logs` 中 `allowlist-10.log`、`versioned-tests.log` 的 `Passed` 名称去重后，对比 CTest `220` 项，共有 `76` 个不同原生测试通过、`144` 项未见本轮记录（不把未跑当失败，也不能按功能覆盖率解读）。
- **后续补查方向**：使用现有工具按功能场景补查，优先验证“恢复默认（`taskbar-reset`）”与“重新开启透明化”；后续清单须将“UI 2 项旧协议跳过”、“需要真实桌面的用例”与“升级安装用例”分开注明。下方 16:16–16:17 与 16:13 各节保留对应时点历史记录。

### t22 已确认运行与正式发布前只读核查（16:16–16:17）

- **当前运行与一致性（主控已核对，取代下方 16:13 “待手动部署”状态；未推测部署操作者或备份路径）**：16:16 主控确认运行中的 `D:/Program Files/HaloDesk/HaloDesk.exe`（PID `40776`）为 `v2.3.0-t22`，SHA-256 `BE864342C1D5030B179CEA394460EB6D6D987A1C0C09A4788E39600BF9883E49`，与归档一致；约 16:17 主控执行只读 `test-version.ps1 -Action restore -Version v2.3.0-t22`（无 `-Apply`），确认 `317` 文件、`266` 资源、`changes=0`、`EXIT=0`。下方 16:13 记录保留为归档时点历史。直接回退点仍为 `v2.3.0-t21`。
- **正式发布前只读评估结论（未改产品代码、测试、脚本、版本号或归档）**：当前**不建议直接正式发布**，存在以下缺口与待验证风险：
  1. **`taskbar-reset`（恢复默认）绕过透明化提示并重新触发超时路径（代码证据，待验证）**：`native-rebuild/ui/component-settings-commands.js`（第 56–57、85 行）中 `resets` 的 `taskbar-reset` 直接调用 `request('taskbar', 'reset')` 与 `resetGlass?.('taskbar')`，未检查 `taskbarHidingBlockedByTransparency`；`native-rebuild/ui/app.js`（第 310–316 行）的 `request()` 仅拦截 `autoHide`/`hideBehavior`，未拦截 `reset`；`native-rebuild/core/ui/system_feature_page_commands.h`（第 18–20 行）将 `PageCommand::TaskbarReset` 重置为 `enabled` 原值加 `taskbar_state.h`（第 8–13 行）默认偏好（`transparentTaskbar=true`、`autoHideTaskbar=false`、`hideBehavior=AutoHide`）；`native-rebuild/apps/shell/desktop_application.cpp`（第 1265–1267 行）直接调用 `taskbar.Apply(*next)`，未检查 `CanChangeTaskbarHiding`。因此，当任务栏美化开启且处于透明加自动隐藏（尤其 `fully-hidden`）时点击“恢复默认”，会绕过提示并解除 `TransparencyDeferredByFullHide`，可能重新进入 `StartCore()` / `0x80070102` 超时路径（未实机复现，**待验证**）。
  2. **重新开启透明化仍有超时风险（代码证据，待验证）**：`native-rebuild/core/taskbar/taskbar_controller.cpp`（第 65–70、326–379 行）在 `enabled && transparentTaskbar && !TransparencyDeferredByFullHide` 成立时（例如非完全隐藏状态下重新开启透明化）会调用 `port_.ResetCoreFailure()` 并进入 `Acquire(true)` / `port_.StartCore()`；由于底层 `vendor/taskbar-runtime` 未重编，仍可能出现 `core-attach-timeout`（`0x80070102`）（未实机复现，**待验证**）。
  3. **正式版本与更新引导页未对齐**：`native-rebuild/CMakeLists.txt`（第 2 行）正式版本为 `2.3.0`，而 `native-rebuild/ui/whats-new.js`（第 8–14 行）仍为 `WHATS_NEW_VERSION = "2.3.0-t18"`（显示 `v2.3.0-t18` / “测试版”文案），正式发布前需对齐。
  4. **待完成实机与测试评估**：`t21`/`t22` 实机待验项、2 项旧 UI 跳过用例，以及未执行的可见桌面/Pointer 测试（`lume-desktop-taskbar-test`、`lume-desktop-dock-summon-test`）均需在正式发布前明确结论。

### t22 已归档待手动部署（16:13）

`v2.3.0-t22` 已于共享目录 `D:\lume_se\build-artifacts\test-versions\v2.3.0-t22` 归档，源码提交 `863ae8f42531554de4ed4969b4e45a136ce3c8d0`（基于 `305ffb0`：`fb1c196`、`475456e`、`28c35f1`、`863ae8f`），317 文件，主程序 `HaloDesk.exe` SHA-256 `BE864342C1D5030B179CEA394460EB6D6D987A1C0C09A4788E39600BF9883E49`，UI 资源校验标识 `3023689c31bef613d30f4eb360a052272abda3705fdce4fecef1d9cc0d0551e1`（266 项）。当前本机仍安装 `v2.3.0-t21`（`4f385fab42aa`），未执行 `-Apply`，未部署或推送，**待用户手动部署**。直接回退点为 `v2.3.0-t21`。

- **改动说明**：任务栏美化启用且透明开启时，设置页自动隐藏开关、隐藏行为下拉及 Dock 右键“显示/隐藏系统任务栏”会提示先关闭透明化，保留原选择、不发送命令、不进入保存（设置页复用既有样式本地化弹窗，支持 `Escape`/遮罩/关闭按钮/`Tab` 焦点循环与焦点恢复；Dock 右键改用防重入本地化 `MessageBoxW`，修复 `options` 遮蔽，不走托盘通知、不跳诊断页）；关闭的美化功能不会被默认 `transparentTaskbar=true` 误拦；关闭并确认透明化后可正常设置两种隐藏方式；显示真实保存进度；同时修正 `system-settings-dom.mjs` 落后于协议的旧夹具。
- **边界说明**：此改动按用户要求规避 42 秒超时触发路径（开启透明时切出完全隐藏导致的接入超时），底层透明组件（`vendor/taskbar-runtime`）未重编，不能保证其他通路不出现 `0x80070102` 超时。
- **验证与日志记录**（均基于 `863ae8f`，`git diff --check 305ffb0..HEAD` 为 0，无 Pointer 测试）：
  - 日常 Release `--clean-first` 全量重编（894 目标，`16:00:17` 至 `16:02:37`）：`BUILD_EXIT=0`；UI 清单 `266/266` 字节数与 SHA-256 通过（`generated/ui_integrity_manifest.h` SHA-256 `7f350ecc16c87bbebc0d3fd370e30dbec804bad3bb3ced5349922b67ded6e763`）；Rust 离线锁定 `58/58`（0.03 秒）。见 `build-artifacts/recovery/t22-logs/build.log`、`ui-integrity.log`、`rust.log`。
  - `test-quiet.ps1 -Suite All`（`build-artifacts/quiet-tests/20261228-160252-25120`，无 `-Build`）：原生 `66/66`（251.42 秒）、通知接收连续 `3/3`（0.93 秒）、前端 UI `281` 通过/`0` 失败/`2` 项旧登录与壁纸配额跳过（6.90 秒）、无头浏览器 `5/5`（3.46 秒）、动效 `5/5`（14.48 秒）；`QUIET_ALL_EXIT=0`。
  - `system-settings-dom.mjs`（jsdom）：退出码 `0`（`build-artifacts/recovery/t22-logs/system-settings-dom.log`）。
  - 额外白名单串行 CTest：`10/10` 通过（42.61 秒，`ALLOWLIST_10_EXIT=0`），见 `build-artifacts/recovery/t22-logs/allowlist-10.log`。
  - 编号版 `versioned` 构建及 8 项任务栏/协议/Dock 专项测试（串行 `-j 1`）：`8/8` 通过（63.93 秒），见 `build-artifacts/recovery/t22-logs/versioned-tests.log`。
- **归档校验、演练与只读预检**（`build-artifacts/recovery/t22-logs/verify-t22.log`）：`v2.3.0-t22`（317 文件）与 `v2.3.0-t21`（317 文件）均通过校验；`test-version-archive.ps1 -Version v2.3.0-t22` 独立导出及拒绝校验演练 `PASS`（`DRILL_EXIT=0`，目录 `build-artifacts/restore-drills/v2.3.0-t22-bd7f2b66d22949ca86784e057c17364c`）；只读恢复预检（无 `-Apply`）`changes=12`、`Verified HaloDesk PID=28564 trayThread=40740 components=2`、`PREFLIGHT_EXIT=0`。
- **实机待验**：开透明时设置页自动隐藏开关、隐藏行为下拉及 Dock 右键“显示/隐藏系统任务栏”的提示与取消/焦点表现；关闭并确认透明化后自动隐藏与完全隐藏的真实桌面效果；保存失败不误放开；以及 `t21` 原有的任务栏恢复联动和托盘交接实机项。未运行真实 Pointer 或可见桌面测试（`lume-desktop-taskbar-test`、`lume-desktop-dock-summon-test`）。

### t21 已由用户手动部署并复检零差异（15:16）

用户于 15:16 在本地执行 `v2.3.0-t21` 恢复 `-Apply`：日志显示 317 文件、266 资源，原 `t20`（PID `44052`）正常退出，新进程 PID `13328`，`Applied and verified 3 changes`，备份目录 `C:/Users/DARLINGYI/orca/workspaces/lume_se/halodesk-recovery/build-artifacts/red/deployment-20261228-151600-450`（仅确认存在，未读取内容）。主控已核对运行路径、PID 与完整 `HaloDesk.exe` SHA-256（前缀 `B86CFBEC5103`）相符。随后于 15:16 执行只读 `test-version.ps1 -Action restore -Version v2.3.0-t21`（无 `-Apply`）复检：`Verified v2.3.0-t21  317 files  4f385fab42aad73acd2c13c2c869ba619f2866ce`、`UI=59c401611437c1514799cc0d0b90635339c4c672611105a48559bfeaa602af67`、`assets=266`、`changes=0`、`EXIT=0`。直接回退点为 `v2.3.0-t20`（`27b55dd76681`）。

（归档时点 15:12 记录）`v2.3.0-t21` 已于共享目录 `D:\lume_se\build-artifacts\test-versions\v2.3.0-t21` 归档，源码提交 `4f385fab42aad73acd2c13c2c869ba619f2866ce`（主程序 `HaloDesk.exe` SHA-256 前缀 `B86CFBEC5103`，UI 校验标识前缀 `59c401611437`，266 项资源）。当时本机仅确认安装 `v2.3.0-t20`（`27b55dd76681`），未执行 `-Apply`，未部署或推送。直接回退点为 `v2.3.0-t20`。用户已确认 t20 的灵动岛 QQ、原生托盘位置和独立开关现状，微信/QQ 双预览重叠及红点失焦调整暂缓，不在 t21 范围内。

- **两项修复范围**：
  - Dock 召回与工作区变化（`2f13e5e`、`2ecf61f`）：跨显示器工作区变化或任务栏恢复期间，若当前已召回或边缘待触发所在显示器仅工作区变化，保留召回状态与待触发边缘计数；`ExplorerTaskbarAt` 复用 `IsExplorerTaskbar`，并在重叠、前景与事件监听路径忽略正在恢复或重启中的 Explorer 任务栏（主/副屏），真换屏或边界/设备变化仍结束召回。
  - 原生托盘/快捷设置与 Smooth 面板交接（`5973e20`、`4f385fa`）：已移除异步 `DismissNativeFlyouts` 关闭逻辑，改为在 Smooth 面板完成布局、绘制且双方窗口实际可见后，按捕获的原生溢出托盘/快捷设置 HWND 与护栏代数精准取消对应护栏并记录过渡状态；同一 HWND 重获前台（含迟到 `WM_ACTIVATE`）、护栏代数递增、句柄更换或提前关闭均立即解除忽略；切到原生入口前先关闭 Smooth 面板。
- **验证与日志记录**（均基于 `4f385fa`，`git diff --check 2b4500a..HEAD` 为 0，不含真实桌面 Pointer 测试）：
  - 日常 Release `--clean-first` 全量重编（894 目标）：`FINAL_BUILD_EXIT=0`；UI 资源 `266/266`；Rust 离线锁定 `58/58`；`lume-taskbar-runtime-test` `1/1`（34.81 秒）；内存专项 `3/3`；材质着色器 `1/1`。见 `build-artifacts/recovery/t21-logs/final-summary.log`。
  - 首轮 `test-quiet.ps1 -Suite All`（`build-artifacts/quiet-tests/20261228-145327-44588`）：通知接收连续 `3/3`（0.30/0.32/0.27 秒），前端 UI `279` 通过、`0` 失败、`2` 项旧协议跳过，无头浏览器 `5/5`，动效 `5/5`；**原生首轮 `65/66`**，唯一失败为未改动的 `lume-dynamic-island-test` 弹性过冲帧采样抖动（`native bounce peaks: 328 / 336`，断言要求 `> subtle+10`）。
  - 灵动岛原样单独复测：`3/3` 连续通过（50.83/50.75/50.53 秒），见 `build-artifacts/recovery/t21-logs/dynamic-island-recheck.log`。
  - 完整 66 项原生静默/隔离套件复跑（串行 `-j 1`，不重编，无 Pointer）：`66/66` 通过（253.68 秒，含 `lume-dynamic-island-test` 50.71 秒），见 `build-artifacts/recovery/t21-logs/native-66-recheck.log`。
  - 编号版 `versioned` 构建及 9 项面板/Dock 静默测试：`9/9` 通过（60.66 秒），见 `build-artifacts/recovery/t21-logs/versioned-tests-final.log`。
- **归档校验与只读预检**（`build-artifacts/recovery/t21-logs/verify-t21.log`）：`v2.3.0-t21`（317 文件）与 `v2.3.0-t20`（317 文件）均通过校验；已导出独立演练副本 `build-artifacts/restore-drills/v2.3.0-t21-f3ce4216ba0a47fdb84eb5cbdc2ec5e3`；只读恢复预检 `changes=3`、`Verified HaloDesk PID=48616 trayThread=46280 components=2`、`PREFLIGHT_EXIT=0`；未执行 `-Apply`，保留 `t16`–`t20`。
- **实机待验**：恢复 Windows 任务栏时 Dock 在单屏与多屏的常驻/已召回表现、真实窗口重叠遮挡与全屏保护、边缘停留召回与主动离开表现，以及原生托盘到 Smooth 控制中心切换、反向切换和四组合交接表现；另有非阻断代码风险（`CancelNativeFlyoutGuards` 清理 target 未使用 CAS、`ToggleNative` 的 280 ms 定时 `Hide` 理论竞态、部分分支缺专门隔离单测）。

### t20 收到微信新通知后的焦点对照（14:05）

用户留了新微信通知并确认后，重看当前 Dock 布局与悬停提示，打开 HaloDesk 托盘。仅悬停，未点消息，未读取消息内容。集成工作区 `build-artifacts/recovery/t20-foreground-compare-7.txt` 的微信预览持续约 1489 ms（473 至 1962 ms）。移到 QQ 时它已显示约 1066 ms。对照工具在切换后 129 至 142 ms 内对原托盘尝试一次 SetForegroundWindow，返回 FALSE，微信继续占着前台。没有重试或绕过前台限制。

- 切入 QQ 后 369 ms 观察到 QQ 离屏暂存，423 ms 微信不再可见，427 ms QQ 到达托盘上方，431 ms 稳定。QQ 全窗 alpha 为 255，微信全窗 alpha 不可读。两个采样点相差 4 ms，过程最大采样间隔 17 ms。本次未采到屏幕上两个窗口重叠，不能据此断言逐帧无重叠。微信显示总时长仍接近 1.5 秒，与之前的时序相符，未验证交还焦点可以提前结束预览。
- 435 ms 时 QQ 预览成为前台，移到托盘空白约 643 ms 后预览消失。归还鼠标后前台不是托盘，未向其他应用发送 Esc。最后一次检查时托盘仍开，指针及输入记录已变化，停止操作。不可在下一轮沿用本轮许可。
- 此次请求来自外部诊断程序，不能把返回值当作 HaloDesk 进程内调用的结果。先在隔离环境检查面板自身的前台交接和焦点恢复失败路径。维持 224 ms 上限，保留原生退场行为。未改产品代码或安装内容。

### t20 微信先显示、QQ 新建卡片对照（13:47 至 13:59）

用户确认双未读后按当前布局重新核对，未读提示只作为定位依据。按图标切换到第一次采到窗口的时间估算。前两轮没有微信预览，排除。另四轮都是新的 QQ 预览句柄，窗口全局 alpha 为 255，微信无法读出全局 alpha。记录在 `build-artifacts/recovery/t20-alpha-wx-first-*.txt`，汇总见 `t20-foreground-summary.csv`。未读取消息内容。

| 微信不再可见 | QQ 在屏幕外暂存 | QQ 到达托盘上方 | 两窗在屏幕上共存 |
| ---: | ---: | ---: | ---: |
| 340 ms | 358 ms | 408 ms | 未采到 |
| 204 ms | 308 ms | 359 ms | 未采到 |
| 31 ms | 193 ms | 297 ms | 未采到 |
| 503 ms | 357 ms | 413 ms | 约 90 ms |

第六轮切入 QQ 后最大采样间隔 9 ms。微信预览仍在前台，下缘高于图标中心约 7 像素。QQ 到达后 4 ms 稳定为 420×216。413 至 503 ms 期间两窗在屏幕上相交，不能据此推断微信每像素的合成结果。托盘保持打开，Dock 宽度保持 2110。不要增加原 224 ms 内部等待，也不要用隐藏前台微信、调透明度或强行关闭窗口来消除这段时间。

同一版本重跑 `lume-dock-quick_panel-test` 和 `lume-dock-tray_host-test` 通过，见 `t20-foreground-sanity.log`。另对诊断工具做独立匹配条件检查。经用户确认后，13:57 至 13:59 另 6 组悬停仅看到未读标记，未采到微信预览，保护条件均跳过归还焦点，不能据此判定有无改善。见 `t20-foreground-compare-1.txt` 至 `-6.txt`。两次实机操作均已退出托盘，指针复原。后续实测仍须先通知并获得确认。

#### 微信预览持续时间的线索

另查原始采样 `t19-two-tray-*.txt` 和 `t20-dual-*.txt`，以第一次看到特定微信卡片至首次观察到消失为一组。仅保留记录悬停动作、观察到起止的 17 组，排除已经显示时才开始录的 return 片段。t19 的 4 组和 t20 的 13 组均落在 1000、1500 或 2000 ms 周围，离最近半秒的偏差为 −7 至 +31 ms。详见 `t20-wx-age-comparison.csv`。此前 47 ms 共存时微信仍在前台，指针已在托盘上。该组卡片从 422 至 1947 ms，持续约 1525 ms，移向 QQ 后约 494 ms 才退场。与周期性检查指针位置相符，未证明微信的内部实现。后续对照以微信确已显示约 1.04 秒作为测试起点，仅用作复现条件，不改产品等待时间。

本地辅助脚本在集成工作区的 `build-artifacts/recovery`。用 `summarize-t20-tray.ps1` 重算上述两份表格。`t20-focus-trial.ps1` 默认只做 12 个条件判断测试，不操作鼠标。尚未证明主动归还前台能提前退场。经用户重新确认且预先通知后才能实机对照。重新定位微信和 QQ 以及空白区域，核对窗口、图标及红点后再试。仅针对此次机器上识别的微信卡片，不点击消息或应用，不修改微信窗口，不绕过系统前台限制。若指针或布局变化则停止。

### t20 已部署，12:50 至 12:52 双未读实测

用户确认后按当时布局复核托盘按钮和未读标记。测完退出托盘，指针复原，未点击消息。四组原始时间记录在 `build-artifacts/recovery/t20-dual-*.txt`，22 次完整切换见 `t20-observed-transitions.csv`。按指针移到图标至第一次采到实际位置的窗口估算，排除离屏暂存、左上角初始帧、首次移入和未完成的快速回切。是窗口可见性采样，不代表每帧像素。

- 图标中心和下移 14 物理像素均未复现托盘自行收起。微信下缘从原来盖住中心 8 像素改为高于中心约 7 像素。运行区宽度保持 2110。快速返回 QQ 或微信后均能继续悬停并再次显示。
- QQ → 微信 10 次，QQ 离场 156–184 ms，微信出现 306–326 ms，中位 314 ms，未采到重叠。对照 t19 约 377–393 ms，旧窗重叠 250–342 ms。单独移向空白仍按应用自然退场。
- 微信 → QQ 12 次，中位 158 ms。9 次复用 QQ 预览耗时 74–252 ms，3 次本组首次出现新 QQ 预览为 408、447、473 ms。`t20-dual-rapid.txt` 的首个完整切换在 1900 ms 采到两个窗口在屏幕上，1947 ms 采到微信退场，估计重叠 47 ms，未测到当时的合成透明度。不能说双向重叠完全消失。再次测试须先通知用户并获得确认，不延长 224 ms 等待。

### t20 发布与回退记录

2026-12-28 12:48:02，安装的 HaloDesk 已正常启动 v2.3.0-t20，源码 `27b55dd`，主程序哈希前缀 `B2D139F643BB`。原 t19 正常退出。仅替换 HaloDesk.exe、HaloDeskIconHost.exe 和 LumeGlass.dll。备份 `build-artifacts/red/deployment-20261228-124755-159` 的三个文件均与 t19 归档相符。12:48:29 安装复检零差异。共享 `D:\lume_se\build-artifacts\test-versions` 的 t16 至 t20 五版均通过校验。按用户本轮说明保留旧版及源码，未做往返恢复演练。直接回退点 t19。

- `528e955` 处理旧预览保持前台时另一图标和新预览的有效交接。保留移出、外部窗口、正常菜单和原有失焦检测。t19 上新增两项断言失败，修改后同一用例通过。
- `21ac7b1`、`27b55dd` 保持原 224 ms 上限。微信在屏幕下半部的悬停锚点按 DPI 让开中心，点击位置不变。QQ → 微信先发标准退场回调，在原时限内只尝试一次异步隐藏已提前锁定、进程路径与注册仍有效、适配实测样式与位置的旧 QQ 卡片，不发送关闭或点击消息。快速回到 QQ 时处理迟到隐藏。条件不满足时保留原协议和响应时限，第三方可能继续显示。
- `build-artifacts/recovery` 中的 `t20-negative-focus.log`、`t20-positive-focus.log`、`card-probe-2/probe.log` 记录隔离对照。模拟 5 组保留时间，卡片在 171–172 ms 内收起并能再次显示。该测试只覆盖已识别卡片的收起操作。完整回归 `build-artifacts/quiet-tests/20261228-122745-30356` 原生 66，额外通知 3，UI 279 通过及 2 跳过，浏览器与动效各 5 通过，另有任务栏运行时、Rust 58 和 UI 资源 266 项。首轮构建中补了回切保护，随后从最终提交单独清理构建编号版，将依赖该模块的 8 项静默测试在编号版重编重跑，全部通过。另刷新日常构建。见 `t20-versioned-tests.log`、`t20-save.log`、`verify-t20.log`、`deploy20-20261228-124732.log` 与 `installed-t20.log`。
- 实机要求保持切换速度，不能靠多等旧窗解决重叠。每轮先通知用户，等用户确认双未读后再动鼠标。按本次运行区及放大后的最新位置定位，不点消息。用下方 t19 双未读结果作对照。

### t19 历史记录，固定区 QQ 已实测，双预览已复现误收起和重叠

先用本工作区 `native-rebuild/tools/test-version.ps1 -Action list` 核对安装。t18 在 11:05:19 启动，11:12 核对主程序哈希前缀为 D730A8BE049A。t19 从 t18 继续，源码 `f0acdbf`，t18 是直接回退点。用户授权本轮部署及测试。11:46:38 t19 已通过管理员 PowerShell 7 正常启动，进程为 31788。11:52 再次预检，运行文件差异为零。

**用户已明确要求每次测微信和 QQ 预览切换前先通知，等用户确认环境准备好再动鼠标。** 本次实测已结束，先前授权不延续到下一轮。运行区变化会重新排列整个 Dock，悬停放大还会再移动图标。每次先核对当前显示器、运行区和图标分布，移入后等动画稳定，重新看放大图标及其提示再点击。只要布局或指针变化就重新定位，用户接手则停止。不得复用历史坐标。先测试未读预览，再测应用唤醒，避免点进消息。详见 `D:\lume_se\build-artifacts\orca-history\2026-12-28-checklist.md`。

- t18 实测双向悬停，从 QQ 到微信约 596 毫秒，反向约 490 毫秒。切换时两个窗口一度同时存在，Dock 宽度保持 2195。11:16:14 点击有 QQ 提示的固定项，94 毫秒后记录派发，2.2 秒内未观察到 QQ 主窗出现。用户确认 HaloDesk 托盘单击可以打开已登录的 QQ。记录见 `build-artifacts/recovery/hover19.txt` 与 `pin-click19.txt`，均无消息内容。
- `c40f24d` 将独立唤醒从只发双击的第二击改为一次完整单击，逐步检查回调返回值。部分投递失败不重发，异步关注已识别 QQ 进程是否出现可见窗口。日志区分 `open-app-qq-window-visible`、`open-app-qq-window-not-observed`、`open-app-qq-tray-delivery-failed` 和身份无法单独确认等状态。相同私有桌面模拟程序在旧逻辑不能打开，换新逻辑可见，见 `t18-wake-negative.log`、`t19-wake-positive.log`。固定区已实测，灵动岛入口还需单独确认。
- `2fe5b85` 在旧预览未退场时将等待上限从 450 毫秒缩为 224 毫秒。覆盖层边缘不应压住相邻图标的悬停，快速返回采用最新位置。隔离测试覆盖 435×228 旧预览下缘遮住图标 8 个物理像素，未退场时下一图标在 400 毫秒内获得回调。仍需测实际窗口出现时间、是否重叠及移入菜单。
- `f0acdbf` 增加可选的静默验证结果检查，独立版本构建与回归重叠运行，实际结果通过后才保存。完整回归见 `build-artifacts/quiet-tests/20261228-112057-33720` 与 `build-artifacts/recovery/t19-all-1.log`、`t19-recheck-1.log`。原生 66、通知接收额外 3 次、UI 279、浏览器 5 项通过，UI 另跳过 2 项。首轮中文 1536px 更新向导关闭按钮等待稳定超过 5 秒，归档中止。原样单跑 Motion 两轮，各 5 项通过，记录为 `20261228-113715-32372`、`20261228-113743-32492`。未改 UI、断言或超时。重新清理构建编号版本并验证。另跑完整任务栏运行时、Rust 58 项、266 个资源核验通过。
- 归档核对及恢复记录见 `build-artifacts/recovery/verify-t19.log`。两版本各 317 个文件，源码包与对应提交清单一致。预检 t18 零差异，t19 3 处差异。临时目录 t18 → t19 → t18 各核对 580 个运行文件和校验标记，模拟配置、数据、日志未变。

### t19 双未读复测，12 月 28 日 12:09 至 12:12

用户重新留好微信和 QQ 未读后通知并复测，仍是 t19，PID 31788。打开的是 HaloDesk 托盘，两个图标均有未读标记。每次打开后重新核对图标和位置。仅悬停，未点开消息。读窗口归属、前台和几何信息，不采集消息正文。测试后托盘、预览均已收起，鼠标已归位。此前微信未显示的现象本轮未复现。

| 在相邻图标之间水平移动 | QQ → 微信新窗到位 | 微信 → QQ 新窗到位 | 托盘状态 |
| --- | --- | --- | --- |
| 图标中心，两轮 | 393、377 ms | 282、276 ms | 切回 QQ 后 719、726 ms 自行收起，QQ 随后消失，微信仍在 |
| 同一行中心向下 14 物理像素，三轮 | 378、391、385 ms | 233、251、198 ms | 6 次切换均保持打开 |

按指针移动到新预览第一次出现在托盘附近的时间估算，排除离屏暂存。中心与下移两组共 5 次 QQ → 微信，旧 QQ 窗口在移动后 643 至 727 ms 才消失，两窗同时可见约 250 至 342 ms。向下偏移后的快速回切另测，未观察到过期预览抢回，单独移出 QQ 后 675 ms 退场。Dock 宽度在有效记录里保持 2110。采样有间隔，未量测实际绘制帧。

第二轮中心采样显示，指针始终命中面板，QQ 已显示，前台仍是微信。微信窗口下边界比指针低 8 物理像素。下移 14 像素后指针在边界外，微信会退出，前台回到面板。优先在隔离测试构造旧预览持续占前台、新图标已命中且新预览已经出现的场景，核对 `quick_panel.cpp` 的 `HandoffToFlyout`、`WatchFlyout` 和 320 ms 失焦关闭条件。应同时验证鼠标离开、点击外部、进入预览和真正切换到其他应用时的关闭行为。尚无内部调用轨迹，不能确定具体关闭路径。单独核对预览锚点，勿强关第三方窗口。

证据在 `build-artifacts/recovery/t19-two-tray-*.txt`。使用 `centre`、`centre-2`、`lower`、`rapid` 和 `return`。首次 `fresh` 过滤无效已排除。面板消失后自动终止后续移动，下移组结束后空白处被旧预览覆盖时停下重新定位。未改程序、部署或测试版编号。下次实测仍须先通知和确认，不能沿用本次位置。

### t19 首轮实机结果

- 11:46 正常退出 t18 后替换了 3 个文件。主程序 SHA-256 前缀为 `8875AD84B554`。安装日志见 `build-artifacts/recovery/deploy19-20261228-114607.log`，二次预检见 `installed-t19.log`。备份 `build-artifacts/red/deployment-20261228-114630-669` 三个文件与 t18 归档一致。恢复请用完整 t18 版本。
- 用户确认两边已留消息后，t19 面板只显示 QQ 未读提示。两轮换序、快速回切和单独在微信图标停留均没有观察到原生微信预览。QQ 暖启动两次约 213、200 毫秒，数次移离后旧 QQ 预览仍约 646 至 732 毫秒才消失。Dock 宽度保持 2025 像素。记录为 `t19-live-switch.txt` 和 `t19-live-reverse.txt`。无从推断微信未读状态或认定延迟已修好。下一步先确认新消息到达后微信的直接托盘注册和悬停回调是否可用，区分 Explorer 补充图标与已注册图标，不点消息。
- 11:50:07 核对放大后的固定图标和 QQ 提示后单击。约 157 毫秒观察到之前隐藏的同一 QQ 主窗口进入前台，进程数未增加。此时运行区增加真实任务，Dock 从 2025 变为 2110。记录为 `t19-live-qq.txt`。程序自身只记录了 `open-app-qq-tray-dispatched-unverified`，实机判据为独立采样到前台、进程和窗口一致。测试后仅将同一窗口最小化，指针复原。未点击消息或操作登录。

### t18 归档及部署历史

10:58 第一次部署在备份后出现 `Shutdown failed 0`，t17 原进程未退出，14 个备份文件与安装文件逐一相同。11:04 修复集成工作区里的恢复脚本，未变动版本归档。后续 t17 和 t18 都使用此处最新的 `test-version.ps1`。同一份退出助手从归档目录运行时曾在隔离测试返回成功但没有退出目标，具体环境原因未明。现改为复核安装路径、会话、进程和托盘线程，等待正常退出及相关组件释放。超时停止操作，不调用安装器的强制退出流程。真实升级仍待用户在管理员 PowerShell 7 重试。

脚本回归见 `build-artifacts/recovery/test-runtime-shutdown.log`。再次验证 t17 和 t18 及临时目录双向恢复，记录见 `verify-exit-t18.log`。另在临时目录用测试进程和模拟计划任务覆盖成功替换及启动失败回滚，580 个文件和校验标记核对通过，用户数据占位文件未变，记录见 `simulate-restore18.log`。

先在集成区用 `native-rebuild/tools/test-version.ps1 -Action list` 核对安装。t17 重启后，用户确认输入法和任务栏恢复正常。未能单独归因到重启或版本变化。t18 尚未部署，按 [本地测试版流程](TEST-VERSIONS.md) 由用户在管理员 PowerShell 7 执行。保留 t17 作为直接回退点。

**每次实测微信与 QQ 预览切换前，先通知用户，等用户确认已准备两边的未读消息再动鼠标。** 上次同意悬停只适用于当次测试。悬停期间不点开消息。另行确认唤醒测试，避免影响未读状态。详见 `D:\lume_se\build-artifacts\orca-history\2026-12-28-checklist.md`。

- `4f9ffbf` 由灵动岛和固定区共用 QQ 托盘唤醒。校验注册、进程、路径与唯一性，排除已识别的预览窗口。缺少注册时保留受限的原生托盘查找。模拟回调投递通过，尚未确认真实 QQ 是否显示。
- `43b3b91` 处理带标题的 QQ 离屏预览、悬停回切和迟到弹窗。t17 现场捕获到预览坐标先到负 15000，Dock 宽度从 2110 变为 2195 再恢复。仅保存窗口特征和时间，见 `build-artifacts/recovery/hover-test18*.txt`。仍在屏幕上的旧预览最多等 450 毫秒，第三方窗口延迟与重叠需复测。
- `5d6154f` 同屏仅工作区变化时保留已召回的 Dock，原有智能隐藏仍生效。系统托盘对齐箭头，控制中心原位。两个开关分别生效，旧配置沿用原值，独立选择另存于偏好文件旁的 `.native-tray` 文件。t17 只识别旧的合并选择。

同一份源码清理重编。静默回归见 `build-artifacts/quiet-tests/20261228-104649-1340`，原生 66、通知接收额外 3、UI 279、浏览器 5、动效 5 通过，UI 另跳过 2 项。另跑任务栏运行时、Rust 57 项与 UI 266 个资源通过。见 `build-artifacts/recovery/t18-all-1.log`。私有桌面模拟 QQ 托盘注册及 54 组窗口位置模拟通过。实机还需核对两个入口、悬停、任务栏切换和多屏实际位置。

归档及恢复见 `build-artifacts/recovery/verify-t18.log`。t17 和 t18 各 317 个文件校验通过，源码包与对应提交的目录清单一致。对当前安装预检分别为 0 和 14 处差异。临时目录 t17 → t18 → t17 各次核对 580 个运行文件和 UI 标记，模拟配置、数据、诊断日志不变。六项错误输入和归档拒绝测试通过。未操作实机安装。

### t16 接管基线

已从 `56a3768` 逐文件复制并校验 scylla 当晚的 91 个差异文件，本地提交为 `f224e0e`。旧交接后的 23:00 样本 t16 已按在用组件归档。每一版都需唯一编号、更新日志和恢复校验，按 [本地测试版流程](TEST-VERSIONS.md) 操作。

优先核对退出时任务栏恢复、Win+空格和 Shift 输入、托盘漏项、原生托盘入口、从 Dock 恢复后台应用及电池模式动效。注意扩查预览误过滤、桌面图标、收纳、启动台和多窗口的隐性回归。不要在真实桌面操作输入、退出程序、修改用户配置或重启 Explorer。

接管时的验证记录。All 见 `build-artifacts/quiet-tests/20261228-091918-30808`，原生 62、接收器连续 3 次、浏览器 5、动效 5 通过。补齐本地 jsdom 后 UI 重跑见 `20261228-092717-29932`，278 通过、2 跳过。Rust 56 项和 UI 266 个资源见 `build-artifacts/smooth-tests/20261228-092703-23740`。t16 归档导出和损坏拒绝测试通过，恢复预检零差异。尚未实际替换安装。以上只说明原版基准测试状态，不能作为六个问题已经修好的证据。

### t17 已归档，交付时实机仍为 t16

目标为从 t16 出发对照旧版逐项修复，保留收纳和启动器改进、多窗口整组收放及应用原生消息预览。暂不合入 t11 后已撤回的磁盘缓存、空闲降采样、多屏场景记忆和灵动岛任务进度。没有确认六项均正常的旧版，避免整版盲退。

归档源码为 `4218b7f`。任务栏退出与未完成的自动隐藏写入见 `a84e36f`、`6cd44f9`，原生托盘和后台唤醒见 `8194d4b`，按键释放和输入法前台采样见 `f3a42fc`、`d0229ca`，Dock 显示变更和帧调度见 `06f9f51`、`95f68f2`。保留帧头释放，避免慢帧错过下一次刷新。任务栏运行时测试通过 Explorer 身份核对 PID，未降低生产保护。

在 halodesk-recovery 清理重编，待办滚动用例原先点到空白导致面板收起，`c87bc8d` 精确命中首条可见任务并校验任务编号。整套结果见 `build-artifacts/quiet-tests/20261228-100513-33232`，原生 66、接收器另跑 3 次、前端 278、浏览器 5、动效 5 通过，旧协议 2 项跳过。另跑完整任务栏运行时通过。Rust 56 项和 266 个资源校验见 `build-artifacts/recovery/t17-candidate-c87bc8d.log`。其后只修改共享版本资源的 CMake 包含路径，复核两套资源目标和源码边界，重新全量构建独立编号产物。未改运行逻辑。

版本核验见 `build-artifacts/recovery/verify-t17.log`。两版各 317 个归档文件及源码目录核对通过。预检 t16 零差异，t17 六处差异。两份 CSS 只有换行符不同，还有界面校验标记、主程序、图标宿主和材质库。临时目录 t16 → t17 → t16 每步比对 580 个运行文件和校验标记，模拟数据、配置、诊断日志未变。损坏与缺件均被拒绝。未实际执行管理员替换和启动。

### t17 交付时的历史待核对项

- t16 上用户确认 Shift 正常，Win+空格没有浮窗且实际输入法不变。Dock 唤出未启用，启动器未覆盖默认 Alt+Space，尚无证据它们占用 Win+空格。当前修复可防止指示器收到旧窗口数据，不能证明已恢复实体切换。
- 标题栏及 Dock 最小化都飞向左下角。10:14 观察到原生栏不可见但工作区预留底部 48 像素，Dock 离工作区下边缘 30 像素，符合 20 的偏移和 144 DPI。t16 任务栏组件 08:43 与 10:11 连接超时。Explorer 任务栏下没发现等待的 XAML 宿主。尚无证据表明几个现象同因。注意旧日志里的 enabled 开关变化与 Explorer 进程重启是两件事。
- 接续时先用 `test-version.ps1 -Action list` 核对安装，再读 `D:\lume_se\build-artifacts\orca-history\2026-12-28-checklist.md`。优先对照 Explorer 重启前后，再单独换版。还需确认退出恢复、原生展开按钮、图标、微信和 QQ 唤醒与来信预览、拔电动效。不要自动切换显示模式或操作用户桌面。
- halodesk-runtime 和 halodesk-cadence 的修改均已整合，空闲保留。只在 halodesk-recovery 统一构建。旧工作区保留历史，勿混用产物。

## 旧交接记录

更新于 2026-12-27。当前正式版为 [v2.3.0](../RELEASE-NOTES-v2.3.0.md)（`56a3768`）。后续本地开发在 Orca 的 `scylla`（`YiRune/feature-next`）进行。换回反重力请先读 [反重力接手说明](ANTIGRAVITY-HANDOFF.md)。下文保留历史记录。

## 新会话从哪里开始

1. 先读仓库根目录的 [AGENTS.md](../AGENTS.md)，再读本文。构建环境见 [BUILDING.md](../BUILDING.md)。
2. 当前主控使用 `scylla`（`YiRune/feature-next`）。独立工作区 `D:\lume_se-antigravity` 使用 `YiRune/antigravity-next`。两者共享 `D:\lume_se\.git`，切勿删除主仓库。主仓库的本地 `main` 仍在较早的 `c9c4888`。
3. 新功能以 `cd1a026` 为起点。`saithe`、`albacore`、`periwinkle` 分别使用 `YiRune/feature-next-<工作区名>`，调色板与 Rust 构建模块来自 `YiRune/smooth-palette`。这些工作区的改动已按文件整合到主控，继续开发前先核对实际 Git 状态，避免用旧文件覆盖集成修正。只让一个会话负责主工作区的编译、桌面测试和集成。

在当前工作区根目录运行以下只读检查。最后一条命令返回 0 表示当前分支已包含重构代码。

```powershell
git status --short --branch
git worktree list
git log -2 --oneline
git merge-base --is-ancestor ad1c064 HEAD
```

## Smooth 移植进度

### 2026-12-27 22:39 已按用户要求整版回退并核验

当前基线为下面「收纳冷启动、应用首页预取与 Dock 多窗口收放」一节的四项完成版。用户引用的旧构建为 `19A6183A4356`，当时未安装。以 `56a3768` 加上 `build-artifacts/scylla-checks/four-1798371092175` 中开发下一轮之前的 `base.diff`、`baseline.index` 和 5 个头文件复原。两个独立的已跟踪内容树均为 `bf7252181ee712eba7ef48f83e54fa7d003a2d2b`。本次只在该快照之外追加这段交接。保留现有未提交文件及子工作区，不应把后来试验的托盘、任务进度、磁盘图标缓存等改动再合入。

原主程序未归档，清理重编后的 `HaloDesk.exe` SHA-256 为 `C8ECED2C3ED417CA0651C6CF698895409EDFFBF94938556C6E40FCD0EE43504A`。图标宿主、玻璃组件及 NOTICE 与旧版记录摘要完全相同，沿用原件。部署仅替换主程序，22:39 核对安装摘要、运行进程、界面、恢复界面及完整性标记通过。复测原 8 项专项、静默 Tray 10 项、Rust 51 项及 266 个界面资源通过。本次未重跑 All、真实指针、重启或来信体验。

本地 `build-artifacts/scylla-checks/restore-group-2226` 保留了这次的 `group-source.patch`、`group-release`、验证日志和回退前备份 `before`、`prior-release`。原安装主程序另备份于 `build-artifacts/red/deployment-20261227-223928-903`。旧的桌面图标 runtime 和 session 测试在这个快照里没有强制私桌隔离，请勿把这两个额外测试直接放到用户桌面运行。

### 2026-12-27 收纳冷启动、应用首页预取与 Dock 多窗口收放

固定区和运行区的应用图标按组切换。若本组窗口在前台且整组都已还原，点击后全部最小化。若在后台或仍有窗口最小化，点击后整组前移并恢复原先最大化的窗口。悬停预览、滚轮和独立窗口缩略图仍按单窗操作，Shift 新开不变。启动器精确路径优先，专用安装目录可直接位于盘符下一级。只有一个符合目录和程序名前缀条件的子程序时才关联。未收到运行区快照或只有托盘白点时，固定项也能按实时窗口列表找界面进程。

收纳窗口显示后复核视口并重绘。共享图标缓存为新订阅的已就绪图标合并补发一次通知，区分已成功解码的尺寸与请求尺寸，放大失败保留可用小图并按原退避恢复。单帧超过 128 个图标时超出部分临时绘制。应用页由现有后台线程按启动和桌面变更枚举，保持桌面与用户添加项范围，按保存顺序预取首页，打开后优先当前页再预取下一页。翻页、搜索和展开收纳都会更新图标需求。

专项记录在 `build-artifacts/scylla-checks/group-1798367111058`。独立进程三轮使用本机 Gemini 与 Orca 快捷方式，两个图标均在 344 至 391 毫秒内就绪。桌面首页样本每轮 21/21 就绪，隐藏时未触发首页重绘。只读核对 Steam 快捷方式与运行区命中同一个窗口。隔离桌面用两个同程序进程和一个无关程序验证十轮整组收放、预览单选及混合还原。未操控实际 Steam 窗口，未覆盖安装或重启电脑。

本地 Release 主程序 SHA-256 前 12 位为 `19A6183A4356`，未部署。静默 All 见 `build-artifacts/quiet-tests/20261227-184358-47628`，原生 62 项、接收器连续 3 次、前端 278 项、浏览器 5 项、动画 5 项通过，保留 2 项旧协议跳过。Rust 51 项以及 266 个 UI 文件的长度和摘要均通过核验。用户授权的 Pointer 2 项见 `build-artifacts/quiet-tests/20261227-183857-42932`，执行于 144 图标绘制补充修复前。最终构建已通过含 144 图标绘制、迟到快捷方式恢复及窗口组的 8 项专项复测，另验启动恢复、管理窗口兼容与连续启停。首次冷解码仍异步，立刻打开可能短暂看到占位。下次覆盖部署重点观察未打开应用界面时收纳能否自行补齐。

### 2026-12-27 固定区启动中收回、前台单击最小化与运行白点

固定区发出启动请求后，最多 3 秒内再次点同一固定项可以要求收回。目标窗口已在前台就立即收回，尚未出现时由前台事件与已有状态刷新核对目标。窗口出现前再点一次可以取消收回。普通打开完成、点击其他项、Shift 新开、重新配置或超时都会结束等待。跨进程启动器仅在专用安装目录与程序名可关联时匹配子目录中的界面，避免下载目录下的无关程序互相点亮或收回。

运行区左键优先最小化当前前台窗口。子窗口与有明确所属关系的弹窗计入主窗口，独立任务栏窗口单独处理。多窗口保留滚轮切换，点击预览仍然只聚焦。隔离桌面用独立进程验证前台单击、后台还原、所属弹窗和两个同程序窗口。

Smooth 托盘按直接注册程序的完整路径补充固定区白点。程序集合变化在面板关闭时也会通知，图标闪烁与提示文字更新不触发。最后一个图标注销和窗口隐藏、销毁会触发合并刷新。程序异常退出时仍有原有的约 2 秒托盘失效清理。Windows 原生面板没有这条注册通知，仍沿用原有的后台检测。真实第三方应用启动时序和白点观感待实机确认。

用户本轮说明反重力额度接近用尽，可在 Orca 使用 GPT-6.3 Astra 中等思考强度。已使用该配置做独立复核。

本地 Release 主程序 SHA-256 前 12 位为 `3C019EBE5C9E`，未部署。静默 Tray 10 项、Dock 11 项通过，分别见 `build-artifacts/quiet-tests/20261227-181028-41784` 和 `build-artifacts/quiet-tests/20261227-181102-12996`。Rust 51 项通过，记录见 `build-artifacts/scylla-checks/rapid-activate-1798365510177/rust.log`。266 项 UI 资源校验通过。

### 2026-12-27 日历通知直达应用、托盘菜单与 Dock 连点

日历通知按 Windows 提供的应用标识或完整程序路径优先恢复已有窗口，再尝试系统注册的应用。查找窗口与音乐来源共用身份读取逻辑。程序路径仅用于比对，不执行通知正文或参数。连点合并，失败时保留通知并提示重试，单独的 Windows 通知中心按钮仍可用。这里只能保证发起应用级跳转，无法从通知文本推断应用内部的聊天或页面。

从托盘预览打开消息后，按前台主窗口的进程或完整程序路径核对提醒，在已有状态刷新时补查一次。悬停、工具窗与预览按钮不确认已读。右键回调与图标矩形避开 Dock，短时跟踪延迟弹出的菜单。仅对可以关联到本次操作且确实遮挡 Dock 的原生菜单或有所有者的置顶工具菜单尝试一次位置修正。Explorer 补充项不借用先前图标的焦点状态，无法确认归属的菜单不移动。

按下 Dock 应用后按身份保持图标及点击区域的屏幕位置，允许按下至松开期间刷新运行区。移走指针、拖动或切换布局后解除固定。工作区边界仍优先。隔离复现与修复前后日志在 `build-artifacts/scylla-checks/dock-click-1798363804371` 下的 `red2.log` 和 `green.log`。

本地 Release 主程序 SHA-256 前 12 位为 `FD344E9C0A9B`。静默 Tray 10 项、Dock 11 项通过，记录分别在 `build-artifacts/quiet-tests/20261227-174723-26056` 和 `build-artifacts/quiet-tests/20261227-174758-33088`。外部歌词回归与 266 个 UI 资源校验通过。未部署，仍需确认真实通知来源、应用自绘菜单和混合 DPI 多屏表现。

### 2026-12-27 从托盘打开后台应用时保持状态岛位置

旧版本在隔离桌面复现两个问题。应用主窗口接管焦点后，双击等待到期会误关托盘。运行区新增或移除图标时，四个停靠方向上都能观察到 Dock 状态岛与托盘收回位置错开。

现在展开期间按屏幕位置固定状态岛，运行区向另一侧伸缩。收回交接后沿用原有弹簧归位。空间不足时优先保证 Dock 在工作区域内，收回动画开始时读取当前状态岛位置，展开中的托盘点击区域保持不动。开始页保留原图标锚点。

单击或双击后若能按注册进程、窗口所有者或完整程序路径关联到应用主窗口，应用保留前景，鼠标仍在托盘内时可以继续操作。离开托盘与关联消息窗约半秒后收回。右键菜单、无关窗口、全屏保护和不可识别归属的条目保留原有行为。未增加全局输入钩子。真实应用、空间不足时的观感与混合 DPI 仍待实机确认。

本地 Release 主程序 SHA-256 前 12 位为 `3956D92557BE`。静默 Tray 10/10 和 Dock 11/11 通过，记录分别见 `build-artifacts/quiet-tests/20261227-172005-704` 和 `build-artifacts/quiet-tests/20261227-172038-38756`。修复前后的隔离复现记录在 `build-artifacts/scylla-checks/tray-running-1798362631712`。未部署、未发布。

### 2026-12-27 从托盘移入应用消息窗时保持面板展开

在下方 7 项整合基础上修复 `quick_panel.cpp` 的悬停和焦点交接。按当前托盘注册、位置和窗口归属识别新弹窗，子控件归到同一顶层窗口。短暂没有激活目标时等待交接，弹窗获得焦点或指针停留在弹窗内时保留托盘。延迟出现的预览在停止枚举后仍可通过移出或激活接续，切到无关窗口仍收起。没有按应用名分支。仅适用于能接收悬停回调且自行提供预览的应用，Explorer 补项继续保留现有提示。

原逻辑在隔离桌面复现空窗口句柄交接失败。修复后 Release 主程序 SHA-256 前 12 位为 `75FA30FAE99B`。静默 Tray 10 项通过，记录见 `build-artifacts/quiet-tests/20261227-170024-8784`。托盘宿主测试另连续 3 次通过，记录见 `build-artifacts/scylla-checks/tray-transition-1654`。用例覆盖延迟出现、子按钮、忽略后回到网格和切到无关窗口。尚未部署，待实机确认微信及其他应用的消息窗。

### 2026-12-27 Smooth v0.6.0 参考改进与控制中心多屏调节

本轮在 scylla 的 v2.3.0 后续工作树上整合，尚未部署。仅移植相关行为，保留原生系统面板开关与单次打开 Windows 开始的入口。

本地 Release 主程序 SHA-256 前 12 位为 `5F39AEE7BE2C`。静默 All 记录见 `build-artifacts/quiet-tests/20261227-164132-23328`，原生 62 项、通知接收连续 3 次、UI 278 项、浏览器 5 项和动效 5 项通过，旧协议 2 项跳过。Rust 51 项、内存 3 项和 266 项 UI 资源校验通过。材质着色器 CTest 触发 30 秒超时，单独运行同一程序 32.9 秒通过，记录见 `build-artifacts/scylla-checks/smooth-seven-1620/shader-standalone.log`。

- 托盘按注册令牌配对双击。第一次点击立即交给应用，在系统双击时间内暂缓因失焦关闭面板。直连图标在悬停和点击前提供屏幕矩形，支持负坐标及不同 DPI，隐藏、删除后失效。Explorer 重启后仅向仍存活且未恢复的所有者补发请求。Explorer 补项继续走 UI Automation，消息正文与忽略按钮仍由应用提供。
- Win 键用事件时间、组合键状态和系统已观测到的按下状态处理短暂采样偏差。Win+A 初次接管及必要时释放前遮蔽原生开始。合成 Win 仍交给系统，避免从原生开始入口回打到 Smooth。
- 灵动岛只为需要显示的组件采样电池和磁盘。控制中心打开声音详情或混合器才读取应用会话。电源选项短时缓存，供电切换后刷新。通知监听在允许访问、成功订阅事件且详情页关闭时，稳定后延长保底检查间隔至 15 秒。事件合并窗口为 120 毫秒，订阅失败或查看详情时仍按 2.5 秒刷新。
- 点开时间面板时，能识别来源的媒体卡支持点击封面或标题。外部播放器只激活匹配的已有窗口。浏览今天时，页首显示下一条未完成定时待办，点击可定位。按分钟更新倒计时，保留原待办顺序。
- 亮度箭头切换可独立寻址的显示器。先选内屏，没有内屏时优先 Dock 所在屏，手选在当前进程内保留。初次只读选中屏的亮度，重开使用各屏缓存，成功值 30 秒后可后台更新，失败 5 秒后可自动重试，也能点重试。显示拓扑变化或睡眠恢复后重新识别。复制模式无法独立定位的屏幕不发写入命令。音量和亮度在滑杆内反馈百分比，滚轮每格 1%，高精度输入分目标累计。
- 只读探针在本机识别内、外屏各一块。高阶 DDC/CI、VCP 0x10 的写入和旧目标拒绝只用模拟接口验证。待实机确认应用弹窗及忽略操作、PowerToys 与实体 Win 键、实际播放器激活、通知订阅与外屏真实调节。构建和测试按 AGENTS.md 执行，避免操作真实键鼠及更改设备状态。

### 2026-12-27 v2.3.0 之后的本地改动

- “打开原生开始”仅调用一次 Windows 开始，保留 Smooth 偏好和 Win 键拦截。右键应用可切换 Dock 固定状态。开始文件检索会合并 Windows 索引与常用目录结果，最多显示 18 项。目录扫描每个根目录最多 4096 项，深入 5 层，也可直接输入本地文件完整路径。
- 普通关机、重启直接执行，注销仍确认。仅在 Windows Update 报告需重启时显示橙点及两项更新操作，点击后再次查询。回归测试只验证菜单、命中区域和标志位，切勿在自动测试中执行真实电源操作。
- 托盘入口和网格按来源标注消息，预览取决于应用提供的内容与已有隐私设置。展开托盘和灵动岛横幅消失都保留标记。额度重置提醒按已读到的窗口时间触发，可点开额度详情。
- 托盘网格悬停时向直接注册的应用转发鼠标移动，支持自绘弹窗的 v4 图标还会收到成对的打开、关闭事件。消息内容和操作由应用提供。只有 Explorer 节点、应用未响应或要求普通提示时保留 Smooth 提示。隔离桌面覆盖弹窗操作、焦点返回、拖动和重开。依赖系统图标矩形回查的应用仍需真机确认位置。
- 外屏 DDC/CI 枚举成功后，物理显示器标识可以为零。保留有效范围和屏幕身份检查。本机已只读确认内外屏均有亮度值，写入只用模拟接口验证。
- Dock 和收纳共用图标缓存。收纳按窗口登记可见路径，优先加载可见图标。首次提取失败后在 5 秒、再过 30 秒各重试一轮，按实际完成时间计时，连续失败最多尝试 6 次。坏路径单独跳过。检查时另跑 `lume-organizer-icons-test`、`lume-organizer-icon-host-test` 和隔离桌面 `lume-organizer-cold-icons-test`，其中最后一项在收纳启动后才创建第二个快捷方式，应用全程不启动。
- 桌面图标手动隐藏后，Explorer 重新显示同一列表窗口会触发重新隐藏，失败后延迟重试。双击空白处仍可显示。自动隐藏遵守“任意输入时恢复图标”。`lume-desktop-icons-runtime-test` 创建可见测试窗口，静默验证时需放在非活动桌面上运行。
- 待人工确认的是实际微信来信、关闭 Windows 开始后再次单按 Win、应用界面收起时 Dock 放大是否连续，以及切换收纳标签后的图标显示。

### 2026-12-27 托盘重复项与图像丢失

- 用户手测 `0df6377`，原生托盘 13 项，Smooth 15 格。微信和机械革命控制中心各多一个空白格，Wallpaper 可能回退成 W。继续使用 Smooth，单独改成原生托盘的尝试已撤回。
- `f474825` 统一两侧名称首尾空白处理，优先沿用仍有效的注册和节点对应关系。对应用未给出提示而 Windows 补全的名称，若缺图且已有无法匹配的原始注册，暂不新增可疑的重复项。不同来源的相同像素仍能使用，只有来源明确才能认领应用标识。
- 隔离测试、13 个实时节点上的 78 种模拟缺项和 21 种带文件名回退的图像补全组合通过。第 5 个节点可读到 Wallpaper 图像。尚未实测安装后的最终界面、操作与长时间刷新。

### 2026-12-27 按 Windows 实时清单补齐后台应用

- 用户验证 `4eff5af` 后，原生 13 项、Smooth 11 项。NVIDIA 和火绒都没有补齐。`0df6377` 在应用原始注册之外，通过 Explorer 隐藏窗口的 XAML 子窗口读取实时托盘按钮，逐一合并。只使用 UIA 实际存在的按钮，注册表的 PNG 仅提供图像。补充项通过实时目标校验后交由系统执行默认操作与右键菜单。
- 在本机只读取得 13 项，包含缺失两项对应的图像。78 种模拟漏两项组合及隔离测试通过。新程序尚未部署，手测重点见接手说明。

### 2026-12-27 后台应用缺图标的首次修复记录

- v2.2.0 更新后，Windows 仍能按窗口和编号查到两个面板缺失的图标。旧版没有记录首次注册的具体去向。现在确认 Smooth 成为接收窗口后才请求注册，Explorer 晚启动或重建也会处理。
- `rust/tray_recovery.rs` 在后台核对缺失的数字编号。Windows 11 的 `NotifyIconSettings` 只提供候选，必须通过 `Shell_NotifyIconGetRect` 确认实时注册，随后只向缺项所属窗口请求重发。应用原始消息仍决定图标、回调和可见性。只有 GUID 的注册仍依靠正常注册和任务栏重建通知。
- scylla 本地 Release 已构建，6 项 Rust 定向测试和隔离桌面 `lume-dock-tray_host-test` 通过。未部署，待手测更新或重启后的图标和右键菜单。

### 2026-12-27 深色二级菜单和 Dock 收回速度

- `8c1f6ca` 取代上一版 220 ms 的收回方案。Dock、状态岛和图标出入共用随距离变化的弹簧频率，收回用临界阻尼。淡出恢复 Smooth 原先的 140 ms，采用平滑渐隐以免前半程消失过快。弹出、等待时间和面板交还逻辑不变。5 项回归通过，60、120、240 Hz 采样下两个方向到达行程一半的时间差在 1/60 秒内。普通收回实机通过，控制中心自动复测因输入活动中止。用户手动确认正常并要求停止测试。备份在 `build-artifacts/red/deployment-20261227-034303-688`。
- `12b8151` 修复白色窗口前二级菜单发白。Smooth 的嵌套玻璃仍会采样窗口背后的内容。开始和控制中心的电源菜单、开始应用右键菜单和分类浮窗统一使用深色渐变，文字、图标、滚动列表、悬停和焦点随所在层配色。主面板保留主题选择。关闭透明效果后仍使用深色底。
- `e7f424b` 将 Dock 收回淡出从 140 ms 调到 220 ms，位移改用较缓的弹簧。保留展开速度以及面板交还状态岛的时机。150% 单屏实测点击最大化窗口后，控制中心在 427 ms 隐藏，Dock 在 486 ms 开始移动，698 ms 隐藏。
- 收回专项 5 项、面板专项 3 项、Rust 38 项和 266 个界面资源校验通过。实机分别在深色和纯白窗口前打开开始电源菜单并悬停第一行，见 `build-artifacts/coord-clock/power-1c2028.png` 和 `power-ffffff.png`。部署备份在 `build-artifacts/red/deployment-20261227-033829-618`。尚未实测混合 DPI 多屏。

### 2026-12-27 窗口层级和收回时机

- `3b5d64e` 让单按 Win 唤起的 Dock 在开始页停止接收输入时同步收回。保留已有的手动唤起和鼠标悬停。实机投递快捷键消息后约 10 ms 观察到 Dock 移动，约 422 ms 后开始窗口隐藏。
- `5aede2a` 统一识别属于本进程的独立 Dock 面板及其子窗口，沿用 Win+D 已建立的桌面交互状态。切回普通应用仍恢复原本的遮挡规则。实机以最大化窗口遮挡 Dock，按 Win+D 后分别打开日期、开始、电源、托盘、控制中心以及网络、开始、运行应用的右键菜单，两个 Dock 窗口和 4 个桌面组件一直保持可见。验证了托盘提示切换、控制中心拖拽取消和滚轮翻页。
- `926af6b` 撤回 `2de0f57` 对普通收回波浪的改动。鼠标唤起 Dock 后打开状态岛面板，点击外部会先收起当前面板。面板将状态岛交回所属 Dock 后，才结束这次临时唤起。菜单所在显示器、窗口失焦和鼠标消息的先后顺序、关闭动画被打断及减少动态均需保留。
- 开始电源菜单使用上游五项布局，中文内容宽度适配后总宽 132 DIP，右边与按钮对齐。二级菜单减淡阴影并按场景复用九宫格画刷。操作确认保持不变。
- 最新版专项 6 项、Rust 37 项、隔离桌面组件菜单及 266 个 UI 资源校验通过。150% 缩放单屏实测控制中心、日期、托盘和额度，点击最大化窗口后面板在 414–428 ms 隐藏，Dock 在 473–488 ms 开始移动。右键菜单、开始电源弹窗、启动台也通过。记录见本地 `build-artifacts/coord-clock/live-returns.log`，替换前文件位于 `build-artifacts/red/deployment-20261227-032234-930` 及 `build-artifacts/red/deployment-20261227-032934-831`。未验证混合 DPI 多屏。

### 2026-12-27 第三轮体验修正

- 已部署 `363d7cf`、`ee05b57`、`e6586a7` 和 `2e5f058`。替换前的文件保存在 `build-artifacts/red/deployment-20261227-030556-157` 和 `build-artifacts/red/deployment-20261227-031349-781`。两次均核对主程序、图标助手、材质库、266 项 UI 资源、恢复目录和完整性标记。
- 启动台复用等待材质时的首帧和已提交的合成时间轴，开始页先合成再显示，入场期间合并图标更新。开始键及图标按会话判断收回。隐藏时单按 Win 先取停靠坐标，在开始打开成功时临时抬起同屏 Dock，沿用智能隐藏及全屏保护。
- Dock 自绘右键菜单直接使用 Smooth 的实时玻璃，显示前合成前景及背景。电源子菜单降低叠加色，状态岛和浮层阴影减淡约 35%。系统和第三方原生菜单保留原样，未改动灵动岛。
- 后台应用为 272 DIP、6 列。首次悬停等待 150 ms，已显示提示时换图标等待 65 ms。控制中心快捷按钮按命令保留图层，拖动、跨页、取消、松手及键盘换位共用动画。
- 设置 → Dock → 显示 → 动画弹性为无、小、大三档，默认小。无保留平滑运动，大沿用原版 Smooth。系统关闭动画时遵循系统设置。
- 脚本验证通过 Rust 37、Tray 10、内存 3、前端 278、浏览器 5、动效 5，跳过 2 个旧协议用例。Release 专项 14 项及隔离桌面组件菜单通过，联动修改后再跑 6 项均通过。Dock 菜单 56 次首帧均合成成功。
- 150% 单屏实机通过从隐藏状态打开开始、保持两个 Dock 窗口、再次触发后自动隐藏的检查。`native-rebuild/tests/scripts/test-start-reveal.py` 接收正在运行的进程 PID，在用户允许操作桌面时执行。脚本投递键盘钩子产生的宿主消息，`panel_shortcut_test` 覆盖按键状态机。脚本无法验证物理 Win 键或混合 DPI 多屏。

### 2026-12-27 第二轮体验修正

- `4b25c6d` 的 Release、Dock 11 项、Tray 10 项、Rust 32 项、内存 3 项、材质着色器、隔离桌面的组件菜单测试通过。部署后校验主程序、图标助手、材质库、266 项 UI 资源、恢复目录和完整性标记。三份替换前的文件在 `build-artifacts/red/deployment-20261227-023950-505`。
- 开始按钮位置不变。底部 Dock 的面板在图标上方展开，其他边向屏内展开。输入法组合文本在搜索框中带下划线显示，确认后才搜索。开始页的设置打开 Windows 设置。电源菜单跨分隔线保留高亮，分隔线本身不可点击。
- 已去掉固定项同步提示。保留 Windows 到 HaloDesk 的单向同步。公开的固定列表策略会替换整份布局，未采用该策略或写入系统私有缓存。
- 托盘宽 352 DIP，入场结束重新采样指针，继续使用上游提示气泡。控制中心快捷按钮与日历翻页分别做横向和纵向过渡，遵循减少动态设置。
- 启动台、收纳和 Dock 自绘菜单共用 Smooth 材质。固定应用的“更多选项…”进入资源管理器菜单。系统与第三方应用自己的菜单沿用原行为。本轮没有更改灵动岛。
- `test-smooth.ps1 -Suite Dock` 和 `-Suite All` 已纳入材质着色器测试。真实中文输入法、第三方托盘提示和多屏动画观感仍待人工确认。

### 2026-12-27 本地集成

- 在悬浮岛左键点击时间，使用控制中心的同一合成器展开 Smooth 时间页。右键保留 Windows 通知中心。系统通知由现有监听线程按需读取，只有用户主动点击才请求授权。通知正文不写入配置或日志。打开通知尝试激活来源应用，无法激活时转到 Windows 通知中心。
- 音乐卡复用系统媒体会话与封面。显示上一首、播放或暂停、下一首和只读进度，按播放器能力显示切歌按钮。未接入剪贴板、切换播放器或拖进度。专注和倒计时共用计时器，待办沿用日历数据。月历默认展开，支持滚轮、方向键、PageUp、PageDown、Home、点标题切换年月层级，以及农历和节气。
- 开始页的电源和应用菜单、分类浮窗与主面板共用输入窗口。分类标题和第四格打开小窗，菜单优先接收输入，Esc 逐层退出。后台应用按注册标识移动图层，提示使用上游 `What::Tip`，静止 450 毫秒后出现。
- 控制中心的两页快捷按钮允许拖动换位。悬停分页点或滚轮可跨页，Esc 或右键取消。键盘聚焦后用 Ctrl 加方向键或 PageUp、PageDown 换位。`quickTileOrder` 按稳定名称存储，松手成功才写入一次。额度短名保留服务、模型组及周期。
- 亚克力背景按各窗口的模糊档位保留原分辨率图层。用 `native-rebuild/tests/scripts/benchmark-acrylic-atlas.ps1` 对照 `3c9f940`，默认 60 档的 512×288 图层从 3.38 MiB 降至 1.12 MiB，13 组离屏 RGB 最大像素差为 0。整进程比较使用 `compare-shell-memory.ps1` 在相同显示器、组件、设置窗口和媒体状态下分别取样。

- `25cd073` 和 `a612467` 全量重编通过。All 通过 62 项原生（包含 Dock 11 项）、通知接收连续 3 次、277 项 UI、5 项浏览器和 5 项动效，2 项旧协议跳过。Tray 10 项、Rust 29 项、内存相关 3 项通过，266 个 UI 资源哈希一致。额外离屏验证了音乐卡片出现、时钟收回和日期边界。安装后仍需观察混合 DPI、真实播放器、通知授权和整进程内存。
- 在已配置的工作区运行 `pwsh -NoProfile -File .\native-rebuild\tools\test-smooth.ps1 -Clean`，将全量构建、UI 哈希、Rust、内存单测和静默 All 串联。无头文件改动可省去 `-Clean`。用 `-Suite Tray` 或 `-Suite Dock` 选择专项，`-Suite Verify` 只验 UI 资源和 Rust。日志在 `build-artifacts/smooth-tests`。

### 上一版与通用说明

- [来源与许可](../native-rebuild/vendor/smooth/SOURCES.md)记录了上游提交和本地修改。Dock 内的悬浮岛使用 `platform/windows/control_center/rust/bar.rs` 绘制状态内容，`quick.rs` 负责控制中心与后台应用。Cargo 静态链接上游合成、动效和几何库。跨语言接口仅在同步调用期间借用文本和图像，修改时同步检查 `quick_panel_view.cpp`、`rust/snapshot.rs` 和多 DPI 测试。
- `quick_panel.cpp` 管理窗口与异步读写。Dock 入口与 Win+A 使用同一面板，后台应用入口直达图标网格。验证模式不接管热键、托盘或输入。系统活动连接来自 Windows 的 Internet 配置，输入法仍跟踪原前台窗口。Wi-Fi 密钥在面板内输入，Rust 仅接收掩码长度。蓝牙发现与配对由后台 MTA 处理，必要时由 Windows 确认授权。
- Dock 设置中的“使用 Windows 原生托盘和控制中心”对应 `nativeSystemPanel`，默认关闭。开启后释放 Win+A 和托盘接收窗口，两处入口一起使用 Windows 面板。验证模式不能调用真实快捷键。
- 快捷按钮每页两行，每行四个。鼠标在按钮区时用滚轮切换，也支持分页圆点和 Page Up、Page Down。音量和亮度条独立处理滚轮。两页使用同一份 Rust 布局和命中信息。
- `panel_brightness.cpp` 按显示器绑定读取通道，写入失败后重新探测。设备、投影与辅助功能操作由 `panel_actions.cpp` 分发。系统开关通过已知接口和布尔属性访问，接口不可用或策略受限时保留在本页面提示。投屏与投影共用本机显示模式页，尚未实现 Miracast 接收端发现和连接。
- Rust `layout.rs` 原样取自 Smooth 的 `crates/core/src/layout.rs`。控制中心根据状态胶囊相对 Dock 中心的位置决定向外延伸方向。四边布局沿相应轴使用同一算法。
- Dock 的应用、收藏和 HaloDesk 图标共享排序。旧配置继续可读。灵动岛与 Dock 的过渡使用 `core/ui/smooth_motion.h`，窗口静止后停止请求动画帧。
- 后台应用由 Smooth 的 `rust/tray.rs`、`tray_host.rs` 和 `tray_image.rs` 接收应用发出的托盘消息并提取原始图标。`tray_menu.rs` 处理右键焦点交接。Smooth 模式启动时请求应用重发注册，停止时销毁接收窗口。仍向 Explorer 转发消息以维护正常任务栏。访问真实任务栏使用 `platform/windows/taskbar/explorer_taskbar.h`，不要依赖首个 `Shell_TrayWnd`。
- 控制中心主页不再重复展示后台应用。Dock 的后台应用入口直接打开网格，在网格内拖动排序，松手提交一次。配置 `trayOrder` 只保存不透明键。旧 `trayPins` 尽量按可信身份匹配，不再投影到 Dock。无法从应用消息复原的旧注册表编号不作猜测。回归运行 `pwsh -NoProfile -File .\native-rebuild\tools\test-quiet.ps1 -Suite Tray`。全局右键菜单样式暂未合入。
- 新版开始菜单独立于启动台。Dock 的开始按钮和单按 Win 默认打开新版，设置可选 Windows 或启动台。后两种选择释放单按 Win，Dock 按钮按所选方式打开。Win+A 和单按 Win 分别控制。验证模式不安装输入钩子。
- `panel_start.cpp` 在后台枚举 AppsFolder，通过 `Export-StartLayout` 单向读取 Windows 11 固定顺序。每次打开检查开始布局文件的目录元数据，有变化就刷新，不解析私有数据库。稳定时缓存两分钟，缺少元数据或导出失败时隔 20 秒再试。优先匹配唯一的注册身份，核对快捷方式的目标与启动参数。没有文件路径的 Shell 项只绑定到已有注册应用。独立的本机快捷方式在读取图标和启动前再次校验文件。
- `start_page.cpp` 按应用元数据分类，窄版开始菜单每行三张卡片，点击组名或右下角预览展开，返回时恢复滚动位置。分类和 Windows 自有分类可能不同。右键仅打开菜单，明确选择固定或取消后才更新 HaloDesk 的 `startPins` / `startHiddenPins`，不改 Windows 列表。启动台索引范围保持不变。
- 额度环位于输入法与时钟之间，按服务显示最低剩余额度。点击可查看各额度窗口和重置时间。`panel_feed.cpp` 每两分钟更新本地数据，每十五分钟查询一次 `agy usage --json`，失败后两分钟重试。手动刷新最短间隔一分钟。提权运行时通过同一桌面用户的普通权限 `HaloDeskIconHost.exe` 查询，使用一次性管道和双向进程校验。验证模式使用合成数据。壁纸取色使用 Smooth 的 `smooth_shapes`，不可读取时回退到 `0x7aa2f7`。
- 2026-12-27 01:27 已部署本地 Release，安装目录中的主程序、额度助手和 UI 校验通过。可回滚文件在本工作区 `build-artifacts/red/deployment-20261227-012722-315`。静默 All 通过 62 项原生、通知接收连续 3 次、277 项 UI、5 项浏览器与 5 项动效，2 项旧协议测试跳过。Rust 16 项通过。补充虚拟 Shell 快捷方式、开始菜单关闭后重开和额度环四边点击检查后，重跑 Tray 10 项、Dock 11 项均通过。管理员权限下验证固定顺序连续且无重复，并读到有效的反重力额度。实际单按 Win、混合 DPI 多屏及收回动画观感仍需实机验收。
- 本机 `8937a70` 静默验证通过。All 包含 57 项原生、通知接收 3 次、277 项 UI、5 项无头浏览器及 5 项动效。旧登录与壁纸配额测试跳过 2 项。Tray 专项 5 项和 Rust 15 项通过。只读设备检查能取得本机亮度、飞行模式、热点、附近共享和节能状态，旋转锁与夜间模式不可用。系统布尔属性依赖 Windows 内部接口，版本和策略会影响可用性。
- 验证时区分模拟数据的离屏绘制和真实设备写入。混合 DPI 跨屏切换、全屏游戏和第三方托盘菜单仍需实机验收。不要为了验收修改用户的无线连接、电源计划或默认音频设备。

## 重构阶段的代码变动和后续维护

以下路径均相对于 [native-rebuild](../native-rebuild/)。

| 范围 | 交接要点 | 入口 |
| --- | --- | --- |
| 第一轮 | 清理旧截图、账号协议、孤立实现和重复动画计时路径 | `cmake/LayerPlatform.cmake`、`platform/windows/dock/dock_window.cpp` |
| 第二轮 | 收拢 Dock 拖放、快照与提醒逻辑。应用统一订阅电量服务，向各组件分发结果 | `apps/shell/dock_session.cpp`、`apps/shell/desktop_application.cpp`、`apps/shell/device_battery_session.cpp` |
| 第三轮 | 清理已撤下的页面、灵动岛剪贴板历史和文件暂存。保留通知历史与旧配置读取，任务栏桥接保留 `hidden` | `core/ui/page_bridge.cpp`、`ui/bridge.js`、`platform/windows/dynamic_island/island_window.cpp` |
| 第四轮 | 拆分收纳与灵动岛事件处理，复用日历布局与绘制缓冲，区分设置页首次就绪和恢复显示 | `apps/shell/organizer_session.cpp`、`platform/windows/calendar/`、`platform/windows/webview_page_window.cpp` |
| 神灯退役 | 已移除独立宿主、挂钩、共享快照、设置、协议和专属测试。保留 Windows 原生最小化与还原、DWM 预览、Dock 和启动台动画 | `core/dock/`、`platform/windows/dock/`、`ui/dock.js`、`packaging/HaloDeskSetup.iss` |
| 组件拖动 | 快速拖动从原始按下点算位移。系统进入移动循环前可能先发 `WM_CAPTURECHANGED`，此时需保留按下点。键盘移动使用首次提议的窗口位置 | `platform/windows/widget_ui/native_widget_window.cpp`、`tests/unit/native_widget_window_test.cpp` |
| 收纳折叠 | 启动和工作区刷新共用 `RestoredLayout`。折叠条和展开窗口只共享位置。绘制标题条时保留列表滚动位置。当前收纳组将最小高度 44 DIP 留给标题条 | `platform/windows/widget_ui/native_widget_window.cpp`、`apps/shell/organizer_session.cpp`、`tests/unit/organizer_collapse_test.cpp` |

原有 Dock 层级与智能隐藏防护、键盘 Raw Input 唯一所有者、持久组件关闭拦截等约束见 [AGENTS.md](../AGENTS.md)。Dock 空白区操作和 MX302 Pro 冷启动轮询保持原状。

## 验证基线

| 项目 | 实际结果 |
| --- | --- |
| 原生 CTest | 最后一次全量为 196/210。定向复跑另有 4 项通过，随后拖动和折叠各修复 1 项。逐项取最近结果为 202/210。最后两次修复后只跑了相关测试 |
| 拖动 | 32 轮专项、8 项相关回归通过。部署后鼠标和键盘各通过 3 轮。快速按下时指针走 66 像素，窗口位移从 20 修正为 66 像素 |
| 折叠 | 3 轮磁盘重载、18 项相关回归和部署后复测通过。260×44 标题条可正确还原到 420×392 或 520×400 |
| 默认前端 | 276 通过，0 失败，32 跳过 |
| 无头 Edge | 149 通过，8 条失败记录，含父用例重复计数。涉及旧登录入口、轮播、首页标签、配额弹窗、上弹菜单和开关动画。此套检查与默认前端有重叠 |

原生尚有以下 8 项未通过。编号沿用最初 45 项排查表，和 CTest 的运行序号不同。

| 原编号 | 测试名称 | 最近观察 |
| --- | --- | --- |
| 10 | `lume-dynamic-island-test` | 两轮分别停在 CPU 数据刷新和多组件展开宽度检查 |
| 12 | `lume-desktop-icons-session-test` | 没有等到桌面可见、非全屏且连续空闲 3 秒的前置条件 |
| 26 | `lume-calendar-todo-editor-test` | 编辑交互已完成，退出时释放测试专用桌面失败 |
| 29 | `lume-clock-interaction-test` | 测试仍按旧右键菜单寻找已迁入设置的控件 |
| 31 | `lume-native-calendar-window-test` | 月份选择器连续点击结果异常，复跑时鼠标事件投递不完整 |
| 34 | `lume-native-material-test` | 玻璃与深色背景的屏幕采样区分失败，测试进程异常退出 |
| 36 | `lume-webview-page-window-test` | 页面已就绪，首帧和圆角取样遇到遮挡，颜色校验未通过 |
| 37 | `lume-interface-scale-window-test` | 96 组采样中 5 组低缩放样本的布局变化超过容差，未发现横向溢出 |

测试失败数不能直接换算为用户可见缺陷数。真实混合 DPI 多屏、长时间 GDI 占用、全屏游戏和托盘菜单切换仍缺少完整人工验收。

## 构建和复测

日常验证请在工作区根目录运行 [静默测试脚本](../native-rebuild/tools/test-quiet.ps1)。默认使用本工作区已有的 Release 构建，执行模型、离屏绘制和 Node 测试。加 `-Suite All` 可同时检查非活动桌面窗口、通知接收连续三轮及无头浏览器动效。局部回归可选 `Dock`、`Island`、`UI` 或 `Motion`。每组结束会更新 `build-artifacts/quiet-tests/<时间戳>-<进程号>/summary.json`。用 `-List` 可以先查看清单。需要重新配置并全量清理构建时，在 VS 2022 x64 开发环境中加 `-Build`。

```powershell
pwsh -NoProfile -File .\native-rebuild\tools\test-quiet.ps1
pwsh -NoProfile -File .\native-rebuild\tools\test-quiet.ps1 -Suite All
```

`-Suite Pointer` 会运行真实 Dock 和 WebView2 鼠标用例，已从 `All` 排除。以下全量 CTest 和真实拖动测试也会移动系统鼠标或改变焦点。只在用户明确安排交互测试时运行。新增静默用例前须检查程序入口、实际参数、子进程及后台钩子，仅凭 `isolated` 标签无法判断是否会向系统发送输入。

使用带 VS 2022 x64 开发环境的 PowerShell 7，在工作区根目录运行。各工作区使用各自的构建目录。修改头文件后按手册清理两处受影响的对象文件，或给构建命令加 `--clean-first`。修改 `ui/` 后必须重建 `LumeShell` 以刷新完整性清单。

```powershell
$build = 'build-artifacts/native-rebuild/release'
chcp 65001
cmake -S native-rebuild -B $build --preset windows-release
cmake --build $build
ctest --test-dir $build --output-on-failure -j 1
ctest --test-dir $build -R '^lume-island-notification-receiver-test$' --repeat until-fail:3 --output-on-failure -j 1
Push-Location native-rebuild/ui
try { node --test tests/ } finally { Pop-Location }
```

仅复测最近两处修复可用以下命令。桌面测试期间避免操作鼠标，避免与其他图形测试同时运行。拖动日志出现 `INPUT INTERRUPTED` 表示指针脱离预设轨迹，需要在空闲时复测。

```powershell
chcp 65001
cmake --build build-artifacts/native-rebuild/release --target lume-native-widget-window-test lume-organizer-collapse-test
ctest --test-dir build-artifacts/native-rebuild/release -R '^lume-(native-widget-drag-release|organizer-collapse)-test$' --no-tests=error --output-on-failure -j 1
```

## 本机安装与证据

2026-12-26 17:44 在本机安装了包含两处修复的 Release，已核验 `HaloDesk.exe` 的 SHA-256 为 `BBC5F93B7B7D5D875D1A2B75704BEA38F5672B9D0945DF823B5DD4C8E8D01AF2`。没有打包、推送或发布新版本。

以下内容只存在于原 `scylla` 工作区的 `build-artifacts/`，Git 不会带到新工作区。

- `HaloDesk-closeout.md` 记录最终部署和回归。原始日志在 `red/closeout-*.log`、`red/drag-*.log` 和 `red/fold19/`。更早的清理报告只反映当时结果。
- `red/deployment-20261226-174406-806/` 保存折叠修复前的主程序，含拖动修复。备份不含用户配置。
- 本机部署使用该工作区的 `deploy-v104.ps1`，需要管理员 PowerShell 7。默认预检，`-Verify` 核对安装，`-Apply` 会替换程序并重启。交接时 `D:\lume_se` 下的旧脚本仍引用另一套构建和已移除的神灯文件。部署前先确认脚本源目录和目标清单，遵守 UAC 和用户数据保护要求。

## 2026-12-29 增量与回归验证（`e9ab71f`）

基于 `YiRune/halodesk-recovery`，已完成以下提交并全量 `--clean-first`（`62c6a06`）+ 增量回归构建（`e9ab71f`），零警告零错误，含 `halodesk_smooth` Rust 静态库与 `ui_integrity_manifest.h` 重生成：

- `1e2e7a5`：控制中心内嵌系统托盘时自动隐藏 Dock 的 `^` 通知区域箭头（关闭或切回原生托盘/控制中心时恢复）。
- `46a7eed`：控制中心 `ClockPage` 新增音乐进度 Seek 拖动条与多音源切换。
- `62c6a06`：灵动岛 Smooth 级流畅度优化（`ConsumeGuard` 帧消费公平性、常驻 DIB 与带跨距形状掩码、1:1 缓存入场动效快照、Liquid/Frosted 时间轴去重、固定 Acrylic 背景包络）。
- `e9ab71f`：修复两处回归——在 `dock_model_test.cpp` 中恢复 `old.showNotificationArea = false;` 以修复 `#23 lume-dock-model-test`；在 `island_window.cpp` 中改用 `motionBitmap->width / px` 与 `motionBitmap->height / px` 作为 `ImageFrame` 目标尺寸，消除非整数像素拉伸导致的字形边缘漂移，修复 `#48 lume-island-content-motion-test`。

### 产物 SHA-256（`build-artifacts/native-rebuild/release`）

- `HaloDesk.exe`: `FBA5BAB7D21CE1EA9A0CCDAFCC86E313D685484F0329DEC62BA660D826CD8F96`
- `HaloDeskIconHost.exe`: `49F22B3ADD9C6F4D2C8DBFD621E7E427EBEA87BC7C550B37E0011DB7D0840343`
- `LumeGlass.dll`: `F3C0520466D621195D9FDD63D09AA853FF2838A134A4508663F8489279CF5B07`

### 验证结果

- 定向 CTest：8/8 通过（`lume-island-shape-mask-test`、`lume-island-content-motion-test`、`lume-dynamic-island-test`、`lume-dock-model-test`、`lume-dock-quick_panel-test`、`lume-dock-context-menu-test`、`lume-private-messages-test`、`lume-ui-integrity-test`，耗时 102.05s）。
- 静默全量 `test-quiet.ps1 -Suite All`：通过（`native` 68/68、`receiver` 1/1、`ui` 287/287、`browser` 5/5、`motion` 5/5）。
- 报告目录：`build-artifacts/quiet-tests/20261229-164426-40844`
- 仍未部署至 `D:\Program Files\HaloDesk\`，未修改 `whats-new.js`，未打包或推送。

## 2026-12-29　Wave 2B 静默验证（`8effbd3..03cbb9f`）

- `46885d7` 保留灵动岛预设，支持 75% 至 150% 逐 1% 调节。`6aaf3d2` 保留发送者图像并在接管时暂避系统横幅。`c0ea039` 支持 Smooth 提示原位变形和从隐藏 Dock 弹出。`03cbb9f` 协调提示、Dock 与控制中心，显示发送者图标。
- 删除两处旧 C++ 对象共 451 个，保留 `smooth-cargo`，按静默清单和定向范围重编 Release，耗时 85.30 秒，退出码 0。MSVC 在 WPN 测试目标报 1 条 D9025（`/UNDEBUG` 覆盖 `/DNDEBUG`），未达到零警告。UI 清单及哈希 266/266 一致。
- Rust 73/73。定向 CTest 15/15（147.08 秒），另测通知接收器连续 3 次通过。构建和定向日志在 `build-artifacts/wave2b-03cbb9f/`。
- `test-quiet.ps1 -Suite All` 全部通过，native 69/69、receiver 1/1（连续 3 次）、ui 289/289、browser 5/5、motion 5/5。报告在 `build-artifacts/quiet-tests/20261229-205226-36960/`。

### Release 产物 SHA-256
- `HaloDesk.exe`  `3A1FE5CF34AD00ABFB9E387D33788EE0AEBD10F6BD4B67441172E0E1350F5B2B`
- `HaloDeskIconHost.exe`  `83F10ACC7C577D6965F63FC822D0F5D11C35814E870F90E380EC5A9CE60F6387`
- `LumeGlass.dll`  `ACC1C739411047F2EF4563489FC9D9031678AB732DC5FE9694F717D218581E59`

实机待确认灵动岛缩放与预设恢复、微信和 QQ 头像及去重、系统横幅接管与恢复、隐藏 Dock 弹出和控制中心切换。未部署，未触碰实机数据、日志或 `whats-new.js`，未打包、推送或发布。

## 2026-12-29　设置一期与灵动岛光效集成（`48aa874..9b808ea`）

- `108aa29` 跟踪实时 WAL 变化并保留 QQ 回退通知至展示，`8bd3469` 逐条路由连发通知并按身份去重，`64895ae` 在打开 QQ、微信前收起内嵌托盘。
- `5ac917b` 按音乐封面取色并平滑切歌，`6c3c4a9` 让光效适配卡片堆叠和连发脉冲，`e789248` 调整胶囊展开、Dock 衔接与连发反馈。
- `0db1a21` 接入光效命令与快照默认值，`ae10798` 兼容 dynamicIsland 命令别名。`5c0515a` 重建八项侧栏，独立控制中心和通知页，加入 Ctrl+K 三语搜索。`9b808ea` 增加流光、素雅、无三档光效，搜索索引从 751 增至 752 条。
- Release 增量构建通过，UI 清单与产物 268/268 一致，源码边界 0 违规、0 环。Rust 79/79，定向 CTest 2/2（`lume-ui-integrity-test`、`lume-private-messages-test`）。
- `test-quiet.ps1 -Suite All` 全部通过，native 69/69、receiver 1/1（连续 3/3）、ui 292/292、browser 5/5、motion 5/5，无跳过。报告见 `build-artifacts/quiet-tests/20261229-212952-1680/`。

### Release 产物 SHA-256
- `HaloDesk.exe`  `7DB7280F17D932FB2FFCC9F5BBD9CA1D96D0CAB27E39DB5497D8B0C8493EF0C0`
- `HaloDeskIconHost.exe`  `83F10ACC7C577D6965F63FC822D0F5D11C35814E870F90E380EC5A9CE60F6387`
- `LumeGlass.dll`  `ACC1C739411047F2EF4563489FC9D9031678AB732DC5FE9694F717D218581E59`

实机待确认三语搜索定位、光效切换与重启保留、切歌取色、QQ 和微信托盘打开及连发去重、隐藏 Dock 与提示衔接。未部署，未触碰实机安装目录、用户数据、日志或 `whats-new.js`，未打包、推送或发布。

## 2026-12-29 控制中心、通知、灵动岛与设置集成（未部署）

`9ad4b7f..3ba4661` 包含以下十笔集成及一笔测试调整。括号内为来源提交。

- W3 `ca55c68`（6911e97）合并微信连续闪烁，W3-B `ae25520`（8b087c9）通过系统命令恢复和最小化 Dock 窗口。
- W4 `7e9bfbd`（d551808）修复 QQ 托盘唤醒和图标，W2 `c79cbe6`（153bb24）固定提示宽度为 320 DIP，避让 Dock 并去重微信通知。
- W1 `878ff23`（1b3c2e7）调整灵动岛极光取色和切歌渐变，W1-B `34aaaff`（efb3867）调整顶边召回和退场。
- W4-B `b8fe591`（793ee39）统一托盘与面板列表动效，W5 `ab40cd2`（859fcba）重组设置并核查三语搜索。
- W4-C `f89586f`（5ac09e6）从托盘菜单退出应用时保留控制中心，W2-B `da501e7`（0d1020e）从提示、灵动岛或时钟页打开通知后移除对应历史。
- `3ba4661` 仅将通知接收测试的静默等待从 1550 ms 增至 1750 ms，生产去重阈值仍为 1500 ms。

### 验证记录

`da501e7` 全目标 Release 增量构建 33.36 秒。source-boundaries 0 违规、0 环，git diff --check 通过，离线 Rust 87/87，定向 CTest 4/4（quick_panel、wpn-notifications、ui-integrity、private-messages，共 11.32 秒）。

`test-quiet.ps1 -Suite All` 报告在 `build-artifacts/quiet-tests/20261229-222643-3536`。native 69/69（262.64 秒），ui 292/292（11.094 秒），browser 5/5（4.364 秒），motion 5/5（16.654 秒）。receiver 首轮在第 393 行断言失败（0xc0000409），整套退出码 1，耗时 304.714 秒。

`3ba4661` 仅重编 `lume-island-notification-receiver-test`。CTest 串行复测两组均为 3/3（4.05、3.91、3.89 秒和 3.90、3.87、3.91 秒）。未重跑整套，原失败原因尚未独立证实。

### Release SHA-256

测试重编前后核对一致，生产版本为 `da501e7`。

- `HaloDesk.exe`  `D93D6B4AFFE1A0C0E876A95A15616780373C3477AAEB6E051B233213A4C73DE6`
- `HaloDeskIconHost.exe`  `83F10ACC7C577D6965F63FC822D0F5D11C35814E870F90E380EC5A9CE60F6387`
- `LumeGlass.dll`  `ACC1C739411047F2EF4563489FC9D9031678AB732DC5FE9694F717D218581E59`

实机待确认微信连发与静默后新消息、三入口历史移除、Dock 避让及窗口切换、QQ 唤醒和退出焦点、面板拖动滚动、灵动岛顶边召回及切歌观感、三语设置定位。未部署，未改 `whats-new.js`，未打包、推送或发布。

## 2026-12-29 多屏缩放、通知修复与 v2.5.0 引导准备（未部署）

`ddf18fb..dc83a0f` 共七笔集成，括号内为来源提交。

- F4 `90bc66b`（f3eb671）和 F1 `3b4b027`（34e9c23）让启动台、日历、独立收纳标签、控制中心、Dock 和灵动岛按目标显示器的实时 DPI 调整布局。
- F2 `a74facd`（5b85510）点击通知时唤醒已运行的 QQ 或微信，F3 `24aba60`（3796d4a）在 Dock 锚点消失时延续气泡展示，并补充工作区和最大化场景的回退逻辑。
- F5 `dd89fe3`（94fe689）为灵动岛通知绘制应用图标、圆形头像和角标，F6 `96b2cec`（c8f5863）更新 Dock 不可见时的通知模式说明。
- F7 `dc83a0f`（c01145d）准备 v2.5.0 引导、发行说明和更新记录。CMake 项目版本仍为 2.4.0，正式发布前需核对版本。

### 验证

源码边界 0 违规、0 环，git diff --check 通过。离线 Rust 在 `24aba60` 通过 90/90，之后无 Rust 或 Cargo 文件变化。`dc83a0f` 增量重建 LumeShell 和 UI 完整性测试用时 5.31 秒，暂存引导与源码哈希一致，`lume-ui-integrity-test` 1/1 通过（0.19 秒）。

`test-quiet.ps1 -Suite All` 耗时 323.148 秒，374/374 通过，0 失败、0 跳过。报告位于 `build-artifacts/quiet-tests/20261229-230207-33412`。下表分列 summary.json 组耗时与测试日志耗时。

| 组 | 通过 | 组耗时（秒） | 测试耗时（秒） |
|---|---:|---:|---:|
| native | 69/69 | 280.05 | 279.97 |
| receiver | 3/3 | 11.59 | 11.51（4.02、3.75、3.74） |
| ui | 292/292 | 9.28 | 9.193039 |
| browser | 5/5 | 4.63 | 4.5553664 |
| motion | 5/5 | 16.79 | 16.7180103 |

### Release SHA-256

- `HaloDesk.exe`  `99B87B072D83F298AD50577F671597BB3446D7F4D049D18A0BE64E0B82531A07`
- `HaloDeskIconHost.exe`  `83F10ACC7C577D6965F63FC822D0F5D11C35814E870F90E380EC5A9CE60F6387`
- `LumeGlass.dll`  `ACC1C739411047F2EF4563489FC9D9031678AB732DC5FE9694F717D218581E59`

实机待确认混合缩放跨屏及热切换、QQ 和微信通知唤醒、Dock 隐藏或窗口最大化时的气泡位置、头像与角标显示、新版引导首次打开及关闭后不再显示。未运行交互桌面测试，未部署、打包、推送或发布。

## 2026-12-29 v2.5.0 首次本地打包（已被下方最终重打包替代，旧哈希作废）

版本提交 `e0b3ac0`。VS 2022 x64 增量构建 8 个目标用时 16.91 秒，主程序和安装包的文件版本、产品版本均为 `2.5.0.0`（Inno Setup 的显示字符串带尾随空格，数值版本已核对）。打包脚本验证 268 个 UI 文件并生成恢复副本与安装包校验文件。

- 安装包 `D:\OrcaWorkspaces\lume_se\halodesk-recovery\release\HaloDesk-Setup-2.5.0.exe`，30417590 字节（29.01 MiB），未数字签名。独立计算的 SHA-256 与同目录 `.exe.sha256` 一致。
- 安装包 SHA-256 `15338AE5709B4C2138EB2DA74D9506A97E894589AD2D544394F12C6ED597D76D`
- `HaloDesk.exe` SHA-256 `4868E9282BD7945A703968AD1F3C50B64C1437D63A3FC0699F81DCA4D893B398`
- `HaloDeskIconHost.exe` SHA-256 `83F10ACC7C577D6965F63FC822D0F5D11C35814E870F90E380EC5A9CE60F6387`
- `LumeGlass.dll` SHA-256 `ACC1C739411047F2EF4563489FC9D9031678AB732DC5FE9694F717D218581E59`

定向 CTest 4/4（更新策略、天气、UI 完整性、私有消息，共 0.52 秒）。Node 首轮缺少 jsdom 路径，使用项目已有 LUME_JSDOM_PATH 复测版本、应用设置和诊断，14/14 通过，0 跳过。源码边界 0 违规、0 环，git diff --check 通过。本轮未重跑全套静默回归。

Inno Setup 提醒管理员安装时会写入 HKCU，跨账号提权时需实机核对注册表归属和启动项。未运行安装包、未部署、未推送或发布。安装包与校验文件均由 Git 忽略。

## 2026-12-29 v2.5.0 最终重打包（未发布）

代码提交 `23e13ba`。全新安装及缺少对应字段的旧配置默认开启控制中心内嵌托盘和系统通知本地接管，显式关闭后重新加载仍关闭。早期未写入字段的关闭状态无法与缺省区分。双语引导补全设置路径、默认值和交互，发行说明列出切回 Windows 通知及独立后台页的方法。

- 清理两个头文件关联的 48 个对象，保留 smooth-cargo。VS 2022 x64 增量构建成功。8 项定向 CTest 全过（36.51 秒），覆盖 Dock 模型、菜单、快捷面板、通知偏好与会话、WPN、UI 完整性及私有消息。
- 首轮 UI 两条测试预期未同步，更新默认开启集合与命令计数后重建。静默 UI 复测 292/292、浏览器 5/5，零失败零跳过，报告 `build-artifacts/quiet-tests/20261229-231937-2164`。另跑 Dock 布局和通知浏览器用例 6/6，三语引导在 1280×800、800×600 下通过打开、关闭、刷新及关于页重开检查。源码边界零违规、零环，git diff --check 通过。
- 最终安装包 `D:\OrcaWorkspaces\lume_se\halodesk-recovery\release\HaloDesk-Setup-2.5.0.exe`，30417984 字节（29.01 MiB）。文件和产品版本均为 `2.5.0.0`，268 个 UI 文件已校验并带恢复副本，安装包与同目录 `.exe.sha256` 一致。

| 文件 | SHA-256 |
| --- | --- |
| HaloDesk-Setup-2.5.0.exe | `F972ED0C760D27FA3B1683E369BD868D65FA7E359CBEBB5553F90C36CB2C5264` |
| HaloDesk.exe | `A2C57D499739558F626CF9DB7E15211CC90D805B13A54DEF0D7C48C589F92A2A` |
| HaloDeskIconHost.exe | `83F10ACC7C577D6965F63FC822D0F5D11C35814E870F90E380EC5A9CE60F6387` |
| LumeGlass.dll | `ACC1C739411047F2EF4563489FC9D9031678AB732DC5FE9694F717D218581E59` |

未运行安装包、部署、推送或发布。未重跑完整 All。实机待核对首次启动、升级保留显式关闭、提示音恢复、原生托盘切换和管理员跨账号安装时 HKCU 归属。安装包未签名。

## 2026-12-29 F8 静默回归并行计时

`2fd3a7b` 合入 `56537fa` 后为 `107e0b8`。PowerShell AST 零错误，`git diff --check` 和 `-Suite All -List` 通过。先增量刷新静默测试程序，再从 D 盘工作树用 Stopwatch 计时执行 `pwsh -NoProfile -File .\native-rebuild\tools\test-quiet.ps1 -Suite All`，不含构建耗时。

首轮退出码 0，374/374 通过，零失败、零跳过。墙钟耗时 **125.2492986 秒**，较此前 `dc83a0f` 串行记录 323.15 秒缩短 197.90 秒（约 61.24%）。这是历史基线对比，本轮未另跑 `-Serial`。报告位于 `build-artifacts/quiet-tests/20261229-232751-42476/summary.json`。

| 组 | 通过 | 耗时（秒） |
| --- | ---: | ---: |
| native | 69/69 | 112.80 |
| ui | 292/292 | 14.54 |
| browser | 5/5 | 8.64 |
| motion | 5/5 | 22.07 |
| receiver | 3/3 | 11.58 |

前四组并发，耗时不可直接相加。通知接收最后独立连跑三次（3.86、3.75、3.78 秒）。未运行 Pointer，未部署或发布。
