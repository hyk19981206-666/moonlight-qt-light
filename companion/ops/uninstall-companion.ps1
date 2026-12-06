#requires -RunAsAdministrator
[CmdletBinding(SupportsShouldProcess=$true,ConfirmImpact='High')]
param([switch]$RemoveOwnPolicy)
$ErrorActionPreference='Stop'
$svc='MoonlightUUCompanion'
$data=Join-Path $env:ProgramData $svc
$program=Join-Path $env:ProgramFiles $svc
if(!$PSCmdlet.ShouldProcess($svc,'Remove companion service and its dedicated firewall rule')){return}
if(Get-Service -Name $svc -ErrorAction SilentlyContinue){
 Stop-Service -Name $svc
 & (Join-Path $env:SystemRoot 'System32\sc.exe') delete $svc | Out-Null
 if($LASTEXITCODE -ne 0){throw 'Service removal failed.'}
}
if(Get-NetFirewallRule -Name $svc -ErrorAction SilentlyContinue){Remove-NetFirewallRule -Name $svc}
$exe=Join-Path $program 'Companion.exe'
if(Test-Path -LiteralPath $exe -PathType Leaf){Remove-Item -LiteralPath $exe}
if($RemoveOwnPolicy){
 $p=Join-Path $data 'companion.json'
 if(Test-Path -LiteralPath $p -PathType Leaf){Remove-Item -LiteralPath $p}
}
Write-Host 'Service removed. Upload results, Sunshine data and recovery journal were preserved.'

