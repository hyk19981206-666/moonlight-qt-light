# Moonlight 上传伴侣服务（Upload Companion）

## 一、普通用户一键安装 / 卸载（推荐）

1. 将压缩包完整解压到任意目录。
2. 双击 **`一键安装.bat`**（自动请求管理员权限），按中文提示完成 2 个简单选择即可：
   - **选择允许上传写入的共享文件夹**（自动读取 Sunshine 已配置的共享目录，默认只开放你选中的目录，绝不开放系统目录）。
   - **选择允许向本机传文件的已配对 Moonlight 设备**（自动读取 Sunshine 已配对列表）。
   - 安装向导会自动调用 `Companion.exe --provision-cert` 将 Sunshine 证书导入本机证书库并仅授权给 `NT SERVICE\MoonlightUUCompanion`、注册开机自启服务、放行专属 TCP 入站端口（默认 `48021`）并完成自检启动。
   - 局域网或异地组网（Tailscale / ZeroTier / 蒲公英等）无需额外设置；如需公网直连上传，仅需在路由器多转发这 1 个 TCP 端口。
   - 日后新增共享文件夹或新配对设备时，再次双击 **`一键安装.bat`** 即可无缝更新配置并重启服务。
3. 需要卸载时，双击 **`一键卸载.bat`**：自动停止并删除服务、移除专属防火墙规则、移除伴侣程序及伴侣导入的证书副本（**绝不删除您已上传的文件，也不触碰 Sunshine 原配置文件与 PEM 证书**）。

## 二、内置证书配置子命令

- 导入证书并授予服务账户私钥只读权限（内存 PFX 转换后立即清零，不落盘临时 PFX）：
  ```powershell
  Companion.exe --provision-cert --cert "<cacert.pem>" --key "<cakey.pem>" --store LocalMachine --grant-account "NT SERVICE\MoonlightUUCompanion"
  ```
  成功时向 stdout 输出单行 JSON：`{"thumbprint":"<40-hex-upper>","reused":true|false,"keyAclGranted":true|false,"keyPathFound":true|false}`。
- 安全移除指定指纹的存储证书副本（绝不触碰原始 PEM 文件）：
  ```powershell
  Companion.exe --remove-cert --thumbprint "<40-hex>" --store LocalMachine
  ```
  成功时向 stdout 输出单行 JSON：`{"removed":true|false}`。

## 三、架构安全说明与高级手工运维

- Win-x64 self-contained .NET 10 HTTPS receiver. Loopback is the default in manual scripts (`install-companion.ps1`); no mapping is writable until the operator grants both its ID and the individual paired client.
- Keep the installed executable and policy/journal under directories writable only by administrators and the dedicated service identity as appropriate. The service needs only data-directory permissions for its explicitly approved mapped roots and read-only access to the approved Sunshine state/config inputs. Prefer an explicitly provisioned non-exportable certificate container. No secrets in the package or sample.
- No changes to Sunshine. Its existing read/download channel is independent. Do not assign the companion the entire system disk, a system/config directory, an SMB share or a link.
- In the private policy (`C:\ProgramData\MoonlightUUCompanion\companion.json`) set the current read-only Sunshine configuration and paired state paths; configure either an approved Windows My-store certificate locator or the matching explicitly authorized PEM paths. When the identity or mapping root changes, suspend writes, update policy, and restart after re-verification. An unreadable or malformed source is not replaced by cached authority.
- The receiving API uses one sequential chunk at a time (maximum 1 MiB); offset/size are decimal strings. Report success only after the committed receipt. Keep the previously published file on namespace conflicts. No root, certificate, host, or request body is printed by the application.
- If a commit request or response was interrupted, query the original bound session ID before restarting the transfer. Terminal receipts are retained for at least 24 hours. Crash recovery acts only on a matching journaled identity and never deletes a published destination. A `.part` not proven owned is intentionally not auto-deleted.
- Smoke: `Companion.exe --health-check --config <approved-policy-path>` (or `health-check.ps1`).
- Development loopback entry: `pwsh -File .\companion\ops\verify.ps1 -Mode Loopback`. Only synthetic fixture identities are created under a temporary work directory (override with `-Work <dir>`). Run from the repository root.
