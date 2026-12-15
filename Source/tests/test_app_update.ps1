param([string]$Executable=(Join-Path $PSScriptRoot '..\out\EpsonResetterPro.exe'),[switch]$LiveCheck)
$ErrorActionPreference='Stop'
$tempRoot=[IO.Path]::GetFullPath([IO.Path]::GetTempPath()).TrimEnd('\')
$testFolder=Join-Path $tempRoot ('erp-updater-'+[Guid]::NewGuid().ToString('N'))
$null=New-Item -ItemType Directory -Path $testFolder
$fixtureApp=Join-Path $testFolder 'EpsonResetterPro.exe';Copy-Item -LiteralPath $Executable -Destination $fixtureApp
$fixtureData=Join-Path $testFolder 'data';$null=New-Item -ItemType Directory -Path $fixtureData
$sourceVersion=[regex]::Match([IO.File]::ReadAllText((Join-Path $PSScriptRoot '..\native\erp.c')),'#define VERSION "([0-9.]+)"').Groups[1].Value
$script:checks=0
function Check([string]$Label,[bool]$Condition){$script:checks++;if(!$Condition){throw "FAIL: $Label"}}
function Reject([string]$Label,[scriptblock]$Operation){$failed=$false;try{& $Operation}catch{$failed=$true};Check $Label $failed}
function Stop-FixtureHost {
    Get-Process -Name EpsonResetterPro -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $fixtureApp } | ForEach-Object { $_.Kill();$_.WaitForExit() }
}
try {
    . (Join-Path $PSScriptRoot '..\tools\app_update.ps1') -Action Test -AppPath $fixtureApp -DataPath $fixtureData -CurrentVersion '0.0.1'
    if($LiveCheck){$script:Token=Get-GitHubToken;$live=Get-LatestRelease;Check 'private GitHub repository can be read without exposing a token' ($null -eq $live -or $live.tag_name);$script:Token=$null}
    $exeHash=(Get-FileHash -LiteralPath $fixtureApp -Algorithm SHA256).Hash.ToLowerInvariant()
    $sumFile=Join-Path $testFolder 'SHA256SUMS.txt';[IO.File]::WriteAllText($sumFile,$exeHash+'  EpsonResetterPro.exe'+"`n")
    $script:FixtureRelease=[pscustomobject]@{tag_name=('v'+$sourceVersion);draft=$false;prerelease=$false;assets=@(
        [pscustomobject]@{id=1;name='EpsonResetterPro.exe';state='uploaded';size=(Get-Item -LiteralPath $fixtureApp).Length;digest=('sha256:'+$exeHash)},
        [pscustomobject]@{id=2;name='SHA256SUMS.txt';state='uploaded';size=(Get-Item -LiteralPath $sumFile).Length}
    )}
    $script:FixtureExe=$fixtureApp;$script:FixtureSums=$sumFile
    function Get-LatestRelease {return $script:FixtureRelease}
    function Download-GitHubAsset($Asset,[string]$Destination,[long]$MaximumBytes){if($Asset.id -eq 1){Copy-Item -LiteralPath $script:FixtureExe -Destination $Destination}else{Copy-Item -LiteralPath $script:FixtureSums -Destination $Destination}}
    $none=Get-ReleaseInfo $null;Check 'missing release explained' (!$none.available -and $none.state -eq 'no-release')
    $info=Get-ReleaseInfo $script:FixtureRelease;Check 'new stable version recognized' ($info.available -and $info.latestVersion -eq $sourceVersion)
    $CurrentVersion=$sourceVersion;$info=Get-ReleaseInfo $script:FixtureRelease;Check 'same version never offered as update' (!$info.available)
    $CurrentVersion='99.0.0';$info=Get-ReleaseInfo $script:FixtureRelease;Check 'downgrade never offered' (!$info.available)
    $CurrentVersion='0.0.1'
    $script:FixtureRelease.prerelease=$true;Reject 'prerelease rejected' {Get-ReleaseInfo $script:FixtureRelease};$script:FixtureRelease.prerelease=$false
    $script:FixtureRelease.tag_name='v../../unsafe';Reject 'unsafe version rejected' {Get-ReleaseInfo $script:FixtureRelease};$script:FixtureRelease.tag_name='v'+$sourceVersion
    $ready=Stage-Release;Check 'download checked before install is offered' ($ready.state -eq 'ready')
    $manifest=Read-InstallManifest;Check 'staged checksum matches release' ($manifest.hash -eq $exeHash)
    Check 'staging never replaces running app' ((Get-FileHash -LiteralPath $fixtureApp -Algorithm SHA256).Hash -eq $exeHash)
    $manifestPath=Join-Path $fixtureData 'app-update-manifest.json'
    $manifest.appPath=Join-Path $testFolder 'other.exe';Write-UpdateJson $manifestPath $manifest
    Reject 'install manifest bound to exact application path' {Read-InstallManifest}
    $null=Stage-Release
    $stagePath=(Read-InstallManifest).stagedPath
    [IO.File]::AppendAllText($stagePath,'corruption');Reject 'changed staged executable rejected' {Read-InstallManifest}
    $null=Stage-Release
    [IO.File]::WriteAllText($sumFile,('0'*64)+'  EpsonResetterPro.exe'+"`n")
    Reject 'inconsistent asset digest and checksum rejected' {Stage-Release}
    Check 'failed download preserves installed executable' ((Get-FileHash -LiteralPath $fixtureApp -Algorithm SHA256).Hash -eq $exeHash)
    [IO.File]::WriteAllText($sumFile,$exeHash+'  EpsonResetterPro.exe'+"`n")
    $null=Stage-Release
    $historyFile=Join-Path $fixtureData 'history.json';[IO.File]::WriteAllText($historyFile,'[{"type":"read","model":"PRESERVE","ts":"2026-12-15 00:00:00"}]')
    $historyBefore=[IO.File]::ReadAllText($historyFile)
    $null=New-Item -ItemType Directory -Path (Join-Path $testFolder 'engine')
    $engineSentinel=Join-Path $testFolder 'engine\keep.txt';[IO.File]::WriteAllText($engineSentinel,'KEEP ENGINE')
    $listener=[Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback,0);$listener.Start();$RestartPort=$listener.LocalEndpoint.Port;$listener.Stop()
    $ParentProcessId=2147483000
    Install-Release
    $installed=Get-Content -LiteralPath (Join-Path $fixtureData 'app-update-status.json') -Raw | ConvertFrom-Json
    Check 'replacement restarts and confirms exact application version' ($installed.state -eq 'installed')
    Check 'previous executable retained for rollback' (Test-Path -LiteralPath ($fixtureApp+'.previous'))
    Check 'service history preserved during install' ([IO.File]::ReadAllText($historyFile) -ceq $historyBefore)
    Check 'engine folder preserved during install' ([IO.File]::ReadAllText($engineSentinel) -ceq 'KEEP ENGINE')
    Stop-FixtureHost
    # An executable with a valid published checksum but invalid PE format must roll back.
    $broken=New-Object byte[] 65536;$broken[0]=77;$broken[1]=90
    [IO.File]::WriteAllBytes($stagePath,$broken)
    $manifest=Get-Content -LiteralPath $manifestPath -Raw | ConvertFrom-Json
    $manifest.hash=(Get-FileHash -LiteralPath $stagePath -Algorithm SHA256).Hash.ToLowerInvariant();Write-UpdateJson $manifestPath $manifest
    Install-Release
    $rolledBack=Get-Content -LiteralPath (Join-Path $fixtureData 'app-update-status.json') -Raw | ConvertFrom-Json
    Check 'failed new executable triggers rollback' ($rolledBack.state -eq 'rolled-back')
    Check 'rollback restores exact previous executable' ((Get-FileHash -LiteralPath $fixtureApp -Algorithm SHA256).Hash -eq $exeHash)
    Check 'rollback preserves service history' ([IO.File]::ReadAllText($historyFile) -ceq $historyBefore)
    "${script:checks} app updater checks passed (isolated copies; no printer operations)"
} finally {
    Stop-FixtureHost
    $resolved=[IO.Path]::GetFullPath($testFolder)
    if([IO.Path]::GetDirectoryName($resolved).TrimEnd('\') -ne $tempRoot -or [IO.Path]::GetFileName($resolved) -notmatch '^erp-updater-[0-9a-f]{32}$'){throw 'Unexpected cleanup target'}
    Remove-Item -LiteralPath $resolved -Recurse -Force
}
