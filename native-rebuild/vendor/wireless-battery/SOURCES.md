# Wireless Device Battery Monitor (BatteryHub) 来源与修改说明

本目录集成自开源项目 **Wireless-Device-Battery-Monitor (BatteryHub)**：

- **上游仓库**：<https://github.com/krisgfx9/Wireless-Device-Battery-Monitor>
- **许可证**：GNU General Public License v3.0（GPL-3.0），完整原文见同目录 [`LICENSE`](LICENSE)
- **许可兼容性**：依据 GPL-3.0 第 13 条，本模块与 HaloDesk 主体的 AGPL-3.0 许可兼容，整体组合作品按 AGPL-3.0 分发，本目录保留原始 GPL-3.0 许可声明。

## HaloDesk 本地修改摘要

1. **`CMakeLists.txt`**：新增静态库构建配置，将第三方驱动代码的编译警告级别与 HaloDesk 主工程的 `/W4 /WX` 策略隔离，并统一 MSVC 运行库配置。
2. **`drivers/autodetect.cpp`**：将自动探测缓存目录修改为 `%LOCALAPPDATA%\HaloDesk\wireless-battery\autodetect2.tsv`，避免与独立安装的 BatteryHub 或其他分支产生路径冲突。
3. **`drivers/logitech_g435_jieli.cpp`**：将 Logitech G435 状态缓存注册表路径修改为 `HKCU\Software\HaloDesk\WirelessBattery\G435`。
4. **`drivers/misc_mice.cpp`**：改进通用 HID 无线鼠标的设备名称解析逻辑，优先读取真实 HID `ProductString` 而非笼统的通用占位名称。
