param(
    [ValidateSet('Check','Stage','Install','Test')][string]$EngineAction='Check',
    [string]$SharedHelper,
    [string]$EnginePath,
    [string]$DataPath
)
$ErrorActionPreference='Stop'
$ProgressPreference='SilentlyContinue'
. $SharedHelper -Action Test -DataPath $DataPath
# Public upstream releases never receive this app's saved GitHub credentials.
$script:Repo='RxNaison/Epson-Waste-Reset'
$script:Api='https://api.github.com/repos/'+$script:Repo
$script:ReleasePage='https://github.com/'+$script:Repo+'/releases'
$script:Token=$null

function Get-EngineVersion([string]$Path) {
    $start=New-Object Diagnostics.ProcessStartInfo
    $start.FileName=$Path; $start.Arguments='--help'
    $start.WorkingDirectory=[IO.Path]::GetDirectoryName($Path)
    $start.UseShellExecute=$false; $start.CreateNoWindow=$true
    $start.WindowStyle=[Diagnostics.ProcessWindowStyle]::Hidden
    $start.RedirectStandardOutput=$true; $start.RedirectStandardError=$true
    $child=[Diagnostics.Process]::Start($start)
    try {
        $stdout=$child.StandardOutput.ReadToEndAsync(); $stderr=$child.StandardError.ReadToEndAsync()
        if(!$child.WaitForExit(10000)){$child.Kill();$child.WaitForExit();throw 'The engine did not answer its help check.'}
        $output=$stdout.GetAwaiter().GetResult(); $null=$stderr.GetAwaiter().GetResult()
        $match=[regex]::Match($output,'\AEWR - Epson Waste Reset (\d+\.\d+\.\d+)(?:\s|$)')
        if($child.ExitCode -ne 0 -or !$match.Success){throw 'The engine did not return a supported version in its help check.'}
        return $match.Groups[1].Value
    } finally {$child.Dispose()}
}
function Set-EngineStatus($Value) {
    $Value.checkedAt=[DateTime]::Now.ToString('yyyy-MM-dd HH:mm:ss')
    Write-UpdateJson (Join-Path $DataPath 'engine-update-status.json') $Value
    return $Value
}
function Get-EngineReleaseInfo($Release,[string]$Installed) {
    if(!$Release){return @{ok=$true;state='no-release';available=$false;currentVersion=$Installed;message='No engine release has been published.';releaseUrl=$script:ReleasePage}}
    if($Release.draft -or $Release.prerelease -or $Release.tag_name -notmatch '^v?(1\.\d+\.\d+)$'){throw 'This engine release needs a compatible app update first.'}
    $version=$Matches[1]
    $asset=@($Release.assets | Where-Object {$_.name -ceq ('EWR-v'+$version+'-win.zip') -and $_.state -eq 'uploaded'})
    if($asset.Count -ne 1 -or $asset[0].digest -notmatch '^sha256:[a-fA-F0-9]{64}$'){throw 'The engine release has no unique Windows download with a SHA-256 digest. Nothing was installed.'}
    return @{ok=$true;state=$(if([version]$version -gt [version]$Installed){'available'}else{'current'});available=([version]$version -gt [version]$Installed);currentVersion=$Installed;latestVersion=$version;releaseUrl=($script:ReleasePage+'/tag/'+$Release.tag_name);message=$(if([version]$version -gt [version]$Installed){'A new printer engine is available.'}else{'The printer engine is up to date.'})}
}
function Expand-EngineArchive([string]$Archive,[string]$Destination,[string]$ExpectedHash) {
    if($ExpectedHash -notmatch '^[a-fA-F0-9]{64}$' -or (Get-FileHash -LiteralPath $Archive -Algorithm SHA256).Hash -ne $ExpectedHash){throw 'The engine ZIP checksum did not match. Nothing was installed.'}
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $zip=[IO.Compression.ZipFile]::OpenRead($Archive)
    try {
        # Extract exactly this entry to a fixed path. Other entries, including the database, are ignored.
        $entries=@($zip.Entries | Where-Object {$_.FullName -ceq 'EWR/ewr.exe'})
        if($entries.Count -ne 1 -or $entries[0].Length -lt 65536 -or $entries[0].Length -gt 20971520){throw 'The engine ZIP has no unique supported executable.'}
        $inputStream=$entries[0].Open();$outputStream=[IO.File]::Create($Destination)
        try {
            $buffer=New-Object byte[] 65536;[long]$total=0
            while(($count=$inputStream.Read($buffer,0,$buffer.Length)) -gt 0){$total+=$count;if($total -gt 20971520){throw 'The extracted engine exceeded its size limit.'};$outputStream.Write($buffer,0,$count)}
            $outputStream.Flush($true)
            if($total -ne $entries[0].Length){throw 'The extracted engine was incomplete.'}
        } finally {$outputStream.Dispose();$inputStream.Dispose()}
    } finally {$zip.Dispose()}
}
function Stage-EngineRelease {
    $installed=Get-EngineVersion $EnginePath
    $release=Get-LatestRelease;$info=Get-EngineReleaseInfo $release $installed
    if(!$info.available){return Set-EngineStatus $info}
    $asset=@($release.assets | Where-Object {$_.name -ceq ('EWR-v'+$info.latestVersion+'-win.zip')})[0]
    $folder=Join-Path (Join-Path $DataPath 'engine-updates') $info.latestVersion
    $null=New-Item -ItemType Directory -Path $folder -Force
    $archive=Join-Path $folder 'engine.zip.part';$part=Join-Path $folder 'ewr.exe.part';$staged=Join-Path $folder 'ewr.exe'
    try {
        Download-GitHubAsset $asset $archive 20971520
        Expand-EngineArchive $archive $part $asset.digest.Substring(7)
        $hash=(Get-FileHash -LiteralPath $part -Algorithm SHA256).Hash.ToLowerInvariant()
        Assert-Executable $part $hash
        # Use an .exe extension for Windows' executable loader.
        Move-Item -LiteralPath $part -Destination $staged -Force
        if((Get-EngineVersion $staged) -ne $info.latestVersion){throw 'The downloaded engine version does not match its release.'}
        Write-UpdateJson (Join-Path $DataPath 'engine-update-manifest.json') @{version=$info.latestVersion;hash=$hash;stagedPath=$staged;enginePath=[IO.Path]::GetFullPath($EnginePath)}
        $info.state='ready';$info.message='Engine download verified. Ready to install.'
        return Set-EngineStatus $info
    } finally {foreach($file in @($archive,$part)){if(Test-Path -LiteralPath $file){Remove-Item -LiteralPath $file -Force}}}
}
function Read-EngineManifest {
    $manifest=Get-Content -LiteralPath (Join-Path $DataPath 'engine-update-manifest.json') -Raw | ConvertFrom-Json
    if($manifest.version -notmatch '^1\.\d+\.\d+$' -or [version]$manifest.version -le [version](Get-EngineVersion $EnginePath)){throw 'No newer verified engine download is ready.'}
    $expected=Join-Path (Join-Path (Join-Path $DataPath 'engine-updates') $manifest.version) 'ewr.exe'
    if(![IO.Path]::GetFullPath($manifest.stagedPath).Equals([IO.Path]::GetFullPath($expected),[StringComparison]::OrdinalIgnoreCase) -or ![IO.Path]::GetFullPath($manifest.enginePath).Equals([IO.Path]::GetFullPath($EnginePath),[StringComparison]::OrdinalIgnoreCase)){throw 'The staged engine does not belong to this installation.'}
    Assert-Executable $expected $manifest.hash
    if((Get-EngineVersion $expected) -ne $manifest.version){throw 'The staged engine version does not match its manifest.'}
    return $manifest
}
function Install-EngineRelease {
    $manifest=Read-EngineManifest
    $replacement=$EnginePath+'.update-'+[Guid]::NewGuid().ToString('N')
    $backup=$EnginePath+'.previous';$replaced=$false
    try {
        Copy-Item -LiteralPath $manifest.stagedPath -Destination $replacement
        Assert-Executable $replacement $manifest.hash
        [IO.File]::Replace($replacement,$EnginePath,$backup,$true);$replaced=$true
        if((Get-EngineVersion $EnginePath) -ne $manifest.version){throw 'The installed engine failed its version check.'}
    } catch {
        if($replaced){[IO.File]::Replace($backup,$EnginePath,$replacement,$true);return Set-EngineStatus @{ok=$false;state='rolled-back';available=$false;message='The new engine failed its startup check. The previous engine was restored.';releaseUrl=$script:ReleasePage}}
        throw 'The engine could not be replaced. Check folder write access and close any separate EWR tools.'
    } finally {if(Test-Path -LiteralPath $replacement){Remove-Item -LiteralPath $replacement -Force}}
    return Set-EngineStatus @{ok=$true;state='installed';available=$false;currentVersion=$manifest.version;latestVersion=$manifest.version;message='Printer engine updated. Read the printer again before service.';releaseUrl=($script:ReleasePage+'/tag/v'+$manifest.version)}
}
if($EngineAction -eq 'Test'){return}
try {
    if(![IO.Directory]::Exists($DataPath) -or ![IO.File]::Exists($EnginePath)){throw 'The engine update request has invalid installation paths.'}
    if($EngineAction -eq 'Stage'){$result=Stage-EngineRelease}
    elseif($EngineAction -eq 'Install'){$result=Install-EngineRelease}
    else {$result=Set-EngineStatus (Get-EngineReleaseInfo (Get-LatestRelease) (Get-EngineVersion $EnginePath))}
    $result | ConvertTo-Json -Compress -Depth 10
} catch {
    $result=@{ok=$false;state='error';available=$false;message=$_.Exception.Message;error=$_.Exception.Message;releaseUrl=$script:ReleasePage}
    try{$null=Set-EngineStatus $result}catch{}
    $result | ConvertTo-Json -Compress -Depth 10
    exit 1
}
