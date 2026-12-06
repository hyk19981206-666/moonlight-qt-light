[CmdletBinding()] param([Parameter(Mandatory=$true)][string]$Config,[string]$Exe=(Join-Path $PSScriptRoot 'Companion.exe'))
$ErrorActionPreference='Stop'
$exePath=(Resolve-Path -LiteralPath $Exe).ProviderPath
$configPath=(Resolve-Path -LiteralPath $Config).ProviderPath
& $exePath --health-check --config $configPath
exit $LASTEXITCODE
