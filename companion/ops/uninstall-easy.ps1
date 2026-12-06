#requires -Version 5.1
[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'

function Pause-Exit {
    param([int]$Code = 0)
    Write-Host ''
    try {
        $null = Read-Host '按回车键关闭窗口'
    } catch {
        # 非交互主机忽略
    }
    exit $Code
}

function Test-IsAdministrator {
    $identity = [System.Security.Principal.WindowsIdentity]::GetCurrent()
    $principal = New-Object System.Security.Principal.WindowsPrincipal($identity)
    return $principal.IsInRole([System.Security.Principal.WindowsBuiltInRole]::Administrator)
}

function Ensure-Administrator {
    if (Test-IsAdministrator) {
        return
    }
    Write-Host '正在请求管理员权限，请在弹出的提示框中点击“是”...' -ForegroundColor Yellow
    $psExe = Join-Path $env:SystemRoot 'System32\WindowsPowerShell\v1.0\powershell.exe'
    if (-not (Test-Path -LiteralPath $psExe -PathType Leaf)) {
        $psExe = (Get-Process -Id $PID).Path
    }
    $scriptPath = $MyInvocation.PSCommandPath
    if ([string]::IsNullOrEmpty($scriptPath)) {
        $scriptPath = $PSCommandPath
    }
    $argList = @(
        '-NoProfile',
        '-ExecutionPolicy', 'Bypass',
        '-File', ('"' + $scriptPath + '"')
    )
    try {
        Start-Process -FilePath $psExe -Verb RunAs -ArgumentList $argList | Out-Null
        exit 0
    } catch {
        Write-Host ''
        Write-Host '未能获取管理员权限（可能取消了授权提示），卸载已取消。' -ForegroundColor Red
        Pause-Exit -Code 1
    }
}

function Stop-ServiceAndWait {
    param(
        [string]$ServiceName,
        [int]$TimeoutSeconds = 15
    )
    $svcObj = Get-Service -Name $ServiceName -ErrorAction SilentlyContinue
    if ($null -eq $svcObj) { return }
    if ($svcObj.Status -ne [System.ServiceProcess.ServiceControllerStatus]::Stopped) {
        Stop-Service -Name $ServiceName -Force -ErrorAction Stop
    }
    $deadline = (Get-Date).AddSeconds($TimeoutSeconds)
    while ((Get-Date) -lt $deadline) {
        $svcObj.Refresh()
        if ($svcObj.Status -eq [System.ServiceProcess.ServiceControllerStatus]::Stopped) {
            Start-Sleep -Milliseconds 300
            return
        }
        Start-Sleep -Milliseconds 300
    }
    throw '等待上传伴侣服务停止超时，请重试或手动停止服务。'
}

# --- 入口逻辑 ---
Ensure-Administrator

try { Clear-Host } catch {}

Write-Host '============================================================' -ForegroundColor Cyan
Write-Host '          Moonlight 上传伴侣 — 一键卸载向导' -ForegroundColor Cyan
Write-Host '============================================================' -ForegroundColor Cyan
Write-Host '卸载仅移除上传伴侣程序、系统服务、专属防火墙规则与伴侣导入的证书副本。'
Write-Host '绝不会删除您已上传的任何文件，也不会触碰 Sunshine 的任何文件或设置。'
Write-Host ''

$svcName = 'MoonlightUUCompanion'
$programDir = Join-Path $env:ProgramFiles $svcName
$dataDir = Join-Path $env:ProgramData $svcName
$installedExe = Join-Path $programDir 'Companion.exe'
$pkgExe = Join-Path $PSScriptRoot 'Companion.exe'
$metaPath = Join-Path $dataDir 'install-meta.json'
$scExe = Join-Path $env:SystemRoot 'System32\sc.exe'

try {
    $confirm = Read-Host '确认要卸载 Moonlight 上传伴侣吗？(输入 Y 确认卸载，其他键取消)'
    if ($null -eq $confirm -or -not ($confirm.Trim().Equals('Y', [StringComparison]::OrdinalIgnoreCase) -or $confirm.Trim().Equals('YES', [StringComparison]::OrdinalIgnoreCase))) {
        Write-Host '已取消卸载，未做任何改动。' -ForegroundColor Yellow
        Pause-Exit -Code 0
    }

    # 1. 停止并删除 Windows 服务
    Write-Host ''
    Write-Host '[1/5] 正在停止并删除 Windows 服务...' -ForegroundColor White
    $svcObj = Get-Service -Name $svcName -ErrorAction SilentlyContinue
    if ($null -ne $svcObj) {
        Stop-ServiceAndWait -ServiceName $svcName -TimeoutSeconds 15
        $scOut = & $scExe delete $svcName 2>&1
        if ($LASTEXITCODE -ne 0) {
            throw ('删除 Windows 服务失败：' + ($scOut -join ' '))
        }
        Write-Host '      服务已停止并删除。' -ForegroundColor Green
    } else {
        Write-Host '      未检测到已安装的服务，跳过。' -ForegroundColor Yellow
    }

    # 2. 删除专属防火墙规则
    Write-Host '[2/5] 正在清理专属防火墙规则...' -ForegroundColor White
    $fwRule = Get-NetFirewallRule -Name $svcName -ErrorAction SilentlyContinue
    if ($null -ne $fwRule) {
        Remove-NetFirewallRule -Name $svcName -ErrorAction Stop
        Write-Host '      防火墙规则已移除。' -ForegroundColor Green
    } else {
        Write-Host '      未检测到防火墙规则，跳过。' -ForegroundColor Yellow
    }

    # 3. 如 install-meta.json 记录了伴侣导入的证书副本（非复用），先调用 --remove-cert 安全清理
    Write-Host '[3/5] 正在检查伴侣证书副本...' -ForegroundColor White
    $certRemovedMsg = '未记录由伴侣导入的证书副本，跳过（Sunshine 原证书文件完全不受影响）。'
    if (Test-Path -LiteralPath $metaPath -PathType Leaf) {
        try {
            $meta = Get-Content -LiteralPath $metaPath -Raw -Encoding UTF8 | ConvertFrom-Json
            if ($meta -and $meta.certOwnedByCompanion -eq $true -and -not [string]::IsNullOrWhiteSpace($meta.thumbprint)) {
                $tp = ([string]$meta.thumbprint).Trim()
                $storeLoc = 'LocalMachine'
                if (-not [string]::IsNullOrWhiteSpace($meta.storeLocation)) {
                    $storeLoc = ([string]$meta.storeLocation).Trim()
                }
                $helperExe = $null
                if (Test-Path -LiteralPath $installedExe -PathType Leaf) {
                    $helperExe = $installedExe
                } elseif (Test-Path -LiteralPath $pkgExe -PathType Leaf) {
                    $helperExe = $pkgExe
                }

                if ($null -ne $helperExe -and $tp -match '^[0-9A-Fa-f]{40}$') {
                    $rmOut = & $helperExe --remove-cert --thumbprint $tp --store $storeLoc 2>&1
                    if ($LASTEXITCODE -eq 0) {
                        $certRemovedMsg = '已安全移除伴侣导入的证书副本（Sunshine 原 PEM 文件完整保留）。'
                    } else {
                        $certRemovedMsg = '清理证书副本时返回非零状态（退出码 ' + $LASTEXITCODE + '），不影响卸载继续。'
                    }
                } else {
                    $certRemovedMsg = '未找到 Companion.exe 辅助程序，跳过证书副本清理。'
                }
            } elseif ($meta -and $meta.certOwnedByCompanion -eq $false) {
                $certRemovedMsg = '当前证书为本机原有复用证书，已完整保留未删除。'
            }
        } catch {
            $certRemovedMsg = '读取证书元数据失败，已跳过证书清理（不影响其他卸载步骤）。'
        }
    }
    Write-Host ('      ' + $certRemovedMsg) -ForegroundColor Green

    # 4. 删除程序目录
    Write-Host '[4/5] 正在删除程序目录...' -ForegroundColor White
    if (Test-Path -LiteralPath $programDir) {
        Remove-Item -LiteralPath $programDir -Recurse -Force -ErrorAction Stop
        Write-Host ('      已删除：' + $programDir) -ForegroundColor Green
    } else {
        Write-Host '      程序目录不存在，跳过。' -ForegroundColor Yellow
    }

    # 5. 询问是否删除配置与日志目录（默认保留）
    Write-Host '[5/5] 配置与日志目录处理' -ForegroundColor White
    if (Test-Path -LiteralPath $dataDir) {
        Write-Host ('      检测到配置与日志目录：' + $dataDir)
        $delData = Read-Host '是否同时删除该配置与日志目录？(直接回车 = 保留；输入 Y 删除。已上传文件和 Sunshine 文件绝不会被删)'
        if ($null -ne $delData -and ($delData.Trim().Equals('Y', [StringComparison]::OrdinalIgnoreCase) -or $delData.Trim().Equals('YES', [StringComparison]::OrdinalIgnoreCase))) {
            Remove-Item -LiteralPath $dataDir -Recurse -Force -ErrorAction Stop
            Write-Host '      已删除配置与日志目录。' -ForegroundColor Green
        } else {
            Write-Host '      已保留配置与日志目录。' -ForegroundColor Yellow
        }
    } else {
        Write-Host '      配置与日志目录不存在，跳过。' -ForegroundColor Yellow
    }

    Write-Host ''
    Write-Host '============================================================' -ForegroundColor Green
    Write-Host '               卸载已完成！' -ForegroundColor Green
    Write-Host '============================================================' -ForegroundColor Green
    Write-Host '  您已上传的所有文件以及 Sunshine 的全部配置与证书均完整保留。'
    Pause-Exit -Code 0
} catch {
    Write-Host ''
    Write-Host '卸载过程中出现错误：' -ForegroundColor Red
    Write-Host ('  ' + $_.Exception.Message) -ForegroundColor Red
    Pause-Exit -Code 1
}
