# Moonlight LightUI for Windows

[English](README_EN.md) | 简体中文

> 基于 [moonlight-stream/moonlight-qt](https://github.com/moonlight-stream/moonlight-qt) 与 [qiin2333/moonlight-qt](https://github.com/qiin2333/moonlight-qt)（`v6.5.11`）深度重构的 Windows 现代浅色桌面远控客户端，新增**双向加密文件传输**与独立轻量被控端**上传伴侣服务（Upload Companion）**。

---

## 核心特性

### 现代浅色桌面远控界面
- **直连桌面免应用列表**：首页聚焦已配对主机卡片与直连桌面启动，省去传统游戏库二级跳转，面向日常桌面办公与轻量远控运维。
- **现代浅色圆角设计 & 自定义壁纸**：Windows 11 DWM 原生圆角窗口、现代浅色高对比配色与下拉菜单；支持自定义本地封面/壁纸以及 Bing 每日壁纸自动拉取与容错回退。
- **自定义拖拽排序底部工具栏**：设备详情页底部快捷工具栏支持拖拽排序并持久化保存，常用诊断、地址选择、显示目标、文件传输、远程电源等一键直达。
- **本机回环防误杀过滤**：精准识别本机所有活动网卡地址（IPv4、IPv6 临时地址、Link-Local 作用域、mDNS 与共享公网 WAN），自动过滤本机回环而不误伤同名/同网段的真实远端主机。

### 沉浸式串流交互与稳定性
- **清爽无冗余快捷键的级联菜单**：窗口态 40 dp 顶部控制栏与全屏态左上角悬浮球共享一套白底圆角双层级联菜单，自带边缘防裁剪翻转、悬停桥接防误关与常用画质/帧率/码率即时调节。
- **失焦保顶栏 & 最小化切回键鼠无缝恢复**：窗口化串流在失去焦点时保持顶栏可见便于随时操作；从最小化或 Alt+Tab 切回串流窗口后自动重建焦点并恢复键鼠捕获，避免“画面回来但键鼠失灵”。
- **1 秒节奏右下角紧凑网络浮层**：实时呈现串流时长、帧率、接收码率、RTT 延迟、解码耗时、丢帧率与分辨率，不伪造非实测指标。
- **远程重启 / 关机与防自动重连屏障**：支持一键发起远端主机重启或关机，触发后自动竖起断开意图屏障（Power Disconnect Fence），防止客户端在主机关机/重启期间误触发自动重连。

### 双向加密文件传输（客户端 + 独立伴侣服务）
- **双栏文件管理器（本机 ↔ 远端）**：原生兼容 Foundation Sunshine `48020` 端口只读目录浏览与流式下载，无任何广告或会员限制。
- **本机 → 远端流式上传 & 新建文件夹**：在被控端部署本仓库自带的独立轻量伴侣服务（`companion/`）后，即可解锁**本机到远端分块流式上传**、**远端新建目录**、**重名自动改名防覆盖**、**中断恢复**与**大文件零内存飙升**体验。
- **零改造 Sunshine**：伴侣服务以独立 Windows 服务运行，不修改 Sunshine 任何源码或配置文件，原有只读下载链路完全独立。

---

## 普通用户 3 步快速上手

### 1. 客户端（控制端，Windows x64）
1. 前往本仓库 **GitHub Releases** 页面下载便携包 `Moonlight-LightUI-Portable-x64-v6.5.11-r1.zip`。
2. 解压到任意目录，直接双击 `Moonlight.exe` 启动，按提示与被控端 Sunshine 配对即可直连桌面。
3. 如仅需远控和“从被控端下载文件”，到此已全部就绪。

### 2. 被控端上传伴侣（可选，仅在需要“向被控端上传文件”时安装）
1. 在被控端电脑下载 `Moonlight-Upload-Companion-win-x64-v1.0.0.zip` 并完整解压到任意目录。
2. 双击 **`一键安装.bat`**（自动请求管理员权限），按中文交互提示完成 2 步授权：
   - 勾选允许写入的 Sunshine 共享文件夹；
   - 勾选允许向本机上传的已配对客户端设备。
3. 安装向导会自动完成证书导入与私钥最小授权、注册 Windows 开机自启服务、放行 TCP `48021` 入站端口并完成健康自检。

### 3. 开始双向传输
- 回到客户端，打开目标主机右上角/工具栏中的 **文件传输**，即可在双栏窗口中自由双向传输文件与新建远端目录。
- 如需卸载伴侣服务，在被控端双击 **`一键卸载.bat`** 即可完整清理服务、防火墙规则与伴侣程序（**绝不删除您已上传的文件，也不触碰 Sunshine 原配置文件与证书**）。

> **网络说明**：局域网与异地组网（Tailscale / ZeroTier 等）开箱即用；如需公网直连上传，只需在路由器额外端口转发 TCP `48021` 即可。

---

## 安全架构简述（上传伴侣）

详情见 [companion/README.md](companion/README.md)：
- **单端口 mTLS 双向认证（默认 TCP `48021`）**：直接复用 Sunshine 已有服务器证书与已配对客户端白名单证书，未配对或未显式授权的客户端在 TLS 握手阶段即被拒绝。
- **默认全只读、显式双重授权**：未在配置中同时明确授予“共享目录 ID”与“具体客户端指纹”的写入权限前，任何上传与建目录请求一律拒绝；禁止绑定系统盘根目录、系统/配置目录、SMB 共享或符号链接。
- **NTFS 句柄级防重解析点逃逸**：所有路径校验与写入基于真实 NTFS 句柄与防重解析点检查（拦截 `..`、绝对路径、UNC、ADS 备用数据流、保留设备名、Junction/Symlink 逃逸），且错误响应永不泄露宿主机绝对路径。
- **崩溃可恢复与防覆盖**：采用单并发顺序分块（≤ 1 MiB/块）、`.part` 临时文件与持久化日志提交收据；重名冲突默认自动重命名，绝不覆盖已有目标文件。

---

## 开发者从源码构建

### 仓库结构
```text
.
├── app/              # Qt 6 / QML / C++ 客户端源码（含浅色界面、串流控制栏与上传客户端）
├── companion/        # 独立 .NET 10 被控端上传伴侣服务、一键安装脚本与安全回环测试
├── file-mapping/     # Foundation Sunshine 48020 文件映射协议客户端
├── tests/            # QtTest 自动化单元测试与离屏渲染验证套件
├── LICENSE           # GNU General Public License v3.0
└── README.md
```

### 1. 构建 Windows 客户端（Qt 6 + MSVC x64）
前置环境：
- Visual Studio 2022（含 `Desktop development with C++` / x64 Build Tools）
- Qt 6.x MSVC 2022 64-bit（含 `Qt Quick`、`Qt Quick Controls 2`、`Qt SVG`、`Qt Network`）
- 初始化子模块并准备第三方依赖库（详见 `setup-deps.ps1`）：

```powershell
git submodule update --init --recursive
# 在 VS2022 x64 Native Tools Command Prompt 中执行：
qmake moonlight-qt.pro CONFIG+=release
nmake /NOLOGO
```

运行客户端核心回归测试（示例）：
```powershell
# 双向文件传输 UI 与 QML 静态检查（支持 -QtBin / -Vcvars / -OpenSslDir 参数或环境变量）
pwsh -File .\tests\rc3_file_transfer\verify-rc5.ps1 -QtBin "<path-to-qt6-bin>"

# 上传传输协议与队列引擎测试
pwsh -File .\tests\rc5_upload_transport\verify.ps1 -QtBin "<path-to-qt6-bin>"
```

### 2. 构建与验证上传伴侣（.NET 10 SDK）
前置环境：Windows x64 + .NET 10 SDK。

```powershell
# 构建独立单文件并运行 26 项安全与传输回环测试（全隔离临时目录，不修改本机 Sunshine）
pwsh -File .\companion\ops\verify.ps1 -Mode Loopback

# 打包绿色发布 ZIP 与 SHA256SUMS
pwsh -File .\companion\ops\package-companion.ps1
```

---

## 上游致谢与开源许可

本项目的客户端基于以下优秀开源项目二次开发与增强：
- 上游项目：[moonlight-stream/moonlight-qt](https://github.com/moonlight-stream/moonlight-qt)
- 增强基线：[qiin2333/moonlight-qt](https://github.com/qiin2333/moonlight-qt)（`v6.5.11`）
- 配套服务端：[LizardByte/Sunshine](https://github.com/LizardByte/Sunshine) 与 [qiin2333/Sunshine](https://github.com/qiin2333/Sunshine)（Foundation Sunshine）

本项目整体遵循 **GNU General Public License v3.0 (GPL-3.0)** 开源协议，完整许可文本见根目录 [LICENSE](LICENSE)。任何基于本仓库的二次分发与修改均须遵守 GPL-3.0 条款并公开对应源码。
