[CmdletBinding()] param(
    [ValidateSet('Loopback')][string]$Mode = 'Loopback',
    [string]$Work = (Join-Path ([IO.Path]::GetTempPath()) 'moonlight-companion-work')
)
$ErrorActionPreference = 'Stop'
if ([string]::IsNullOrWhiteSpace($Work)) { throw 'Work directory cannot be empty.' }
$workRoot = [IO.Path]::GetFullPath($Work).TrimEnd('\')
$driveRoot = ([IO.Path]::GetPathRoot($workRoot)).TrimEnd('\')
if ([string]::IsNullOrWhiteSpace($workRoot) -or $workRoot -ieq $driveRoot) {
    throw "Work directory cannot be a drive root: $workRoot"
}
$null=New-Item -ItemType Directory -Path $workRoot -Force
for($p=$workRoot;$p;$p=[IO.Path]::GetDirectoryName($p)){
 if((Get-Item -LiteralPath $p -Force).Attributes -band [IO.FileAttributes]::ReparsePoint){throw 'Sandbox cannot use a reparse point.'}
}
$dotnet=(Get-Command dotnet.exe -CommandType Application -ErrorAction Stop).Source
$env:DOTNET_CLI_HOME=Join-Path $workRoot 'dotnet-home'
$env:NUGET_PACKAGES=Join-Path $workRoot 'nuget'
$env:DOTNET_CLI_TELEMETRY_OPTOUT='1';$env:DOTNET_SKIP_FIRST_TIME_EXPERIENCE='1';$env:DOTNET_NOLOGO='1'
$run=Join-Path $workRoot ('verification-'+[guid]::NewGuid().ToString('N'))
$null=New-Item -ItemType Directory -Path $run
$env:ArtifactsPath=Join-Path $run 'artifacts'
$repo=Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$receiver=Join-Path $repo 'companion\receiver\Companion.csproj'
$tests=Join-Path $repo 'companion\tests\Loopback.csproj'
$pub=Join-Path $run 'publish'
& $dotnet publish $receiver -c Release -r win-x64 --self-contained true -p:PublishSingleFile=true -o $pub
if($LASTEXITCODE -ne 0){exit $LASTEXITCODE}
& $dotnet build $tests -c Release -p:NuGetAudit=false
if($LASTEXITCODE -ne 0){exit $LASTEXITCODE}
$test=Join-Path $env:ArtifactsPath 'bin\Loopback\release\Loopback.dll'
$exe=Join-Path $pub 'Companion.exe'
if(!(Test-Path -LiteralPath $exe -PathType Leaf)){throw 'No self-contained executable produced.'}
$only=Join-Path $run 'isolated-exe'
$null=New-Item -ItemType Directory -Path $only
Copy-Item -LiteralPath $exe -Destination $only
& $dotnet $test (Join-Path $run 'fixture') (Join-Path $only 'Companion.exe')
exit $LASTEXITCODE
