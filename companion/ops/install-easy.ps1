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
        Write-Host '未能获取管理员权限（可能取消了授权提示），安装已取消。' -ForegroundColor Red
        Pause-Exit -Code 1
    }
}

function Sanitize-DisplayText {
    param([string]$Text)
    if ($null -eq $Text) { return '' }
    return [regex]::Replace($Text, '[\p{C}]', '?')
}

function Test-IsRestrictedMappingPath {
    param(
        [string]$MappingPath,
        [string]$SunshineConfigDir,
        [string]$JournalDir
    )
    if ([string]::IsNullOrWhiteSpace($MappingPath)) { return $true }
    if (-not [System.IO.Path]::IsPathRooted($MappingPath)) { return $true }
    if ($MappingPath.StartsWith('\\')) { return $true }

    $blockedRoots = @(
        [Environment]::GetFolderPath('Windows'),
        [Environment]::GetFolderPath('ProgramFiles'),
        [Environment]::GetFolderPath('ProgramFilesX86'),
        [Environment]::GetFolderPath('CommonApplicationData'),
        [Environment]::GetFolderPath('CommonStartup'),
        [Environment]::GetFolderPath('Startup'),
        $SunshineConfigDir,
        $JournalDir
    )
    $p = $MappingPath.TrimEnd('\')
    foreach ($root in $blockedRoots) {
        if ([string]::IsNullOrWhiteSpace($root) -or $root.Length -le 3) { continue }
        $r = $root.TrimEnd('\')
        if ($p.Equals($r, [StringComparison]::OrdinalIgnoreCase) -or
            $p.StartsWith($r + '\', [StringComparison]::OrdinalIgnoreCase) -or
            $r.StartsWith($p + '\', [StringComparison]::OrdinalIgnoreCase)) {
            return $true
        }
    }
    $blockedSegments = @('Windows', 'Program Files', 'Program Files (x86)', 'ProgramData', 'Startup', 'Sunshine')
    foreach ($seg in $MappingPath.Split('\')) {
        foreach ($bad in $blockedSegments) {
            if ($seg.Equals($bad, [StringComparison]::OrdinalIgnoreCase)) {
                return $true
            }
        }
    }
    return $false
}

function Get-CertSha256Fingerprint {
    param([string]$PemText)
    if ([string]::IsNullOrWhiteSpace($PemText)) {
        throw '设备证书内容为空。'
    }
    $body = $PemText -replace '-----BEGIN CERTIFICATE-----|-----END CERTIFICATE-----|\s', ''
    $der = [Convert]::FromBase64String($body)
    $sha = [System.Security.Cryptography.SHA256]::Create()
    try {
        $hash = $sha.ComputeHash($der)
        return ([BitConverter]::ToString($hash)).Replace('-', '').ToLowerInvariant()
    } finally {
        $sha.Dispose()
    }
}

function Invoke-IcaclsChecked {
    param(
        [string]$IcaclsExe,
        [string[]]$Arguments,
        [string]$ErrorMessage
    )
    $out = & $IcaclsExe @Arguments 2>&1
    if ($LASTEXITCODE -ne 0) {
        throw ($ErrorMessage + ' (退出码 ' + $LASTEXITCODE + ')')
    }
}

function Invoke-ScRaw {
    param(
        [string]$ScExe,
        [string]$RawArguments
    )
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $ScExe
    $psi.Arguments = $RawArguments
    $psi.UseShellExecute = $false
    $psi.CreateNoWindow = $true
    $psi.RedirectStandardOutput = $true
    $psi.RedirectStandardError = $true
    $proc = New-Object System.Diagnostics.Process
    $proc.StartInfo = $psi
    [void]$proc.Start()
    $stdout = $proc.StandardOutput.ReadToEnd()
    $stderr = $proc.StandardError.ReadToEnd()
    $proc.WaitForExit()
    $code = $proc.ExitCode
    $proc.Dispose()
    return [pscustomobject]@{
        ExitCode = $code
        Output   = (($stdout + ' ' + $stderr).Trim())
    }
}

function Parse-SelectionNumbers {
    param(
        [string]$RawInput,
        [int]$MaxCount
    )
    $normalized = $RawInput.Replace('，', ',').Replace('、', ',').Replace(' ', ',')
    $parts = $normalized.Split(',')
    $result = New-Object System.Collections.Generic.List[int]
    foreach ($part in $parts) {
        $t = $part.Trim()
        if ([string]::IsNullOrEmpty($t)) { continue }
        [int]$num = 0
        if (-not [int]::TryParse($t, [ref]$num) -or $num -lt 1 -or $num -gt $MaxCount) {
            return $null
        }
        if (-not $result.Contains($num)) {
            [void]$result.Add($num)
        }
    }
    return $result.ToArray()
}

function Test-SunshineConfigDir {
    param([string]$Dir)
    if ([string]::IsNullOrWhiteSpace($Dir) -or -not (Test-Path -LiteralPath $Dir -PathType Container)) {
        return [pscustomobject]@{ Valid = $false; Missing = @($Dir) }
    }
    $required = @(
        (Join-Path $Dir 'sunshine.conf'),
        (Join-Path $Dir 'sunshine_state.json'),
        (Join-Path $Dir 'credentials\cacert.pem'),
        (Join-Path $Dir 'credentials\cakey.pem')
    )
    $missing = @()
    foreach ($f in $required) {
        if (-not (Test-Path -LiteralPath $f -PathType Leaf)) {
            $missing += $f
        }
    }
    return [pscustomobject]@{
        Valid   = ($missing.Count -eq 0)
        Missing = $missing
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
    throw '等待旧版上传伴侣服务停止超时，请重试或手动停止服务。'
}

# --- 入口逻辑 ---
Ensure-Administrator

try { Clear-Host } catch {}

Write-Host '============================================================' -ForegroundColor Cyan
Write-Host '          Moonlight 上传伴侣 — 一键安装向导' -ForegroundColor Cyan
Write-Host '============================================================' -ForegroundColor Cyan
Write-Host '本向导将自动完成证书配置、目录权限、Windows 服务与防火墙放行。'
Write-Host '不会修改 Sunshine 任何设置，也不会影响现有串流与文件下载。'
Write-Host ''

$svcName = 'MoonlightUUCompanion'
$svcIdentity = 'NT SERVICE\' + $svcName
$programDir = Join-Path $env:ProgramFiles $svcName
$dataDir = Join-Path $env:ProgramData $svcName
$journalDir = Join-Path $dataDir 'journal'
$installedExe = Join-Path $programDir 'Companion.exe'
$policyPath = Join-Path $dataDir 'companion.json'
$metaPath = Join-Path $dataDir 'install-meta.json'
$scExe = Join-Path $env:SystemRoot 'System32\sc.exe'
$icaclsExe = Join-Path $env:SystemRoot 'System32\icacls.exe'

$createdService = $false
$createdFirewall = $false
$provisionedNewCert = $false
$provisionedThumbprint = ''

try {
    # ------------------------------------------------------------
    # 第 1 步：校验安装包完整性
    # ------------------------------------------------------------
    Write-Host '[1/7] 正在校验安装包完整性...' -ForegroundColor White
    $pkgExe = Join-Path $PSScriptRoot 'Companion.exe'
    $pkgSums = Join-Path $PSScriptRoot 'SHA256SUMS'
    if (-not (Test-Path -LiteralPath $pkgExe -PathType Leaf) -or -not (Test-Path -LiteralPath $pkgSums -PathType Leaf)) {
        throw '安装包不完整（缺少 Companion.exe 或 SHA256SUMS），请完整解压压缩包后再运行。'
    }
    $sumLines = @(Get-Content -LiteralPath $pkgSums -Encoding UTF8 | Where-Object { $_ -match '^[0-9A-Fa-f]{64}  Companion\.exe$' })
    if ($sumLines.Count -ne 1) {
        throw '校验清单 SHA256SUMS 格式异常，请重新下载并解压安装包。'
    }
    $expectedHash = $sumLines[0].Substring(0, 64)
    $actualHash = (Get-FileHash -LiteralPath $pkgExe -Algorithm SHA256).Hash
    if (-not $actualHash.Equals($expectedHash, [StringComparison]::OrdinalIgnoreCase)) {
        throw 'Companion.exe 完整性校验未通过，文件可能已损坏，请重新解压后再试。'
    }
    Write-Host '      安装包校验通过。' -ForegroundColor Green

    # ------------------------------------------------------------
    # 第 2 步：自动查找 Sunshine 配置目录
    # ------------------------------------------------------------
    Write-Host '[2/7] 正在查找 Sunshine 配置目录...' -ForegroundColor White
    $candidates = New-Object System.Collections.Generic.List[string]
    if (Test-Path -LiteralPath $policyPath -PathType Leaf) {
        try {
            $oldPolicy = Get-Content -LiteralPath $policyPath -Raw -Encoding UTF8 | ConvertFrom-Json
            if ($oldPolicy -and -not [string]::IsNullOrWhiteSpace($oldPolicy.sunshineConfig)) {
                $oldDir = Split-Path -Path $oldPolicy.sunshineConfig -Parent
                if (-not [string]::IsNullOrWhiteSpace($oldDir)) {
                    [void]$candidates.Add($oldDir)
                }
            }
        } catch {}
    }
    [void]$candidates.Add((Join-Path $env:ProgramFiles 'Sunshine\config'))
    if (-not [string]::IsNullOrWhiteSpace(${env:ProgramFiles(x86)})) {
        [void]$candidates.Add((Join-Path ${env:ProgramFiles(x86)} 'Sunshine\config'))
    }

    $sunshineDir = $null
    foreach ($cand in $candidates) {
        $chk = Test-SunshineConfigDir -Dir $cand
        if ($chk.Valid) {
            $sunshineDir = $cand
            break
        }
    }

    while ([string]::IsNullOrWhiteSpace($sunshineDir)) {
        Write-Host ''
        Write-Host '未在默认目录找到完整的 Sunshine 配置文件。' -ForegroundColor Yellow
        Write-Host '需要确认该目录内包含：sunshine.conf、sunshine_state.json、credentials\cacert.pem、credentials\cakey.pem'
        Write-Host '（若刚装完 Sunshine，请先启动一次 Sunshine 并完成至少一台 Moonlight 设备配对）'
        $userDir = Read-Host '请输入 Sunshine 的 config 文件夹路径（可直接拖入文件夹，输入 Q 退出）'
        if ($null -eq $userDir) { Pause-Exit -Code 1 }
        $userDir = $userDir.Trim().Trim('"')
        if ($userDir.Equals('Q', [StringComparison]::OrdinalIgnoreCase)) {
            Write-Host '已取消安装。' -ForegroundColor Yellow
            Pause-Exit -Code 0
        }
        $chk = Test-SunshineConfigDir -Dir $userDir
        if ($chk.Valid) {
            $sunshineDir = $userDir
        } else {
            Write-Host '该目录缺少以下必要文件：' -ForegroundColor Red
            foreach ($m in $chk.Missing) {
                Write-Host ('  - ' + $m) -ForegroundColor Red
            }
        }
    }

    $confPath = Join-Path $sunshineDir 'sunshine.conf'
    $statePath = Join-Path $sunshineDir 'sunshine_state.json'
    $certPemPath = Join-Path $sunshineDir 'credentials\cacert.pem'
    $keyPemPath = Join-Path $sunshineDir 'credentials\cakey.pem'
    Write-Host ('      已找到 Sunshine 配置：' + $sunshineDir) -ForegroundColor Green

    # ------------------------------------------------------------
    # 第 3 步：检查是否已安装旧版服务
    # ------------------------------------------------------------
    $existingSvc = Get-Service -Name $svcName -ErrorAction SilentlyContinue
    $isUpdate = ($null -ne $existingSvc)
    if ($isUpdate) {
        Write-Host ''
        Write-Host '检测到本机已安装上传伴侣服务，可无缝更新配置、调整可写文件夹或追加新配对设备。' -ForegroundColor Yellow
        $ans = Read-Host '是否更新配置并重启服务？(输入 Y 继续，其他键退出)'
        if ($null -eq $ans -or -not ($ans.Trim().Equals('Y', [StringComparison]::OrdinalIgnoreCase) -or $ans.Trim().Equals('YES', [StringComparison]::OrdinalIgnoreCase))) {
            Write-Host '已退出安装，未对现有服务做任何改动。' -ForegroundColor Yellow
            Pause-Exit -Code 0
        }
    }

    # ------------------------------------------------------------
    # 第 4 步：读取共享文件夹列表（问题 1）
    # ------------------------------------------------------------
    Write-Host ''
    Write-Host '[3/7] 正在读取 Sunshine 共享文件夹...' -ForegroundColor White
    $confLines = @(Get-Content -LiteralPath $confPath -Encoding UTF8)
    $mappingLines = @($confLines | Where-Object { $_ -match '^\s*file_mappings\s*=' })
    if ($mappingLines.Count -eq 0) {
        Write-Host ''
        Write-Host '请先在 Sunshine 网页后台配置至少一个共享文件夹后再运行本安装程序。' -ForegroundColor Yellow
        Pause-Exit -Code 1
    }
    if ($mappingLines.Count -gt 1) {
        throw 'sunshine.conf 中存在多条 file_mappings 配置，请先在 Sunshine 网页后台保存一次配置后重试。'
    }

    $rawMappingVal = ($mappingLines[0] -replace '^\s*file_mappings\s*=\s*', '').Trim()
    if ($rawMappingVal.StartsWith('base64:', [StringComparison]::Ordinal)) {
        $b64 = $rawMappingVal.Substring(7).Trim()
        $jsonText = [System.Text.Encoding]::UTF8.GetString([Convert]::FromBase64String($b64))
    } else {
        $jsonText = $rawMappingVal
    }

    $rawParsed = ConvertFrom-Json -InputObject $jsonText
    $parsedMappings = @()
    if ($null -ne $rawParsed) {
        if ($rawParsed -is [System.Array]) {
            $parsedMappings = $rawParsed
        } else {
            $parsedMappings = @($rawParsed)
        }
    }
    if ($parsedMappings.Count -eq 0) {
        Write-Host ''
        Write-Host '请先在 Sunshine 网页后台配置至少一个共享文件夹后再运行本安装程序。' -ForegroundColor Yellow
        Pause-Exit -Code 1
    }

    $mappingItems = New-Object System.Collections.Generic.List[object]
    foreach ($m in $parsedMappings) {
        if ([string]::IsNullOrWhiteSpace($m.id) -or [string]::IsNullOrWhiteSpace($m.name) -or [string]::IsNullOrWhiteSpace($m.path)) {
            continue
        }
        $restricted = Test-IsRestrictedMappingPath -MappingPath ([string]$m.path) -SunshineConfigDir $sunshineDir -JournalDir $journalDir
        $existsDir = Test-Path -LiteralPath ([string]$m.path) -PathType Container
        [void]$mappingItems.Add([pscustomobject]@{
            Id         = [string]$m.id
            Name       = Sanitize-DisplayText ([string]$m.name)
            Path       = [string]$m.path
            Restricted = $restricted
            Exists     = $existsDir
        })
    }

    if ($mappingItems.Count -eq 0) {
        Write-Host ''
        Write-Host '请先在 Sunshine 网页后台配置至少一个共享文件夹后再运行本安装程序。' -ForegroundColor Yellow
        Pause-Exit -Code 1
    }

    Write-Host ''
    Write-Host '检测到以下共享文件夹：' -ForegroundColor Cyan
    for ($i = 0; $i -lt $mappingItems.Count; $i++) {
        $item = $mappingItems[$i]
        $tag = ''
        if ($item.Restricted) {
            $tag = '  [系统保护目录，不可开放写入]'
        } elseif (-not $item.Exists) {
            $tag = '  [目录当前不存在，不可开放写入]'
        }
        Write-Host ('  {0}. {1}   ({2}){3}' -f ($i + 1), $item.Name, $item.Path, $tag)
    }

    $chosenMappings = New-Object System.Collections.Generic.List[object]
    while ($true) {
        Write-Host ''
        $q1 = Read-Host '问题 1：请选择允许把文件上传到哪几个共享文件夹？（输编号如 1,2；直接回车 = 全部允许；输 0 = 暂不开放写入）'
        if ($null -eq $q1) { Pause-Exit -Code 1 }
        $q1Trim = $q1.Trim()

        $chosenMappings.Clear()
        if ([string]::IsNullOrEmpty($q1Trim)) {
            foreach ($item in $mappingItems) {
                if (-not $item.Restricted -and $item.Exists) {
                    [void]$chosenMappings.Add($item)
                }
            }
            if ($chosenMappings.Count -eq 0) {
                Write-Host '当前共享文件夹均不可开放写入（可能是系统保护目录或路径不存在），已改为暂不开放写入。' -ForegroundColor Yellow
            }
            break
        } elseif ($q1Trim -eq '0') {
            break
        } else {
            $nums = Parse-SelectionNumbers -RawInput $q1Trim -MaxCount $mappingItems.Count
            if ($null -eq $nums -or $nums.Count -eq 0) {
                Write-Host ('输入格式有误，请输入 1 到 ' + $mappingItems.Count + ' 之间的编号（可用逗号分隔），或直接回车 / 输入 0。') -ForegroundColor Red
                continue
            }
            $hasBad = $false
            foreach ($n in $nums) {
                $sel = $mappingItems[$n - 1]
                if ($sel.Restricted) {
                    Write-Host ('编号 ' + $n + '（' + $sel.Name + '）属于系统保护目录，为保护电脑安全不允许开放上传写入，请重新选择。') -ForegroundColor Red
                    $hasBad = $true
                    break
                }
                if (-not $sel.Exists) {
                    Write-Host ('编号 ' + $n + '（' + $sel.Name + '）对应的文件夹不存在，请先创建文件夹或重新选择。') -ForegroundColor Red
                    $hasBad = $true
                    break
                }
                [void]$chosenMappings.Add($sel)
            }
            if (-not $hasBad) { break }
        }
    }

    $chosenIds = New-Object System.Collections.Generic.List[string]
    foreach ($cm in $chosenMappings) {
        [void]$chosenIds.Add($cm.Id)
    }

    # ------------------------------------------------------------
    # 第 5 步：读取已配对 Moonlight 设备（问题 2）
    # ------------------------------------------------------------
    Write-Host ''
    Write-Host '[4/7] 正在读取已配对的 Moonlight 设备...' -ForegroundColor White
    $stateObj = Get-Content -LiteralPath $statePath -Raw -Encoding UTF8 | ConvertFrom-Json
    $pairedDevices = @()
    if ($stateObj -and $stateObj.root -and $null -ne $stateObj.root.named_devices) {
        if ($stateObj.root.named_devices -is [System.Array]) {
            $pairedDevices = $stateObj.root.named_devices
        } else {
            $pairedDevices = @($stateObj.root.named_devices)
        }
    }

    $clientGrants = [ordered]@{}
    $grantedDeviceNames = New-Object System.Collections.Generic.List[string]

    if ($chosenIds.Count -eq 0) {
        Write-Host '      您选择了暂不开放任何可写文件夹，本次将不向设备授予写入权限（随时可重新运行本程序开放）。' -ForegroundColor Yellow
    } elseif ($pairedDevices.Count -eq 0) {
        Write-Host '      未检测到已配对的 Moonlight 设备。请先用 Moonlight 与本机配对一次，再重新运行本向导即可授权上传。' -ForegroundColor Yellow
    } else {
        Write-Host ''
        Write-Host '检测到以下已配对的 Moonlight 设备：' -ForegroundColor Cyan
        for ($i = 0; $i -lt $pairedDevices.Count; $i++) {
            $devName = Sanitize-DisplayText ([string]$pairedDevices[$i].name)
            if ([string]::IsNullOrWhiteSpace($devName)) { $devName = '未命名设备' }
            Write-Host ('  {0}. {1}' -f ($i + 1), $devName)
        }

        while ($true) {
            Write-Host ''
            $q2 = Read-Host '问题 2：请选择允许哪几台设备向本机传文件？（输编号如 1,2；直接回车 = 允许以上全部已配对设备）'
            if ($null -eq $q2) { Pause-Exit -Code 1 }
            $q2Trim = $q2.Trim()

            $selectedIndices = @()
            if ([string]::IsNullOrEmpty($q2Trim)) {
                for ($i = 1; $i -le $pairedDevices.Count; $i++) {
                    $selectedIndices += $i
                }
            } elseif ($q2Trim -eq '0') {
                $selectedIndices = @()
            } else {
                $parsed = Parse-SelectionNumbers -RawInput $q2Trim -MaxCount $pairedDevices.Count
                if ($null -eq $parsed -or $parsed.Count -eq 0) {
                    Write-Host ('输入格式有误，请输入 1 到 ' + $pairedDevices.Count + ' 之间的编号（可用逗号分隔），或直接回车选择全部。') -ForegroundColor Red
                    continue
                }
                $selectedIndices = $parsed
            }

            $clientGrants.Clear()
            $grantedDeviceNames.Clear()
            foreach ($idx in $selectedIndices) {
                $dev = $pairedDevices[$idx - 1]
                $fp = Get-CertSha256Fingerprint -PemText ([string]$dev.cert)
                $clientGrants[$fp] = [string[]]$chosenIds.ToArray()
                $dn = Sanitize-DisplayText ([string]$dev.name)
                if ([string]::IsNullOrWhiteSpace($dn)) { $dn = '设备#' + $idx }
                [void]$grantedDeviceNames.Add($dn)
            }
            break
        }
    }

    # ------------------------------------------------------------
    # 第 6 步：确认端口并检查占用
    # ------------------------------------------------------------
    Write-Host ''
    Write-Host '[5/7] 正在确认监听端口...' -ForegroundColor White
    $existingSvcPid = 0
    if ($isUpdate) {
        try {
            $cimSvc = Get-CimInstance -ClassName Win32_Service -Filter ("Name='" + $svcName + "'") -ErrorAction SilentlyContinue
            if ($cimSvc -and $cimSvc.ProcessId) {
                $existingSvcPid = [int]$cimSvc.ProcessId
            }
        } catch {}
    }

    [int]$listenPort = 48021
    while ($true) {
        $qPort = Read-Host '请输入上传伴侣服务端口（直接回车使用默认 48021）'
        if ($null -eq $qPort) { Pause-Exit -Code 1 }
        $qPortTrim = $qPort.Trim()
        if ([string]::IsNullOrEmpty($qPortTrim)) {
            $listenPort = 48021
        } else {
            [int]$tmpPort = 0
            if (-not [int]::TryParse($qPortTrim, [ref]$tmpPort) -or $tmpPort -lt 1 -or $tmpPort -gt 65535) {
                Write-Host '端口号必须在 1 到 65535 之间，请重新输入。' -ForegroundColor Red
                continue
            }
            $listenPort = $tmpPort
        }

        $listeners = @(Get-NetTCPConnection -LocalPort $listenPort -State Listen -ErrorAction SilentlyContinue)
        $otherListeners = @($listeners | Where-Object { $_.OwningProcess -ne $existingSvcPid })
        if ($otherListeners.Count -gt 0) {
            $busyPid = $otherListeners[0].OwningProcess
            $busyName = '未知程序'
            try {
                $procInfo = Get-Process -Id $busyPid -ErrorAction SilentlyContinue
                if ($procInfo) { $busyName = $procInfo.ProcessName }
            } catch {}
            Write-Host ('端口 ' + $listenPort + ' 已被其他程序占用（' + $busyName + '，PID=' + $busyPid + '），请换一个端口号。') -ForegroundColor Red
            continue
        }
        break
    }

    # ------------------------------------------------------------
    # 第 7 步：执行自动安装
    # ------------------------------------------------------------
    Write-Host ''
    Write-Host '[6/7] 正在配置证书、权限与系统服务...' -ForegroundColor White

    if ($isUpdate) {
        Write-Host '      正在停止旧版服务...'
        Stop-ServiceAndWait -ServiceName $svcName -TimeoutSeconds 15
    }

    # 读取旧 install-meta.json 以便保留 certOwnedByCompanion 归属标记
    $prevOwnedThumbprint = ''
    $prevOwnedByCompanion = $false
    if (Test-Path -LiteralPath $metaPath -PathType Leaf) {
        try {
            $oldMeta = Get-Content -LiteralPath $metaPath -Raw -Encoding UTF8 | ConvertFrom-Json
            if ($oldMeta -and $oldMeta.certOwnedByCompanion -eq $true -and -not [string]::IsNullOrWhiteSpace($oldMeta.thumbprint)) {
                $prevOwnedThumbprint = ([string]$oldMeta.thumbprint).ToUpperInvariant()
                $prevOwnedByCompanion = $true
            }
        } catch {}
    }

    # 准备安装目录并复制 Companion.exe
    if (-not (Test-Path -LiteralPath $programDir -PathType Container)) {
        $null = New-Item -Path $programDir -ItemType Directory -Force
    }
    if (-not (Test-Path -LiteralPath $dataDir -PathType Container)) {
        $null = New-Item -Path $dataDir -ItemType Directory -Force
    }
    if (-not (Test-Path -LiteralPath $journalDir -PathType Container)) {
        $null = New-Item -Path $journalDir -ItemType Directory -Force
    }
    Copy-Item -LiteralPath $pkgExe -Destination $installedExe -Force

    # 注册或更新 Windows 服务（使用 ProcessStartInfo 显式转义 binPath 内嵌引号，兼容 PS 5.1/7）
    $escapedBinPath = '\"' + $installedExe + '\" --service --config \"' + $policyPath + '\"'
    if (-not $isUpdate) {
        $scArgs = 'create ' + $svcName + ' binPath= "' + $escapedBinPath + '" start= delayed-auto obj= "' + $svcIdentity + '"'
        $scRes = Invoke-ScRaw -ScExe $scExe -RawArguments $scArgs
        if ($scRes.ExitCode -ne 0) {
            throw ('创建 Windows 服务失败（退出码 ' + $scRes.ExitCode + '）：' + $scRes.Output)
        }
        $createdService = $true
    } else {
        $scArgs = 'config ' + $svcName + ' binPath= "' + $escapedBinPath + '" start= delayed-auto obj= "' + $svcIdentity + '"'
        $scRes = Invoke-ScRaw -ScExe $scExe -RawArguments $scArgs
        if ($scRes.ExitCode -ne 0) {
            throw ('更新 Windows 服务配置失败（退出码 ' + $scRes.ExitCode + '）：' + $scRes.Output)
        }
    }
    $null = Invoke-ScRaw -ScExe $scExe -RawArguments ('description ' + $svcName + ' "Moonlight 文件上传伴侣服务"')

    # 自动导入 Sunshine 证书至 LocalMachine\My 并仅授权给服务账户
    Write-Host '      正在配置 HTTPS 加密证书与私钥权限...'
    $provJson = & $installedExe --provision-cert --cert $certPemPath --key $keyPemPath --store LocalMachine --grant-account $svcIdentity
    if ($LASTEXITCODE -ne 0) {
        throw ('自动导入证书失败（退出码 ' + $LASTEXITCODE + '），请确认 Sunshine 证书文件可读且具备管理员权限。')
    }
    $provObj = ($provJson -join '') | ConvertFrom-Json
    if (-not $provObj -or [string]::IsNullOrWhiteSpace($provObj.thumbprint) -or -not $provObj.keyAclGranted) {
        throw '证书配置返回结果不完整，未能确认私钥读取权限。'
    }
    $thumbprint = ([string]$provObj.thumbprint).ToUpperInvariant()
    $certOwned = $false
    if (-not [bool]$provObj.reused) {
        $certOwned = $true
        $provisionedNewCert = $true
        $provisionedThumbprint = $thumbprint
    } elseif ($prevOwnedByCompanion -and $prevOwnedThumbprint.Equals($thumbprint, [StringComparison]::OrdinalIgnoreCase)) {
        $certOwned = $true
    }

    # 写入独立元数据文件 install-meta.json（供卸载识别，不混入 companion.json）
    $utf8NoBom = New-Object System.Text.UTF8Encoding($false)
    $metaObj = [ordered]@{
        thumbprint           = $thumbprint
        storeLocation        = 'LocalMachine'
        certOwnedByCompanion = $certOwned
        port                 = $listenPort
        sunshineConfigDir    = $sunshineDir
        installedAtUtc       = (Get-Date).ToUniversalTime().ToString('yyyy-MM-ddTHH:mm:ssZ')
    }
    [System.IO.File]::WriteAllText($metaPath, ($metaObj | ConvertTo-Json -Depth 4), $utf8NoBom)

    # 写入 companion.json（保证单元素/空数组均序列化为标准 JSON 数组）
    $writableArr = [string[]]$chosenIds.ToArray()
    $policyObj = [ordered]@{
        listenAddress            = '0.0.0.0'
        port                     = $listenPort
        sunshineConfig           = $confPath
        sunshineState            = $statePath
        journalDirectory         = $journalDir
        serverStoreLocation      = 'LocalMachine'
        serverStoreThumbprint    = $thumbprint
        serverCertificatePem     = ''
        serverPrivateKeyPem      = ''
        writableMappingIds       = $writableArr
        clientWritableMappingIds = $clientGrants
    }
    $policyJson = $policyObj | ConvertTo-Json -Depth 8
    [System.IO.File]::WriteAllText($policyPath, $policyJson, $utf8NoBom)

    # 配置 ProgramData 与 journal 最小权限 ACL
    Write-Host '      正在设置目录与文件最小访问权限...'
    Invoke-IcaclsChecked -IcaclsExe $icaclsExe -Arguments @(
        $dataDir, '/inheritance:r', '/grant:r',
        '*S-1-5-18:(OI)(CI)F',
        '*S-1-5-32-544:(OI)(CI)F',
        ($svcIdentity + ':(OI)(CI)RX')
    ) -ErrorMessage '配置 ProgramData 权限失败'

    Invoke-IcaclsChecked -IcaclsExe $icaclsExe -Arguments @(
        $journalDir, '/grant:r', ($svcIdentity + ':(OI)(CI)M')
    ) -ErrorMessage '配置日志目录权限失败'

    # 仅给服务账户追加 Sunshine\config 自身遍历读权限（不继承，绝不触碰 credentials 目录！）及两个配置文件读权限
    Invoke-IcaclsChecked -IcaclsExe $icaclsExe -Arguments @(
        $sunshineDir, '/grant', ($svcIdentity + ':(RX)')
    ) -ErrorMessage '配置 Sunshine 配置目录最小读权限失败'

    Invoke-IcaclsChecked -IcaclsExe $icaclsExe -Arguments @(
        $confPath, '/grant', ($svcIdentity + ':R')
    ) -ErrorMessage '配置 sunshine.conf 读权限失败'

    Invoke-IcaclsChecked -IcaclsExe $icaclsExe -Arguments @(
        $statePath, '/grant', ($svcIdentity + ':R')
    ) -ErrorMessage '配置 sunshine_state.json 读权限失败'

    # 仅为刚勾选允许写入的共享文件夹追加修改权限（不碰未选目录）
    foreach ($cm in $chosenMappings) {
        Invoke-IcaclsChecked -IcaclsExe $icaclsExe -Arguments @(
            $cm.Path, '/grant', ($svcIdentity + ':(OI)(CI)M')
        ) -ErrorMessage ('配置共享文件夹写入权限失败：' + $cm.Name)
    }

    # 配置仅放行 TCP <Port> 入站的专属防火墙规则（先删旧再建）
    Write-Host ('      正在配置 Windows 防火墙（仅放行 TCP ' + $listenPort + ' 入站）...')
    $oldRules = Get-NetFirewallRule -Name $svcName -ErrorAction SilentlyContinue
    if ($null -ne $oldRules) {
        Remove-NetFirewallRule -Name $svcName -ErrorAction Stop
    }
    New-NetFirewallRule `
        -Name $svcName `
        -DisplayName 'Moonlight 上传伴侣 (TCP 入站)' `
        -Description '允许已配对的 Moonlight 客户端通过加密通道上传文件到本机。' `
        -Direction Inbound `
        -Action Allow `
        -Protocol TCP `
        -LocalPort $listenPort `
        -Program $installedExe `
        -Profile Any | Out-Null
    $createdFirewall = $true

    # 运行启动前自检
    Write-Host '[7/7] 正在进行启动前自检并启动服务...' -ForegroundColor White
    $healthOut = & $installedExe --health-check --config $policyPath 2>&1
    if ($LASTEXITCODE -ne 0) {
        throw ('启动前自检未通过（退出码 ' + $LASTEXITCODE + '）：' + ($healthOut -join ' '))
    }

    # 启动服务并确认 Running 与端口监听
    Start-Service -Name $svcName -ErrorAction Stop
    $runningOk = $false
    $listenOk = $false
    $deadline = (Get-Date).AddSeconds(15)
    while ((Get-Date) -lt $deadline) {
        $st = Get-Service -Name $svcName -ErrorAction SilentlyContinue
        if ($st -and $st.Status -eq [System.ServiceProcess.ServiceControllerStatus]::Running) {
            $runningOk = $true
            $activeConn = Get-NetTCPConnection -LocalPort $listenPort -State Listen -ErrorAction SilentlyContinue
            if ($null -ne $activeConn) {
                $listenOk = $true
                break
            }
        }
        Start-Sleep -Milliseconds 400
    }
    if (-not $runningOk) {
        throw '服务未能成功启动，请检查 Windows 事件查看器或重新运行安装向导。'
    }
    if (-not $listenOk) {
        throw ('服务已启动，但端口 TCP ' + $listenPort + ' 尚未进入监听状态，请检查安全软件拦截。')
    }

    # 成功提示
    Write-Host ''
    Write-Host '============================================================' -ForegroundColor Green
    Write-Host '               安装成功！上传伴侣已开始运行' -ForegroundColor Green
    Write-Host '============================================================' -ForegroundColor Green
    Write-Host ('  服务状态：运行中（开机自动启动）') -ForegroundColor Green
    Write-Host ('  监听端口：TCP ' + $listenPort) -ForegroundColor Green
    if ($chosenMappings.Count -gt 0) {
        $namesStr = ($chosenMappings | ForEach-Object { $_.Name }) -join '、'
        Write-Host ('  已开放上传的共享文件夹：' + $namesStr) -ForegroundColor Green
    } else {
        Write-Host '  已开放上传的共享文件夹：暂无（当前为只读模式，随时可重跑本向导开放）' -ForegroundColor Yellow
    }
    Write-Host ('  已授权上传设备数量：' + $clientGrants.Count + ' 台') -ForegroundColor Green
    Write-Host ''
    Write-Host '【网络说明】' -ForegroundColor Cyan
    Write-Host '  - 局域网或异地组网（如 Tailscale / ZeroTier / 蒲公英等）：无需任何额外设置，直接在 Moonlight 里传文件即可！'
    Write-Host ('  - 如需公网直连上传：只需在路由器“端口转发”里额外转发这 1 个端口（TCP ' + $listenPort + '）即可。')
    Write-Host '  - 后续如新增共享文件夹或新配对设备，再次双击「一键安装.bat」即可无缝更新。'
    Pause-Exit -Code 0
} catch {
    Write-Host ''
    Write-Host '安装未能完成，原因如下：' -ForegroundColor Red
    Write-Host ('  ' + $_.Exception.Message) -ForegroundColor Red

    if (-not $isUpdate) {
        Write-Host '正在自动清理本次未完成的安装项...' -ForegroundColor Yellow
        if ($createdFirewall) {
            try { Remove-NetFirewallRule -Name $svcName -ErrorAction SilentlyContinue } catch {}
        }
        if ($createdService) {
            try { Stop-Service -Name $svcName -Force -ErrorAction SilentlyContinue } catch {}
            try { & $scExe delete $svcName | Out-Null } catch {}
        }
        if ($provisionedNewCert -and -not [string]::IsNullOrWhiteSpace($provisionedThumbprint) -and (Test-Path -LiteralPath $installedExe -PathType Leaf)) {
            try { & $installedExe --remove-cert --thumbprint $provisionedThumbprint --store LocalMachine | Out-Null } catch {}
        }
    }
    Pause-Exit -Code 1
}
