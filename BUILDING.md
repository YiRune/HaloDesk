# 构建说明

HaloDesk 仅支持在 **Windows 10 / 11 x64** 环境下构建，最终产物为原生 x64 桌面应用与安装包。

## 1. 构建环境

| 工具 | 推荐版本 | 说明 |
|---|---|---|
| Windows | 10 / 11 x64 | 构建与运行目标平台 |
| Visual Studio 2022 Build Tools | MSVC 14.44（或更高） | 需安装「使用 C++ 的桌面开发」工作负载（MSVC x64/x86 工具链、Windows SDK、C++ CMake 工具） |
| Windows SDK | 10.0.26100.0 | 需包含 C++/WinRT 头文件（`cppwinrt/winrt/Windows.Graphics.Capture.h`），用于编译液态玻璃材质库 `LumeGlass.dll` |
| CMake | 3.25 或更高 | 配置与驱动构建 |
| Ninja | 1.11 或更高 | 配合 CMake Preset 编译（VS Build Tools 自带） |
| PowerShell | PowerShell 7（`pwsh`） | 执行打包脚本 `build-installer.ps1` 与材质构建 |
| Inno Setup | 6.x | 仅打包安装程序时需要（可选） |
| Node.js | 20.x / 24.x | 仅运行 `native-rebuild/ui/tests/` 界面单测时需要（可选） |

### 首次配置依赖说明
首次运行 CMake 配置时，会自动从 `nuget.org` 下载固定版本的 **Microsoft.Web.WebView2 SDK 1.0.2903.40**（校验 SHA-256），缓存在 `build-artifacts/dependencies/`。若网络受限，可手动下载：

`https://api.nuget.org/v3-flatcontainer/microsoft.web.webview2/1.0.2903.40/microsoft.web.webview2.1.0.2903.40.nupkg`

重命名为 `sdk.zip` 并放入 `build-artifacts/dependencies/webview2-1.0.2903.40/`，CMake 将自动校验其哈希并使用本地副本。其余第三方源码（`nlohmann/json`、`miniz`、`wireless-battery`、`taskbar-runtime` 等）均已随仓库提供。

## 2. 编译 Release

打开 **x64 Native Tools Command Prompt for VS 2022**（或先执行 `vcvars64.bat`），进入仓库根目录：

```bat
chcp 65001
cmake -S native-rebuild -B build-artifacts/native-rebuild/release --preset windows-release
cmake --build build-artifacts/native-rebuild/release --target LumeShell LumeIconHost LumeSetupShutdown lume-material-dll
```

> **提示**：在中文版 Windows 上务必保留 `chcp 65001`，确保 Ninja 正确解析 MSVC 的 `/showIncludes` 头文件依赖；修改 `.h` 头文件后如需彻底重建，可附加 `--clean-first`。

编译产物输出在 `build-artifacts/native-rebuild/release/`：
- `HaloDesk.exe`：主程序（CMake 目标名 `LumeShell`）
- `HaloDeskIconHost.exe`：图标提取与 Shell 右键菜单独立子进程（目标名 `LumeIconHost`）
- `HaloDeskSetupShutdown.exe`：安装/覆盖安装时的安全退出辅助程序（目标名 `LumeSetupShutdown`）
- `LumeGlass.dll`：原生液态玻璃 / 磨砂玻璃材质渲染库
- `LumeMinimizeHost32.exe` / `LumeMinimizeHost64.exe` / `LumeMinimizeHook*.dll`：最小化动效宿主与挂钩库
- `WebView2Loader.dll`、`ui/`、`taskbar-runtime/`、`Assets/`：界面资源与任务栏核心运行时

直接运行 `build-artifacts/native-rebuild/release/HaloDesk.exe` 即可启动测试。

## 3. 运行测试

### C++ 单元测试
先编译测试目标，再用 `ctest` 或直接运行单个可执行文件：

```bat
cmake --build build-artifacts/native-rebuild/release --target lume-ui-integrity-test lume-display-layout-memory-test lume-widget-display-restore-test lume-device-battery-model-test lume-local-settings-file-store-test lume-installer-shutdown-test lume-application-settings-file-test lume-island-notification-receiver-test lume-weather-provider-test lume-taskbar-runtime-test lume-dock-model-test
ctest --test-dir build-artifacts/native-rebuild/release --output-on-failure
```

> 部分涉及真实桌面窗口、DPI 或输入焦点的 GUI 测试建议在桌面会话中串行执行（`-j 1`），并先关闭正在运行的常驻实例以免抢占窗口焦点。

### 前端界面测试（可选）
在 `native-rebuild/ui/` 目录下执行：

```powershell
node --test tests/
```

> 注意：每次修改 `native-rebuild/ui/` 下的任意文件后，都需要重新编译 `LumeShell` 以重新生成内嵌校验清单 `generated/ui_integrity_manifest.h`，确保运行期 UI 完整性校验通过。

## 4. 打包安装程序（可选）

安装 [Inno Setup 6](https://jrsoftware.org/isinfo.php) 后，在仓库根目录运行 PowerShell 7 打包脚本：

```powershell
pwsh -NoProfile -ExecutionPolicy Bypass -File native-rebuild/tools/build-installer.ps1
```

脚本会自动：
1. 校验 `HaloDesk.exe` 内嵌的 `ui_integrity_manifest.h` 与全部前端文件的字节大小和 SHA-256；
2. 打包 `ui/` 与 `ui-recovery/` 双份校验副本，以及 `LICENSE`、`THIRD-PARTY.md`、`WirelessBattery-LICENSE.txt` 等开源合规文件；
3. 调用 `ISCC.exe` 编译 `native-rebuild/packaging/HaloDeskSetup.iss`，输出 `release/HaloDesk-Setup-1.0.0.exe` 并打印安装包大小与 SHA-256。

可通过参数覆盖默认路径或版本号：

```powershell
pwsh -NoProfile -File native-rebuild/tools/build-installer.ps1 -Version 1.0.0 -BuildDir <编译目录> -OutputDir <输出目录> -IsccPath <ISCC.exe路径>
```

## 5. 目录结构

| 目录 | 说明 |
|---|---|
| `native-rebuild/apps/` | 可执行程序入口：`shell`（主程序）、`setup-shutdown`（安装退出助手） |
| `native-rebuild/core/` | 平台无关核心模型与协议（时钟、日历、天气、Dock、灵动岛、外设电量、收纳等） |
| `native-rebuild/platform/windows/` | Windows 原生实现（Direct2D 组件、材质、任务栏、最小化动效、外设采集、WebView2） |
| `native-rebuild/ui/` | WebView2 设置面板（原生 ES 模块，无需构建打包） |
| `native-rebuild/vendor/` | 随附第三方源码与运行时（`wireless-battery`、`taskbar-runtime`、`nlohmann`、`miniz`） |
| `native-rebuild/packaging/` | Inno Setup 安装脚本、原创图标与可选通知身份清单 |
| `native-rebuild/tests/` | C++ 单元测试与辅助验证脚本 |
| `native-rebuild/cmake/` | CMake 分层配置与资源校验脚本 |
