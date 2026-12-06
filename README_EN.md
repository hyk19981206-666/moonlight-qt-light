# Moonlight LightUI for Windows

English | [简体中文](README.md)

> A modern light-themed Windows remote desktop client refactored on top of [moonlight-stream/moonlight-qt](https://github.com/moonlight-stream/moonlight-qt) and [qiin2333/moonlight-qt](https://github.com/qiin2333/moonlight-qt) (`v6.5.11`), featuring **bidirectional encrypted file transfer** and a standalone lightweight host-side **Upload Companion** service.

---

## Key Features

### Modern Light Desktop UI
- **Direct Desktop Launch**: Streamlines the home workspace around paired hosts and one-click desktop launch instead of a game-library-first flow, tailored for daily remote desktop work and administration.
- **Modern Light Rounded Aesthetic & Custom Wallpapers**: Native Windows 11 DWM rounded corners, high-contrast light cards and dropdowns, custom local covers/wallpapers, and optional Bing Daily Wallpaper fetching with resilient fallback.
- **Customizable Drag-to-Reorder Toolbar**: Reorder frequently used host actions (connection diagnostics, address selection, display target, file transfer, remote power, stream settings) directly on the device toolbar with persistent storage.
- **Self-Host Loopback Filter**: Accurately detects all active local network interfaces (IPv4, temporary IPv6, scoped link-local, mDNS, and shared WAN) to hide local loopback entries without falsely hiding remote hosts that share a hostname or subnet.

### Stream Control & Reliability
- **Clean 2-Level Cascade Stream Menu**: Windowed 40 dp top control bar and fullscreen top-left floating ball share a unified white rounded cascade menu without cluttered shortcut labels, complete with edge-aware auto-flip, hover-bridge protection, and live quality/bitrate/FPS controls.
- **Unfocused Titlebar Persistence & Seamless Minimize/Restore Recovery**: Keeps the windowed stream control bar visible when unfocused, and reliably reconciles window focus and mouse/keyboard capture after minimizing or Alt+Tab switching.
- **1-Second Cadence Compact Network Overlay**: Live bottom-right overlay showing duration, FPS, receive bitrate, RTT latency, decode time, frame loss, and resolution—strictly backed by real telemetry.
- **Remote Restart / Shutdown with Auto-Reconnect Fence**: Trigger host reboot or shutdown directly from the client with a power disconnect fence that prevents unwanted auto-reconnect loops while the host is going down.

### Bidirectional Encrypted File Transfer (Client + Standalone Companion)
- **Dual-Pane File Manager (Local ↔ Remote)**: Fully compatible with Foundation Sunshine port `48020` read-only browsing and streaming downloads, with a clean ad-free interface.
- **Local → Remote Streaming Upload & Folder Creation**: Deploy the included standalone companion (`companion/`) on the host to unlock **chunked streaming uploads**, **remote directory creation**, **auto-rename conflict protection**, **crash recovery**, and **constant low memory usage for large files**.
- **Zero Modifications to Sunshine**: The companion runs as an independent Windows service and leaves Sunshine's binaries, configs, and read-only download channel completely untouched.

---

## Quick Start (3 Steps)

### 1. Client (Controller PC, Windows x64)
1. Download `Moonlight-LightUI-Portable-x64-v6.5.11-r1.zip` from **GitHub Releases**.
2. Extract to any folder and launch `Moonlight.exe`, then pair with your Sunshine host.
3. If you only need remote desktop control and downloading files from the host, you are ready to go.

### 2. Host Upload Companion (Optional — Required Only for Client → Host Uploads)
1. Download `Moonlight-Upload-Companion-win-x64-v1.0.0.zip` on the host PC and extract the entire archive.
2. Double-click **`一键安装.bat`** (elevates automatically) and complete two interactive selections:
   - Choose which Sunshine shared folders allow uploads;
   - Choose which paired Moonlight clients are authorized to upload.
3. The wizard provisions the certificate with least-privilege private key ACLs, registers the delayed-auto Windows service, opens TCP port `48021` in Windows Firewall, and verifies service health automatically.

### 3. Transfer Files Both Ways
- Open **File Transfer** for your paired host in the client to browse, download, upload, and create remote folders in the dual-pane window.
- To uninstall the companion on the host, double-click **`一键卸载.bat`**. It cleanly removes the service, firewall rule, binary, and companion-owned certificate copy—**never touching your uploaded files or Sunshine's original config/PEM certificates**.

> **Networking**: Works out of the box over LAN and overlay VPNs (Tailscale, ZeroTier, etc.). For direct internet uploads, simply forward TCP port `48021` on your router.

---

## Security Architecture (Upload Companion)

See [companion/README.md](companion/README.md) for full details:
- **Single-Port mTLS (`TCP 48021`)**: Reuses Sunshine's existing server certificate and paired client certificates. Unpaired or unauthorized clients are rejected during TLS handshake.
- **Read-Only by Default with Explicit Dual Authorization**: No shared mapping is writable until both the mapping ID and the specific paired client fingerprint are explicitly granted. System drive roots, OS/config directories, SMB shares, and symlinks/junctions are strictly rejected.
- **NTFS Handle-Level Reparse-Point Protection**: Guards against `..` traversal, absolute/UNC paths, NTFS Alternate Data Streams (`:stream`), reserved DOS device names, and junction/symlink escapes. Error responses never leak host filesystem paths.
- **Crash-Safe & Non-Destructive**: Sequential single-chunk uploads (≤ 1 MiB/chunk), `.part` staging files, and durable journaled commit receipts. Naming conflicts auto-rename rather than overwriting existing files.

---

## Building from Source

### Repository Layout
```text
.
├── app/              # Qt 6 / QML / C++ client source (Light UI, stream bar, upload client)
├── companion/        # Standalone .NET 10 host upload companion, installers, and loopback test suite
├── file-mapping/     # Foundation Sunshine 48020 file mapping client
├── tests/            # QtTest automated unit & offscreen rendering test suites
├── LICENSE           # GNU General Public License v3.0
└── README.md
```

### 1. Client (Windows x64, Qt 6 + MSVC 2022)
Prerequisites:
- Visual Studio 2022 (`Desktop development with C++`, x64 Build Tools)
- Qt 6.x MSVC 2022 64-bit (`Qt Quick`, `Qt Quick Controls 2`, `Qt SVG`, `Qt Network`)
- Submodules and prebuilt dependencies (`setup-deps.ps1`):

```powershell
git submodule update --init --recursive
# From VS2022 x64 Native Tools Command Prompt:
qmake moonlight-qt.pro CONFIG+=release
nmake /NOLOGO
```

Run client test suites:
```powershell
pwsh -File .\tests\rc3_file_transfer\verify-rc5.ps1 -QtBin "<path-to-qt6-bin>"
pwsh -File .\tests\rc5_upload_transport\verify.ps1 -QtBin "<path-to-qt6-bin>"
```

### 2. Upload Companion (.NET 10 SDK, Windows x64)
```powershell
# Publish single-file receiver and run 26 loopback security & transfer tests in an isolated temp dir
pwsh -File .\companion\ops\verify.ps1 -Mode Loopback

# Build distributable companion ZIP + SHA256SUMS
pwsh -File .\companion\ops\package-companion.ps1
```

---

## Upstream Attribution & License

This project builds upon:
- [moonlight-stream/moonlight-qt](https://github.com/moonlight-stream/moonlight-qt)
- [qiin2333/moonlight-qt](https://github.com/qiin2333/moonlight-qt) (`v6.5.11`)
- Companion host ecosystem: [LizardByte/Sunshine](https://github.com/LizardByte/Sunshine) & [qiin2333/Sunshine](https://github.com/qiin2333/Sunshine) (Foundation Sunshine)

Licensed under the **GNU General Public License v3.0 (GPL-3.0)**. See [LICENSE](LICENSE) for the complete license text.
