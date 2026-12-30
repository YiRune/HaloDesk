# HaloDesk v2.5.2

发布日期 2026-12-30

这是一个纯缺陷修复补丁版本，重点解决在共享出口 IP（如公共代理节点、校园网 NAT）环境下检查更新触发 GitHub API 60 次/小时 `403` 限流（提示「GitHub API 请求受限，请稍后再试。」）的问题。`v2.5.2` 不新增界面功能，因此保留 `v2.5.1` 的「更新亮点」引导页不重复弹出。

## 修复内容（相较 v2.5.1）

- **优先拉取免限流的静态更新清单 `updates.json`**：将主更新检查地址切换至 `https://github.com/YiRune/HaloDesk/releases/latest/download/updates.json`，关闭自动重定向并手动跟随最多 3 跳 `301/302/303/307/308`（每跳均须通过新增的 `IsOfficialManifestUrl` 严格白名单校验：仅允许 `https://`、本仓 latest/tag `updates.json` 或 GitHub 官方资产 CDN 主机，禁止 `..` 路径穿越、userinfo `@`、`#fragment` 与伪造域名）。响应上限 `65536` 字节，收到 `200` 即直接完成检查，零次调用 `api.github.com`。
- **仅 HTTP 404 回退 GitHub API 并启用 `ETag` / `If-None-Match` 304 缓存**：当目标 Release 尚未包含 `updates.json`（HTTP 404）时才回退请求 `https://api.github.com/repos/YiRune/HaloDesk/releases/latest`；其他错误（如 `403/429` 限流、非法重定向、取消/超时/离线）直接返回，不额外消耗 API 额度。回退路径新增线程安全 `ETag` 与响应体缓存（`SanitizeHttpEtag` 严格过滤空白、CRLF 与非 ASCII），后续请求携带 `If-None-Match`，命中 `304` 直接复用缓存。
- **打包脚本自动产出 `updates.json`**：`native-rebuild/tools/build-installer.ps1` 在写出 `.exe.sha256` 后自动生成 UTF-8 无 BOM 的 `release/updates.json`（包含 `version`、`runtime`、`channel`、`downloadUrl`、小写 `sha256` 与整数 `size`），并补充 `IsOfficialManifestUrl`、`SanitizeHttpEtag` 与清单格式一致性单测。

## 升级提示

- 本修复需在首次从旧版（`v2.5.1` 及更早版本）升级至 `v2.5.2` 后生效；若旧版在共享 IP 下仍触发 GitHub API 限流，请直接通过下方官方链接手动下载安装包覆盖升级（保留全部现有偏好与待办数据）。
- 安装包未数字签名，运行前请核对文件大小和 SHA-256。

## 升级与下载

正式发布后，可从 [HaloDesk 官方发布页](https://github.com/YiRune/HaloDesk/releases) 下载安装包与校验文件：

- 安装包：[HaloDesk-Setup-2.5.2.exe](https://github.com/YiRune/HaloDesk/releases/download/v2.5.2/HaloDesk-Setup-2.5.2.exe)
- 文件大小：`30457568` 字节（`29.05 MiB`）
- SHA-256：`5C9A363EBD64CD805DCA36E9124A3A28DD80E0E12AC3497B4BF6DA3B8C470A97`
- 校验文件：`HaloDesk-Setup-2.5.2.exe.sha256`、`updates.json`
