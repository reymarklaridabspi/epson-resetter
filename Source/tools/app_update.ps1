param(
    [ValidateSet('Check','Stage','Validate','Install','Test')][string]$Action = 'Check',
    [string]$AppPath,
    [string]$DataPath,
    [string]$CurrentVersion,
    [int]$ParentProcessId,
    [int]$RestartPort
)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
$script:Repo = 'reymarklaridabspi/epson-resetter'
$script:Api = 'https://api.github.com/repos/' + $script:Repo
$script:ReleasePage = 'https://github.com/' + $script:Repo + '/releases'
$script:CredentialName = 'EpsonResetterPro:github:' + $script:Repo
$script:Token = $null

function Get-GitHubToken {
    # Windows owns encryption and access control; tokens never go in settings or logs.
    if (!('EpsonUpdateCredentials' -as [type])) {
        Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class EpsonUpdateCredentials {
    [StructLayout(LayoutKind.Sequential, CharSet=CharSet.Unicode)]
    struct Credential {
        public UInt32 Flags, Type; public IntPtr Target, Comment; public Int64 Written;
        public UInt32 Size; public IntPtr Blob; public UInt32 Persist, Count;
        public IntPtr Attributes, Alias, User;
    }
    [DllImport("advapi32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
    static extern bool CredRead(string target, int type, int flags, out IntPtr value);
    [DllImport("advapi32.dll")] static extern void CredFree(IntPtr value);
    public static string Read(string target) {
        IntPtr p; if (!CredRead(target,1,0,out p)) return null;
        try {
            Credential c=(Credential)Marshal.PtrToStructure(p,typeof(Credential));
            byte[] bytes=new byte[c.Size]; Marshal.Copy(c.Blob,bytes,0,bytes.Length);
            return System.Text.Encoding.UTF8.GetString(bytes);
        } finally { CredFree(p); }
    }
}
'@
    }
    $saved = [EpsonUpdateCredentials]::Read($script:CredentialName)
    if ($saved) { return $saved }
    # Reuse this PC's existing Git Credential Manager sign-in without prompting.
    if (Get-Command git.exe -ErrorAction SilentlyContinue) {
        $env:GIT_TERMINAL_PROMPT = '0'; $env:GCM_INTERACTIVE = 'Never'
        try { $credential = @('protocol=https','host=github.com','') | & git.exe credential fill 2>$null } catch { return $null }
        $password = @($credential | Where-Object { $_.StartsWith('password=') })
        if ($password.Count -gt 0) { return $password[0].Substring(9) }
    }
    return $null
}
function Get-Headers([string]$Accept='application/vnd.github+json') {
    $headers = @{Accept=$Accept; 'X-GitHub-Api-Version'='2022-11-28'}
    if ($script:Token) { $headers.Authorization = 'Bearer ' + $script:Token }
    return $headers
}
function Write-UpdateJson([string]$Path, $Value) {
    $text = $Value | ConvertTo-Json -Depth 12 -Compress
    [IO.File]::WriteAllText($Path+'.tmp',$text,(New-Object Text.UTF8Encoding($false)))
    if ([IO.File]::Exists($Path)) { [IO.File]::Replace($Path+'.tmp',$Path,[NullString]::Value) }
    else { [IO.File]::Move($Path+'.tmp',$Path) }
}
function Set-UpdateStatus($Value) {
    $Value.checkedAt = [DateTime]::Now.ToString('yyyy-MM-dd HH:mm:ss')
    Write-UpdateJson (Join-Path $DataPath 'app-update-status.json') $Value
    return $Value
}
function Get-LatestRelease {
    try {
        return Invoke-RestMethod -Uri ($script:Api+'/releases/latest') -Headers (Get-Headers) -UserAgent 'EpsonResetterPro' -TimeoutSec 25
    } catch {
        $code = if ($_.Exception.Response) { [int]$_.Exception.Response.StatusCode } else { 0 }
        if ($code -eq 404) {
            # GitHub uses 404 for both a private repo without access and no release.
            try { $null = Invoke-RestMethod -Uri $script:Api -Headers (Get-Headers) -UserAgent 'EpsonResetterPro' -TimeoutSec 20 }
            catch { throw 'GitHub access is required for this private repository. Sign in with Git on this PC or save a read-only release access token below.' }
            return $null
        }
        if ($code -eq 401 -or $code -eq 403) { throw 'GitHub refused the request. Check repository access or try again after the API rate limit resets.' }
        throw 'Could not reach GitHub. Check the internet connection and try again. The installed app is unchanged.'
    }
}
function Get-ReleaseInfo($Release) {
    if (!$Release) { return @{ok=$true; available=$false; state='no-release'; currentVersion=$CurrentVersion; message='No app release has been published yet.'; releaseUrl=$script:ReleasePage} }
    if ($Release.draft -or $Release.prerelease -or $Release.tag_name -notmatch '^v?(\d+\.\d+\.\d+)$') { throw 'The latest release does not have a supported stable version tag.' }
    $version = $Matches[1]
    $executables = @($Release.assets | Where-Object { $_.name -ceq 'EpsonResetterPro.exe' -and $_.state -eq 'uploaded' })
    $checksums = @($Release.assets | Where-Object { $_.name -ceq 'SHA256SUMS.txt' -and $_.state -eq 'uploaded' })
    $available = [version]$version -gt [version]$CurrentVersion
    if ($available -and ($executables.Count -ne 1 -or $checksums.Count -ne 1)) { throw 'This release is missing the application or its checksum file. Nothing was downloaded.' }
    return @{ok=$true; available=$available; state=$(if($available){'available'}else{'current'}); currentVersion=$CurrentVersion; latestVersion=$version; releaseUrl=($script:ReleasePage+'/tag/'+$Release.tag_name); message=$(if($available){'A new app version is available.'}else{'You are using the latest app version.'})}
}
function Download-GitHubAsset($Asset,[string]$Destination,[long]$MaximumBytes) {
    if ([long]$Asset.id -le 0 -or [long]$Asset.size -le 0 -or [long]$Asset.size -gt $MaximumBytes) { throw 'The release asset has an invalid size or ID.' }
    $uri = [Uri]($script:Api+'/releases/assets/'+[long]$Asset.id)
    for ($redirect=0; $redirect -lt 5; $redirect++) {
        if ($uri.Scheme -ne 'https' -or !$uri.IsDefaultPort -or $uri.UserInfo) { throw 'An update download attempted an unsafe redirect.' }
        $isApi = $uri.Host -eq 'api.github.com'
        if (!$isApi -and $uri.Host -notin @('release-assets.githubusercontent.com','objects.githubusercontent.com')) { throw 'The update download redirected outside GitHub assets.' }
        if ($isApi -and !$uri.AbsolutePath.StartsWith('/repos/'+$script:Repo+'/releases/assets/')) { throw 'The asset is outside this repository.' }
        $request = [Net.HttpWebRequest]::Create($uri)
        $request.UserAgent = 'EpsonResetterPro'; $request.AllowAutoRedirect=$false; $request.Timeout=30000; $request.ReadWriteTimeout=30000
        $request.Accept='application/octet-stream'
        if ($isApi -and $script:Token) { $request.Headers['Authorization']='Bearer '+$script:Token }
        try { $response = $request.GetResponse() } catch { throw 'The release asset could not be downloaded. Check GitHub access and the internet connection, then retry.' }
        try {
            if ([int]$response.StatusCode -in @(301,302,303,307,308)) { $uri = [Uri]$response.Headers['Location']; continue }
            if ([int]$response.StatusCode -ne 200) { throw 'GitHub did not return the requested asset.' }
            $inputStream=$response.GetResponseStream(); $outputStream=[IO.File]::Create($Destination)
            try {
                $buffer=New-Object byte[] 65536; [long]$total=0
                while (($count=$inputStream.Read($buffer,0,$buffer.Length)) -gt 0) {
                    $total += $count; if ($total -gt $MaximumBytes) { throw 'The download exceeded its size limit.' }
                    $outputStream.Write($buffer,0,$count)
                }
                $outputStream.Flush($true)
                if ($total -ne [long]$Asset.size) { throw 'The download was incomplete. Nothing was installed.' }
            } finally { $outputStream.Dispose(); $inputStream.Dispose() }
            return
        } finally { $response.Dispose() }
    }
    throw 'The update download redirected too many times.'
}
function Assert-Executable([string]$Path,[string]$Hash) {
    if ($Hash -notmatch '^[a-fA-F0-9]{64}$' -or (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash -ne $Hash) { throw 'The update checksum did not match. Nothing was installed.' }
    $stream=[IO.File]::OpenRead($Path)
    try { if ($stream.Length -lt 65536 -or $stream.Length -gt 20971520 -or $stream.ReadByte() -ne 77 -or $stream.ReadByte() -ne 90) { throw 'The download is not a valid application executable.' } }
    finally { $stream.Dispose() }
}
function Stage-Release {
    $release=Get-LatestRelease; $info=Get-ReleaseInfo $release
    if (!$info.available) { return Set-UpdateStatus $info }
    $folder=Join-Path (Join-Path $DataPath 'updates') $info.latestVersion
    $null=New-Item -ItemType Directory -Path $folder -Force
    $exe=@($release.assets | Where-Object { $_.name -ceq 'EpsonResetterPro.exe' })[0]
    $sum=@($release.assets | Where-Object { $_.name -ceq 'SHA256SUMS.txt' })[0]
    $sumPath=Join-Path $folder 'SHA256SUMS.txt'; $part=Join-Path $folder 'EpsonResetterPro.exe.part'; $staged=Join-Path $folder 'EpsonResetterPro.exe'
    try {
        Download-GitHubAsset $sum $sumPath 65536
        $checksumLines=@([IO.File]::ReadAllLines($sumPath) | Where-Object { $_ -match '^[a-fA-F0-9]{64}  EpsonResetterPro\.exe$' })
        if ($checksumLines.Count -ne 1) { throw 'The release has no unique application checksum.' }
        $hash=$checksumLines[0].Substring(0,64).ToLowerInvariant()
        $digest=$exe.PSObject.Properties['digest']
        if ($digest -and $digest.Value -and $digest.Value -ne ('sha256:'+$hash)) { throw 'The release checksums disagree. Nothing was installed.' }
        Download-GitHubAsset $exe $part 20971520
        Assert-Executable $part $hash
        Move-Item -LiteralPath $part -Destination $staged -Force
        $manifest=@{version=$info.latestVersion; hash=$hash; stagedPath=$staged; appPath=[IO.Path]::GetFullPath($AppPath)}
        Write-UpdateJson (Join-Path $DataPath 'app-update-manifest.json') $manifest
        $info.state='ready'; $info.message='Download verified. Ready to install and restart.'
        return Set-UpdateStatus $info
    } finally { if (Test-Path -LiteralPath $part) { Remove-Item -LiteralPath $part -Force } }
}
function Read-InstallManifest {
    $manifest=Get-Content -LiteralPath (Join-Path $DataPath 'app-update-manifest.json') -Raw | ConvertFrom-Json
    if ($manifest.version -notmatch '^\d+\.\d+\.\d+$' -or [version]$manifest.version -le [version]$CurrentVersion) { throw 'No newer verified download is ready. Check for updates again.' }
    $expected=Join-Path (Join-Path (Join-Path $DataPath 'updates') $manifest.version) 'EpsonResetterPro.exe'
    if (![IO.Path]::GetFullPath($manifest.stagedPath).Equals([IO.Path]::GetFullPath($expected),[StringComparison]::OrdinalIgnoreCase) -or ![IO.Path]::GetFullPath($manifest.appPath).Equals([IO.Path]::GetFullPath($AppPath),[StringComparison]::OrdinalIgnoreCase)) { throw 'The staged update does not belong to this application.' }
    Assert-Executable $expected $manifest.hash
    return $manifest
}
function Start-UpdatedHost {
    $start=New-Object Diagnostics.ProcessStartInfo
    $start.FileName=$AppPath; $start.WorkingDirectory=[IO.Path]::GetDirectoryName($AppPath)
    $start.UseShellExecute=$false; $start.CreateNoWindow=$true; $start.WindowStyle=[Diagnostics.ProcessWindowStyle]::Hidden
    $start.EnvironmentVariables['ERP_NOUI']='1'; $start.EnvironmentVariables['ERP_PORT']=[string]$RestartPort
    $start.EnvironmentVariables['ERP_DIR']=[IO.Path]::GetDirectoryName($AppPath)
    return [Diagnostics.Process]::Start($start)
}
function Install-Release {
    if ($ParentProcessId -le 0 -or $RestartPort -lt 1 -or $RestartPort -gt 65535) { throw 'Invalid application restart request.' }
    $manifest=Read-InstallManifest
    $parent=Get-Process -Id $ParentProcessId -ErrorAction SilentlyContinue
    if ($parent) {
        if (![IO.Path]::GetFullPath($parent.Path).Equals([IO.Path]::GetFullPath($AppPath),[StringComparison]::OrdinalIgnoreCase)) { throw 'The restart process is not the expected application.' }
        if (!$parent.WaitForExit(60000)) { throw 'The app did not close. The installed executable was not changed.' }
    }
    $replacement=$AppPath+'.update-'+[Guid]::NewGuid().ToString('N')
    $backup=$AppPath+'.previous'; $replaced=$false; $child=$null
    try {
        Copy-Item -LiteralPath $manifest.stagedPath -Destination $replacement
        Assert-Executable $replacement $manifest.hash
        [IO.File]::Replace($replacement,$AppPath,$backup,$true); $replaced=$true
        $child=Start-UpdatedHost
        $healthy=$false
        for($i=0;$i -lt 40;$i++) {
            if($child.HasExited){break}
            try {
                $base='http://127.0.0.1:'+$RestartPort
                $r=Invoke-WebRequest -UseBasicParsing -Uri ($base+'/') -TimeoutSec 1
                $launchToken=[regex]::Match($r.Content,'const T="([0-9a-f]{40})"')
                if($launchToken.Success){$status=Invoke-RestMethod -Uri ($base+'/api/status') -Headers @{'X-Token'=$launchToken.Groups[1].Value} -TimeoutSec 1;if($status.version -eq $manifest.version){$healthy=$true;break}}
            } catch {}
            Start-Sleep -Milliseconds 250
        }
        if(!$healthy){throw 'The new application did not start correctly.'}
        $null=Set-UpdateStatus @{ok=$true; state='installed'; available=$false; latestVersion=$manifest.version; message='The app was updated successfully.'; releaseUrl=$script:ReleasePage}
    } catch {
        if($replaced) {
            if($child -and !$child.HasExited){$child.Kill();$child.WaitForExit()}
            [IO.File]::Replace($backup,$AppPath,$replacement,$true)
            $null=Start-UpdatedHost
            $null=Set-UpdateStatus @{ok=$false;state='rolled-back';message='The update could not start. The previous executable was restored.';releaseUrl=$script:ReleasePage}
        } else {
            $null=Set-UpdateStatus @{ok=$false;state='install-failed';message='The update could not replace the executable. Check folder write access. The installed app is unchanged.';releaseUrl=$script:ReleasePage}
            $null=Start-UpdatedHost
        }
    } finally {if(Test-Path -LiteralPath $replacement){Remove-Item -LiteralPath $replacement -Force}}
}
if ($Action -eq 'Test') { return }
try {
    if (![IO.Directory]::Exists($DataPath) -or ![IO.File]::Exists($AppPath) -or $CurrentVersion -notmatch '^\d+\.\d+\.\d+$') { throw 'The update request has invalid application paths or version.' }
    if ($Action -eq 'Install') { Install-Release; exit 0 }
    if ($Action -eq 'Validate') { $null=Read-InstallManifest; '{"ok":true}'; exit 0 }
    $script:Token=Get-GitHubToken
    if ($Action -eq 'Stage') { $result=Stage-Release }
    else { $result=Set-UpdateStatus (Get-ReleaseInfo (Get-LatestRelease)) }
    $result | ConvertTo-Json -Compress -Depth 10
} catch {
    $message=$_.Exception.Message
    if ($message -match '(?i)(token=|authorization:|gh[pousr]_|github_pat_)') { $message='The GitHub update request failed. Check access and try again.' }
    $result=@{ok=$false;state='error';message=$message;error=$message;releaseUrl=$script:ReleasePage}
    try{$null=Set-UpdateStatus $result}catch{}
    $result | ConvertTo-Json -Compress -Depth 10
    exit 1
} finally { $script:Token=$null }
