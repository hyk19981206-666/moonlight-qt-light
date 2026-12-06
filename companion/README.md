# Moonlight Upload Companion（被控端上传伴侣服务）

独立的 Windows x64 `.NET 10` 单文件 HTTPS/mTLS 接收服务，用于与 Moonlight LightUI 客户端协同，在不修改 Sunshine 源码或配置的前提下，为被控端提供安全的**本机 → 远端流式文件上传**与**远端新建目录**能力。

---

## 目录结构

```text
companion/
├── receiver/                 # .NET 10 单文件 HTTPS/mTLS 接收服务源码
│   ├── Companion.csproj
│   ├── Program.cs            # 主入口、HTTPS mTLS 监听与 REST 上传路由
│   ├── Policy.cs             # 策略加载、Sunshine 配置/配对白名单只读解析与双重授权校验
│   ├── UploadStore.cs        # 顺序分块写入、.part 隔离、重名防覆盖与崩溃恢复日志
│   ├── SafeNtfs.cs           # Win32/NTFS 句柄级路径安全校验与重解析点逃逸拦截
│   ├── CertProvision.cs      # --provision-cert / --remove-cert 内存 PFX 导入与最小私钥 ACL
│   └── Scm.cs                # Windows 服务控制管理器（SCM）集成
├── ops/                      # 安装、卸载、健康检查、打包与验证脚本
│   ├── 一键安装.bat           # 普通用户双击入口（自动提权调用 install-easy.ps1）
│   ├── 一键卸载.bat           # 普通用户双击入口（自动提权调用 uninstall-easy.ps1）
│   ├── install-easy.ps1      # 中文交互式安装/更新向导
│   ├── uninstall-easy.ps1    # 完整卸载脚本（不删用户文件，不触碰 Sunshine 原配置）
│   ├── install-companion.ps1 # 运维手工安装脚本（默认仅监听 Loopback）
│   ├── uninstall-companion.ps1
│   ├── health-check.ps1      # 服务配置与运行状态自检
│   ├── companion.example.json# 策略文件示例
│   ├── verify.ps1            # 自动化编译 + 26 项安全回环测试入口
│   ├── package-companion.ps1 # 发布包打包脚本（生成 ZIP 与 SHA256SUMS）
│   └── README.md             # 随发布 ZIP 分发的精简安装与运维说明
└── tests/                    # 独立回环集成与对抗测试套件（26 项）
    ├── Loopback.csproj
    └── Program.cs
```

---

## 一键安装与卸载（普通用户）

1. 将发布包 `Moonlight-Upload-Companion-win-x64-v1.0.0.zip` 完整解压到任意目录。
2. 双击 **`ops\一键安装.bat`**（或发布包根目录中的 `一键安装.bat`），按提示：
   - 勾选允许写入的 Sunshine 共享目录；
   - 勾选允许上传的已配对 Moonlight 客户端设备。
3. 安装完成后服务将自动注册为开机延迟自启（`MoonlightUUCompanion`），默认监听 TCP `48021` 并自动配置 Windows 防火墙入站规则。
4. 如需更改授权目录或新增已配对客户端，重新双击 **`一键安装.bat`** 即可无痛更新。
5. 如需卸载，双击 **`一键卸载.bat`** 即可清理服务、防火墙规则、伴侣程序及伴侣导入的证书副本（**绝不删除用户已上传文件，也不修改 Sunshine 原配置文件或 PEM 证书**）。

---

## 高级运维与命令行工具

- **手动安装（默认仅绑定 `127.0.0.1`）**：使用 `ops\install-companion.ps1` 并结合 `ops\companion.example.json` 配置 `C:\ProgramData\MoonlightUUCompanion\companion.json`。
- **健康自检**：
  ```powershell
  Companion.exe --health-check --config "C:\ProgramData\MoonlightUUCompanion\companion.json"
  # 或
  pwsh -File .\companion\ops\health-check.ps1
  ```
- **内置证书管理子命令**（内存 PFX 转换后立即清零，不落盘临时密钥文件）：
  ```powershell
  Companion.exe --provision-cert --cert "<cacert.pem>" --key "<cakey.pem>" --store LocalMachine --grant-account "NT SERVICE\MoonlightUUCompanion"
  Companion.exe --remove-cert --thumbprint "<40-hex>" --store LocalMachine
  ```

---

## 安全模型

1. **强制 mTLS 双向认证**：复用 Sunshine 服务器证书与配对客户端证书白名单，未配对或未授权指纹在 TLS 握手或请求鉴权阶段直接拒绝。
2. **默认全只读、双重显式授权**：共享目录必须同时满足（a）存在于 Sunshine `file_mappings` 且路径合规；（b）在 `companion.json` 中被显式授予可写；（c）发起请求的客户端指纹被显式授权。
3. **防目录穿越与重解析点逃逸**：拒绝 `..`、绝对路径、UNC、NTFS ADS（`:stream`）、Windows 保留设备名（`CON`/`NUL`/`COM1` 等）、尾随空格/点号，以及目录链路中的 Junction / Symlink 重解析点；禁止绑定系统盘根目录、系统/配置目录或网络共享。
4. **流式顺序写入与非破坏提交**：单次分块上限 `1 MiB`，以十进制字符串传递 `offset` / `size`；先写入隔离 `.part` 文件并校验 SHA-256，提交时遇到同名文件自动安全重命名，绝不静默覆盖既有文件；响应正文绝不泄露宿主机真实路径。

---

## 本地构建与自动化自测

前置环境：Windows x64 + `.NET 10 SDK`。在仓库根目录运行：

```powershell
# 编译发布单文件 Companion.exe 并执行 26 项安全与传输回环测试
pwsh -File .\companion\ops\verify.ps1 -Mode Loopback

# 可选：指定隔离工作目录（默认使用系统临时目录）
pwsh -File .\companion\ops\verify.ps1 -Mode Loopback -Work "C:\temp\companion-verify"

# 打包发布 ZIP 与 SHA256SUMS
pwsh -File .\companion\ops\package-companion.ps1
```
