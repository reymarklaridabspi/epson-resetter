param([string]$Executable=(Join-Path $PSScriptRoot '..\out\EpsonResetterPro.exe'))
$ErrorActionPreference='Stop'
$tempRoot=[IO.Path]::GetFullPath([IO.Path]::GetTempPath()).TrimEnd('\')
$fixture=Join-Path $tempRoot ('erp-engine-update-'+[guid]::NewGuid().ToString('N'))
$null=New-Item -ItemType Directory -Path (Join-Path $fixture 'engine') -Force
$fixtureApp=Join-Path $fixture 'EpsonResetterPro.exe';Copy-Item -LiteralPath $Executable -Destination $fixtureApp
$EnginePath=Join-Path $fixture 'engine\ewr.exe'
Copy-Item -LiteralPath (Join-Path $PSScriptRoot '..\..\engine\ewr.exe') -Destination $EnginePath
$DataPath=Join-Path $fixture 'data';$null=New-Item -ItemType Directory -Path $DataPath
$database=Join-Path $fixture 'engine\database.json';[IO.File]::WriteAllText($database,'{"keep":"local database"}')
$history=Join-Path $DataPath 'history.jsonl';[IO.File]::WriteAllText($history,'preserve service history')
$originalHash=(Get-FileHash -LiteralPath $EnginePath -Algorithm SHA256).Hash
$checks=0;$process=$null
function Check([string]$Name,[bool]$Pass){$script:checks++;if(!$Pass){throw ('FAIL: '+$Name)}}
function Reject([string]$Name,[scriptblock]$Operation){$rejected=$false;try{$null=& $Operation}catch{$rejected=$true};Check $Name $rejected}
try {
    . (Join-Path $PSScriptRoot '..\tools\engine_update.ps1') -EngineAction Test -SharedHelper (Join-Path $PSScriptRoot '..\tools\app_update.ps1') -EnginePath $EnginePath -DataPath $DataPath
    Check 'upstream never receives saved app credentials' (!$script:Token -and !(Get-Headers).ContainsKey('Authorization') -and $script:Repo -eq 'RxNaison/Epson-Waste-Reset')
    $script:RealEngineVersion=${function:Get-EngineVersion}
    $version=Get-EngineVersion $EnginePath
    Check 'real engine help check returns a version without a printer operation' ($version -match '^1\.\d+\.\d+$')
    $candidate=Join-Path $fixture 'candidate.exe'
    $bytes=[IO.File]::ReadAllBytes($EnginePath);[IO.File]::WriteAllBytes($candidate,($bytes+[byte[]]@(0,0,0,0)))
    $candidateHash=(Get-FileHash -LiteralPath $candidate -Algorithm SHA256).Hash
    Check 'candidate is a distinct working executable' ($candidateHash -ne $originalHash -and (Get-EngineVersion $candidate) -eq $version)
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    Add-Type -AssemblyName System.IO.Compression
    $script:Archive=Join-Path $fixture 'release.zip'
    $zip=[IO.Compression.ZipFile]::Open($script:Archive,[IO.Compression.ZipArchiveMode]::Create)
    try {
        $null=[IO.Compression.ZipFileExtensions]::CreateEntryFromFile($zip,$candidate,'EWR/ewr.exe')
        foreach($name in @('EWR/database.json','../../outside.txt')){$entry=$zip.CreateEntry($name);$stream=New-Object IO.StreamWriter($entry.Open());try{$stream.Write('must not be extracted')}finally{$stream.Dispose()}}
    } finally {$zip.Dispose()}
    $archiveHash=(Get-FileHash -LiteralPath $script:Archive -Algorithm SHA256).Hash.ToLowerInvariant()
    $script:Release=[pscustomobject]@{tag_name=('v'+$version);draft=$false;prerelease=$false;assets=@([pscustomobject]@{name=('EWR-v'+$version+'-win.zip');state='uploaded';id=1;size=(Get-Item $script:Archive).Length;digest=('sha256:'+$archiveHash)})}
    Check 'older installed version is offered an update' ((Get-EngineReleaseInfo $script:Release '0.0.1').available)
    Check 'equal version is not offered' (!(Get-EngineReleaseInfo $script:Release $version).available)
    Check 'newer installed version cannot be downgraded' (!(Get-EngineReleaseInfo $script:Release '1.999.0').available)
    $script:Release.prerelease=$true;Reject 'prereleases are refused' {Get-EngineReleaseInfo $script:Release '0.0.1'};$script:Release.prerelease=$false
    $script:Release.assets[0].digest=$null;Reject 'missing upstream digest is refused' {Get-EngineReleaseInfo $script:Release '0.0.1'};$script:Release.assets[0].digest='sha256:'+$archiveHash
    Reject 'ZIP checksum tampering is refused before extraction' {Expand-EngineArchive $script:Archive (Join-Path $fixture 'bad.exe') ('0'*64)}
    function Get-LatestRelease {return $script:Release}
    function Download-GitHubAsset($Asset,[string]$Destination,[long]$MaximumBytes){Copy-Item -LiteralPath $script:Archive -Destination $Destination -Force}
    $script:OldReads=1;$script:FailHelp=$false
    function Get-EngineVersion([string]$Path){
        if($Path -eq $EnginePath){if($script:OldReads -gt 0){$script:OldReads--;return '0.0.1'};if($script:FailHelp){throw 'Simulated installed engine startup failure'}}
        return & $script:RealEngineVersion $Path
    }
    $stage=Stage-EngineRelease
    Check 'verified download is ready' ($stage.ok -and $stage.state -eq 'ready')
    Check 'ZIP database and traversal entries are ignored' ([IO.File]::ReadAllText($database) -eq '{"keep":"local database"}' -and !(Test-Path (Join-Path $DataPath 'outside.txt')))
    $manifestPath=Join-Path $DataPath 'engine-update-manifest.json'
    $manifest=Get-Content -LiteralPath $manifestPath -Raw | ConvertFrom-Json
    $manifest.enginePath=Join-Path $fixture 'other.exe';Write-UpdateJson $manifestPath $manifest
    $script:OldReads=1;Reject 'different installation path is refused' {Read-EngineManifest}
    $manifest.enginePath=$EnginePath;Write-UpdateJson $manifestPath $manifest
    $stream=[IO.File]::OpenWrite($manifest.stagedPath);try{$stream.WriteByte(0)}finally{$stream.Dispose()}
    $script:OldReads=1;Reject 'changed staged executable is refused' {Read-EngineManifest}
    $script:OldReads=1;$null=Stage-EngineRelease
    $script:OldReads=1;$installed=Install-EngineRelease
    Check 'atomic installation succeeds' ($installed.ok -and $installed.state -eq 'installed' -and (Get-FileHash -LiteralPath $EnginePath -Algorithm SHA256).Hash -eq $candidateHash)
    Check 'previous engine is retained' ((Get-FileHash -LiteralPath ($EnginePath+'.previous') -Algorithm SHA256).Hash -eq $originalHash)
    Copy-Item -LiteralPath ($EnginePath+'.previous') -Destination $EnginePath -Force
    $script:OldReads=1;$script:FailHelp=$true;$rollback=Install-EngineRelease;$script:FailHelp=$false
    Check 'failed installed health check rolls back' (!$rollback.ok -and $rollback.state -eq 'rolled-back' -and (Get-FileHash -LiteralPath $EnginePath -Algorithm SHA256).Hash -eq $originalHash)
    Check 'database and service history survive install and rollback' ([IO.File]::ReadAllText($database) -eq '{"keep":"local database"}' -and [IO.File]::ReadAllText($history) -eq 'preserve service history')
    # Verify native routing and embedded helper with an invalid staged version, offline.
    $start=New-Object Diagnostics.ProcessStartInfo;$start.FileName=$fixtureApp;$start.WorkingDirectory=$fixture;$start.UseShellExecute=$false;$start.CreateNoWindow=$true
    $start.EnvironmentVariables['ERP_DIR']=$fixture;$start.EnvironmentVariables['ERP_NOUI']='1';$start.EnvironmentVariables['ERP_PORT']='0'
    $process=[Diagnostics.Process]::Start($start)
    for($i=0;$i -lt 100 -and !(Test-Path (Join-Path $DataPath 'port.txt'));$i++){Start-Sleep -Milliseconds 50}
    $base='http://127.0.0.1:'+(Get-Content -LiteralPath (Join-Path $DataPath 'port.txt') -Raw).Trim()
    $html=(Invoke-WebRequest -UseBasicParsing $base).Content;$launchToken=[regex]::Match($html,'const T="([0-9a-f]{40})"').Groups[1].Value
    $headers=@{'X-Token'=$launchToken}
    $status=Invoke-RestMethod ($base+'/api/engineupdate/status') -Headers $headers
    Check 'native updater status is supported' ($status.ok -and $status.supported)
    $bad=Invoke-RestMethod -Method Post ($base+'/api/engineupdate/install') -Headers $headers -Body 'https://untrusted.example/ewr.exe'
    Check 'native install accepts no caller URLs or paths' (!$bad.ok -and $bad.error -match 'do not accept')
    $invalidFolder=Join-Path $DataPath 'engine-updates\1.999.0';$null=New-Item -ItemType Directory -Path $invalidFolder -Force
    $invalidExe=Join-Path $invalidFolder 'ewr.exe';Copy-Item -LiteralPath $candidate -Destination $invalidExe
    Write-UpdateJson $manifestPath @{version='1.999.0';hash=$candidateHash;stagedPath=$invalidExe;enginePath=$EnginePath}
    $bad=Invoke-RestMethod -Method Post ($base+'/api/engineupdate/install') -Headers $headers
    Check 'embedded helper refuses mismatched staged version' (!$bad.ok -and $bad.error -match 'version does not match')
    Check 'failed native install preserves installed engine' ((Get-FileHash -LiteralPath $EnginePath -Algorithm SHA256).Hash -eq $originalHash)
    Write-Output "$checks engine updater checks passed (isolated copies; help checks only)"
} finally {
    if($process -and !$process.HasExited){$process.Kill();$process.WaitForExit()}
    $resolved=[IO.Path]::GetFullPath($fixture)
    if(!$resolved.StartsWith($tempRoot+'\',[StringComparison]::OrdinalIgnoreCase) -or [IO.Path]::GetFileName($resolved) -notlike 'erp-engine-update-*'){throw 'Unexpected test cleanup path'}
    Remove-Item -LiteralPath $resolved -Recurse -Force
}
