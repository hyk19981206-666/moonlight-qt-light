#requires -RunAsAdministrator
[CmdletBinding(SupportsShouldProcess=$true,ConfirmImpact='High')]
param(
 [string]$SunshineConfigDirectory=(Join-Path $env:ProgramFiles 'Sunshine\config'),
 [string]$CertificateStoreThumbprint,
 [string]$PackageDirectory=$PSScriptRoot,
 [ValidateRange(1,65535)][int]$Port=48021,
 [string]$ListenAddress='127.0.0.1',
 [switch]$AllowScopedFirewall
)
$ErrorActionPreference='Stop'
$svc='MoonlightUUCompanion'
$identity='NT SERVICE\'+$svc
$addr=$null
if(![Net.IPAddress]::TryParse($ListenAddress,[ref]$addr)){throw 'Supply a literal listen address.'}
if(!$AllowScopedFirewall -and ![Net.IPAddress]::IsLoopback($addr)){throw 'Nonloopback requires explicit scoped firewall authorization.'}
if(Get-Service -Name $svc -ErrorAction SilentlyContinue){throw 'Service already exists; do not overwrite it.'}
if(Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue){throw 'Port is already in use.'}
$manifest=Join-Path $PackageDirectory 'SHA256SUMS'
$entry=@(Get-Content -LiteralPath $manifest | Where-Object {$_ -match '^[0-9A-Fa-f]{64}  Companion\.exe$'})
$from=Join-Path $PackageDirectory 'Companion.exe'
if($entry.Count -ne 1 -or (Get-FileHash -LiteralPath $from -Algorithm SHA256).Hash -ine $entry[0].Substring(0,64)){throw 'Package validation failed.'}
$conf=Join-Path $SunshineConfigDirectory 'sunshine.conf'
$state=Join-Path $SunshineConfigDirectory 'sunshine_state.json'
if(!(Test-Path -LiteralPath $conf -PathType Leaf) -or !(Test-Path -LiteralPath $state -PathType Leaf)){throw 'Supply the approved Sunshine configuration directory.'}
$line=@(Get-Content -LiteralPath $conf -Encoding UTF8 | Where-Object {$_ -match '^\s*file_mappings\s*='})
if($line.Count -ne 1 -or $line[0] -notmatch '^\s*file_mappings\s*=\s*base64:([A-Za-z0-9+/=]+)\s*$'){throw 'Mappings are unavailable.'}
$rawMappings=ConvertFrom-Json -InputObject ([Text.UTF8Encoding]::new($false,$true).GetString([Convert]::FromBase64String($Matches[1])))
$mappings=if($null -eq $rawMappings){@()}elseif($rawMappings -is [System.Array]){$rawMappings}else{@($rawMappings)}
$mapByIndex=@()
foreach($m in $mappings){
 if(!$m.id -or !$m.name){throw 'Malformed mapping.'}
 $mapByIndex+=@($m.id)
 Write-Host ('{0}. {1}' -f $mapByIndex.Count,([regex]::Replace([string]$m.name,'[\p{C}]','?')))
}
$chosen=@()
$q=Read-Host 'Explicit writable mapping numbers, comma-separated; Enter leaves all read-only'
if($q.Trim()){
 foreach($x in $q.Split(',')){[int]$i=0;if(![int]::TryParse($x.Trim(),[ref]$i) -or $i -lt 1 -or $i -gt $mapByIndex.Count){throw 'Invalid selection.'};$chosen+=@($mapByIndex[$i-1])}
 $chosen=@($chosen|Select-Object -Unique)
}
$grants=@{}
if($chosen.Count){
 $d=Get-Content -LiteralPath $state -Raw -Encoding UTF8|ConvertFrom-Json
 $paired=@($d.root.named_devices)
 if(!$paired.Count){throw 'No paired devices available.'}
 for($n=0;$n -lt $paired.Count;$n++){Write-Host ('{0}. {1}' -f ($n+1),([regex]::Replace([string]$paired[$n].name,'[\p{C}]','?')))}
 $clients=Read-Host 'Choose paired device numbers, comma-separated. Enter grants none'
 if($clients.Trim()){
  foreach($v in $clients.Split(',')){
   [int]$i=0;if(![int]::TryParse($v.Trim(),[ref]$i) -or $i -lt 1 -or $i -gt $paired.Count){throw 'Invalid selection.'}
   $p=[string]$paired[$i-1].cert
   $der=[Convert]::FromBase64String(($p -replace '-----BEGIN CERTIFICATE-----|-----END CERTIFICATE-----|\s',''))
   $sha=[Security.Cryptography.SHA256]::Create()
   try{$fp=([BitConverter]::ToString($sha.ComputeHash($der))).Replace('-','').ToLowerInvariant();$grants[$fp]=$chosen}catch{throw 'Paired identity unavailable.'}finally{$sha.Dispose()}
  }
 }
}
if(!$CertificateStoreThumbprint){$CertificateStoreThumbprint=Read-Host 'Approved LocalMachine My certificate locator'}
if($CertificateStoreThumbprint -notmatch '^[0-9A-Fa-f]{40}$'){throw 'Invalid certificate locator.'}
$cert=Get-Item -LiteralPath ("Cert:\LocalMachine\My\"+$CertificateStoreThumbprint) -ErrorAction SilentlyContinue
if(!$cert -or !$cert.HasPrivateKey){throw 'Approved certificate container is unavailable.'}
if((Read-Host 'Confirm the dedicated service has only the required approved certificate and mapping ACLs. Type YES') -cne 'YES'){throw 'Unverified service permissions.'}
$program=Join-Path $env:ProgramFiles $svc
$data=Join-Path $env:ProgramData $svc
$policy=Join-Path $data 'companion.json'
$journal=Join-Path $data 'journal'
if(Test-Path -LiteralPath $program){throw 'Installation target already exists.'}
if(Test-Path -LiteralPath $data){throw 'Policy directory already exists; inspect it before retrying.'}
if(!$PSCmdlet.ShouldProcess($svc,'Install dedicated Windows service and optional scoped firewall rule')){return}
$null=New-Item -Path $program,$data,$journal -ItemType Directory
$exe=Join-Path $program 'Companion.exe'
Copy-Item -LiteralPath $from -Destination $exe
$policyObject=[ordered]@{listenAddress=$ListenAddress;port=$Port;sunshineConfig=$conf;sunshineState=$state;
 journalDirectory=$journal;serverStoreLocation='LocalMachine';serverStoreThumbprint=$CertificateStoreThumbprint;
 writableMappingIds=$chosen;clientWritableMappingIds=$grants}
[IO.File]::WriteAllText($policy,($policyObject|ConvertTo-Json -Depth 7),[Text.UTF8Encoding]::new($false))
$created=$false;$rule=$false
try{
 $sc=Join-Path $env:SystemRoot 'System32\sc.exe'
 $path='"'+$exe+'" --service --config "'+$policy+'"'
 & $sc create $svc 'binPath=' $path 'start=' 'delayed-auto' 'obj=' $identity | Out-Null
 if($LASTEXITCODE -ne 0){throw 'Service registration failed.'};$created=$true
 $ic=Join-Path $env:SystemRoot 'System32\icacls.exe'
 & $ic $data '/inheritance:r' '/grant:r' '*S-1-5-18:(OI)(CI)F' '*S-1-5-32-544:(OI)(CI)F' ($identity+':(OI)(CI)RX') |Out-Null
 if($LASTEXITCODE -ne 0){throw 'Policy ACL setup failed.'}
 & $ic $journal '/grant:r' ($identity+':(OI)(CI)M') |Out-Null
 if($LASTEXITCODE -ne 0){throw 'Journal ACL setup failed.'}
 & $exe --health-check --config $policy
 if($LASTEXITCODE -ne 0){throw 'Health check failed; service not started.'}
 if($AllowScopedFirewall -and ![Net.IPAddress]::IsLoopback($addr)){
  if($ListenAddress -in @('0.0.0.0','::')){throw 'Firewall rule needs a specific local interface address.'}
  New-NetFirewallRule -Name $svc -DisplayName $svc -Direction Inbound -Action Allow -Protocol TCP -LocalPort $Port -LocalAddress $ListenAddress -RemoteAddress LocalSubnet -Program $exe -Profile Domain,Private|Out-Null
  $rule=$true
 }
 Start-Service -Name $svc
 Write-Host 'Started; verify service identity and first mutually authenticated request before enabling clients.'
}catch{
 if($rule){Remove-NetFirewallRule -Name $svc -ErrorAction SilentlyContinue}
 if($created){Stop-Service -Name $svc -ErrorAction SilentlyContinue;& $sc delete $svc|Out-Null}
 throw
}
