[CmdletBinding()] param(
    [string]$Work = (Join-Path ([IO.Path]::GetTempPath()) 'moonlight-companion-work')
)
$ErrorActionPreference = 'Stop'
if ([string]::IsNullOrWhiteSpace($Work)) { throw 'Work directory cannot be empty.' }
$w = [IO.Path]::GetFullPath($Work).TrimEnd('\')
$driveRoot = ([IO.Path]::GetPathRoot($w)).TrimEnd('\')
if ([string]::IsNullOrWhiteSpace($w) -or $w -ieq $driveRoot) {
    throw "Work directory cannot be a drive root: $w"
}
$null=New-Item -ItemType Directory -Path $w -Force
for($p=$w;$p;$p=[IO.Path]::GetDirectoryName($p)){if((Get-Item -LiteralPath $p -Force).Attributes -band [IO.FileAttributes]::ReparsePoint){throw 'Reparse sandbox.'}}
$stage=Join-Path $w ('package-'+[guid]::NewGuid().ToString('N'))
$null=New-Item -ItemType Directory -Path $stage
$env:DOTNET_CLI_HOME=Join-Path $w 'dotnet-home';$env:NUGET_PACKAGES=Join-Path $w 'nuget'
$env:DOTNET_CLI_TELEMETRY_OPTOUT='1';$env:ArtifactsPath=Join-Path $stage 'artifacts'
$dest=Join-Path $stage bundle
$payload=Join-Path $stage publish
$null=New-Item -ItemType Directory -Path $dest
$project=Join-Path (Split-Path $PSScriptRoot -Parent) 'receiver\Companion.csproj'
& dotnet publish $project -c Release -r win-x64 --self-contained true -p:PublishSingleFile=true -p:DebugType=None -o $payload
if($LASTEXITCODE -ne 0){exit $LASTEXITCODE}
Copy-Item -LiteralPath (Join-Path $payload 'Companion.exe') -Destination $dest
$opsFiles=@('一键安装.bat','一键卸载.bat','install-easy.ps1','uninstall-easy.ps1','install-companion.ps1','uninstall-companion.ps1','health-check.ps1','companion.example.json','README.md')
foreach($name in $opsFiles){
 Copy-Item -LiteralPath (Join-Path $PSScriptRoot $name) -Destination $dest
}
$allowed=@('Companion.exe')+$opsFiles
$list=@(Get-ChildItem -LiteralPath $dest -Force)
if($list.Count -ne $allowed.Count -or @($list|Where-Object {$_.PSIsContainer -or $_.Name -notin $allowed}).Count -ne 0){throw 'Unexpected package entries.'}
$lines=$list|Sort-Object Name|ForEach-Object { '{0}  {1}' -f (Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash,$_.Name }
[IO.File]::WriteAllLines((Join-Path $dest 'SHA256SUMS'),[string[]]$lines,[Text.UTF8Encoding]::new($false))
Add-Type -AssemblyName System.IO.Compression.FileSystem
$zip=Join-Path $stage 'Moonlight-Upload-Companion-win-x64.zip'
[System.IO.Compression.ZipFile]::CreateFromDirectory($dest,$zip,[IO.Compression.CompressionLevel]::Optimal,$false)
Get-Item -LiteralPath $zip | Select-Object Name,Length
Get-FileHash -LiteralPath $zip -Algorithm SHA256|Select-Object -ExpandProperty Hash
