# 第三方组件与开源许可声明

**HaloDesk** 整体按 **GNU Affero General Public License v3.0（AGPL-3.0）** 发布（完整原文见 [`LICENSE`](LICENSE)）。  
本项目所包含的第三方开源代码、驱动、运行时、数据与媒体资源均按各自原始许可使用，各组件的许可原文与来源记录随源码保留在对应目录（`licenses/`、`*LICENSE*`、`*NOTICE*`、`*SOURCES*`）。

---

## 1. 上游基础项目与著佐权（Copyleft）组件

| 项目 | 许可 | 仓库位置 | 说明 |
|---|---|---|---|
| **Lumedesktop**（[HloongDev/Lumedesktop](https://github.com/HloongDev/Lumedesktop)） | AGPL-3.0（含 §7 商标保留） | 全仓衍生基线 | HaloDesk 基于上游 v1.1.7（提交 `f1711d705f760070d8e2162026c8114359aaddac`）衍生开发。按上游 AGPL-3.0 §7(e) 要求，已完整替换为独立品牌名称 **HaloDesk** 与原创图标资源 |
| **Wireless-Device-Battery-Monitor（BatteryHub）**（[krisgfx9/Wireless-Device-Battery-Monitor](https://github.com/krisgfx9/Wireless-Device-Battery-Monitor)） | GPL-3.0（按 GPL-3.0 §13 与 AGPL-3.0 兼容） | `native-rebuild/vendor/wireless-battery/` | 140 个无线外设电量 C++17 驱动引擎。许可原文见同目录 `LICENSE`，本地修改清单见同目录 `SOURCES.md` |
| **TranslucentTB 2026.2**（[TranslucentTB/TranslucentTB](https://github.com/TranslucentTB/TranslucentTB)） | GPL-3.0 | `native-rebuild/vendor/taskbar-runtime/2026.1/` | Windows 11 透明任务栏核心（独立进程）。基于上游提交 `d4636e439865df0a1a1419db408e055740ce5c74` 与 2026.1 便携版资源，补丁与许可详见同目录 `NOTICE.md`、`LICENSE.md` |
| **Folia Major**（[chthollyphile/folia-major](https://github.com/chthollyphile/folia-major) v0.7.28） | AGPL-3.0 | `native-rebuild/platform/windows/music_online_provider.cpp`、`platform/windows/music_providers/` | 仅保留用于灵动岛外置歌词查询的在线音乐协议适配层；原可视化器与 Node 音乐运行库已全部移除。来源记录见 `music_providers/FOLIA-PLAYBACK-SOURCES.md` |
| **组件右键菜单、颜色选择器与位置编辑器** | GPL（见目录 `LICENSE`） | `native-rebuild/platform/windows/widget_ui/` | 原生 Win32 控件与菜单基础组件，来源与改动记录见同目录 `SOURCES.md`、`LICENSE` |
| **Smooth**（[fursonek/smooth](https://github.com/fursonek/smooth)） | GPL-3.0-only、MIT | [来源与许可](native-rebuild/vendor/smooth/SOURCES.md) | 基于提交 `54532c4` 移植状态区、快捷面板与动效，适配 HaloDesk 的原生窗口、设备接口和设置页 |

---

## 2. 宽松许可（Permissive）组件

| 项目 | 许可 | 仓库位置 | 说明 |
|---|---|---|---|
| **nlohmann/json** | MIT | `native-rebuild/vendor/nlohmann/` | C++ JSON 解析与序列化 |
| **miniz 3.0.2** | MIT | `native-rebuild/vendor/miniz/` | 仅使用有界 `inflate` 解压（用于歌词协议响应解压）；来源与许可见同目录 `SOURCES.md`、`LICENSE` |
| **@neteasecloudmusicapienhanced/api 4.41.1** | MIT | `native-rebuild/platform/windows/music_providers/netease_playback.cpp` | 网易云 xeapi 原生 C++ 移植（外置歌词查询）；来源与原许可见同目录 `FOLIA-PLAYBACK-SOURCES.md`、`NETEASE-API-LICENSE.txt` |
| **ybouane/liquidglass**、**iyinchao/liquid-glass-studio**、**Kyant0/AndroidLiquidGlass** | MIT / Apache-2.0 | `native-rebuild/platform/windows/material/` | 液态玻璃 / 磨砂玻璃光学与折射着色参考；完整声明见同目录 `LumeGlass.NOTICE` |
| **lunar-javascript 1.7.7** | MIT | `native-rebuild/core/calendar/`、`core/almanac/` | 离线农历、节气与黄历数据表 |
| **OpenCC 数据**、**opencc-js 1.4.2** | Apache-2.0 / MIT | `native-rebuild/ui/vendor/opencc-js.js`、`core/weather/weather_places_data.inc` | 简体/繁体中文转换 |
| **Lucide**、**Feather** | ISC / MIT | `native-rebuild/ui/assets/icons/`、`platform/windows/` | 界面与灵动岛紧凑组件图标；许可见 `ui/assets/icons/island-compact/LUCIDE-LICENSE.txt` |

---

## 3. 数据集、图标、字体与非 AGPL 第三方资源

| 资源 | 许可与权利说明 |
|---|---|
| **GeoNames 地点数据**（中国大陆及港澳台天气城市库） | **CC BY 4.0**，署名与来源见 `native-rebuild/ui/assets/sources/GeoNames-China-weather-locations.md` |
| **Font Awesome Free 7.1.0 图标** | **CC BY 4.0**，署名见 `native-rebuild/ui/assets/sources/` |
| **字体 `Allura`、`Quicksand`** | **SIL OFL 1.1** |
| **字体 `GeosansLight`、`Ruthligos`、`Anurati`、`Futurist Fixed-width`；时钟皮肤 `Welfare`、`Mond`、`Inside Dream` 布局** | 归各自原作者所有（来源见 `native-rebuild/ui/assets/sources/`），**不在 AGPL-3.0 授权范围内**，商业或二次再分发前请自行核实原权利人许可 |
| **通知标识资源**（`ui/assets/notifications/qq.png`、`wechat.png`、`off-work-squidward.png` / `.wav`） | QQ/微信名称及图标归腾讯所有；角色图片与语音归其各自权利人所有（来源见 `native-rebuild/ui/assets/notifications/SOURCES.md`），**不在 AGPL-3.0 授权范围内** |
| **HaloDesk 品牌图标与徽标**（`packaging/halodesk.ico`、`docs/assets/halodesk-icon.png`、`platform/windows/dynamic_island/assets/lume-mark-white.{svg,png}`、`ui/assets/notifications/lume.png`、`packaging/notification-identity/Assets/*.png`） | HaloDesk 原创设计，按项目 `LICENSE`（AGPL-3.0）发布 |

---

## 4. 微软组件（Microsoft）

| 组件 | 许可与分发条件 |
|---|---|
| **Microsoft Edge WebView2 SDK（1.0.2903.40）** | 构建时由 CMake 从 `nuget.org` 下载并校验 SHA-256，安装包随附 `WebView2Loader.dll`、`WebView2-LICENSE.txt`、`WebView2-NOTICE.txt`，遵循 Microsoft WebView2 SDK 许可 |
| **Microsoft Visual C++ 运行库**（`vendor/taskbar-runtime/`） | 遵循 Visual C++ 可再分发组件许可，见 `native-rebuild/vendor/taskbar-runtime/2026.1/MSVC-RUNTIME-LICENSE.docx` |
| **Microsoft.VCLibs.140.00 与 Microsoft.UI.Xaml.2.8 框架**（`vendor/taskbar-runtime/2026.1/*/frameworks/`） | 微软官方原始签名 AppX，仅用于在当前用户缺失依赖时补齐透明任务栏运行框架；来源和哈希见 `FRAMEWORKS-SOURCES.md`，WinUI 许可见 `WINUI-LICENSE.txt` |
