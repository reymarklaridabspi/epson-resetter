param([string]$Executable = (Join-Path $PSScriptRoot '..\out\EpsonResetterPro.exe'))
$ErrorActionPreference = 'Stop'
$tempRoot = [IO.Path]::GetFullPath([IO.Path]::GetTempPath()).TrimEnd('\')
$testFolder = Join-Path $tempRoot ('erp-win-' + [Guid]::NewGuid().ToString('N'))
$null = New-Item -ItemType Directory -Path $testFolder
$testExe = Join-Path $testFolder 'EpsonResetterPro.exe'
Copy-Item -LiteralPath $Executable -Destination $testExe
$script:checks = 0
$source = [IO.File]::ReadAllText((Join-Path $PSScriptRoot '..\native\erp.c'))
$expectedVersion = [regex]::Match($source, '#define VERSION "([0-9.]+)"').Groups[1].Value
$process = $null
function Check([string]$Label, [bool]$Condition) {
    $script:checks++
    if (!$Condition) { throw "FAIL: $Label" }
}
function Start-TestHost {
    $start = New-Object Diagnostics.ProcessStartInfo
    $start.FileName = $testExe
    $start.WorkingDirectory = $testFolder
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    $start.WindowStyle = [Diagnostics.ProcessWindowStyle]::Hidden
    $start.EnvironmentVariables['ERP_NOUI'] = '1'
    $start.EnvironmentVariables['ERP_DIR'] = $testFolder
    $start.EnvironmentVariables['ERP_PORT'] = '0'
    $start.EnvironmentVariables['ERP_IDLE_MS'] = '60000'
    $p = [Diagnostics.Process]::Start($start)
    $portFile = Join-Path $testFolder 'data\port.txt'
    for ($i=0; $i -lt 100; $i++) {
        if ($p.HasExited) { throw "Windows host exited: $($p.ExitCode)" }
        if ((Test-Path -LiteralPath $portFile) -and [int](Get-Content -LiteralPath $portFile -Raw) -gt 0) { return $p }
        Start-Sleep -Milliseconds 50
    }
    $p.Kill(); throw 'Windows host did not listen'
}
function Call-Api([string]$Path, [string]$Body) {
    if ($PSBoundParameters.ContainsKey('Body')) {
        $response = Invoke-RestMethod -Uri ($script:base + $Path) -Method Post -Headers $script:headers -Body $Body -ContentType 'application/json'
        return $response
    }
    $response = Invoke-RestMethod -Uri ($script:base + $Path) -Headers $script:headers
    return $response
}
function Connect-TestHost {
    $script:base = 'http://127.0.0.1:' + (Get-Content -LiteralPath (Join-Path $testFolder 'data\port.txt') -Raw)
    $html = (Invoke-WebRequest -UseBasicParsing -Uri ($script:base + '/')).Content
    $match = [regex]::Match($html, 'const T="([0-9a-f]{40})"')
    Check 'embedded UI served with launch token' $match.Success
    $script:headers = @{'X-Token'=$match.Groups[1].Value}
}
try {
    $process = Start-TestHost
    Connect-TestHost
    $status = Call-Api '/api/status'
    Check 'actual Windows executable starts' ($status.version -eq $expectedVersion -and !$status.engine)
    $read = Call-Api '/api/history' '{"type":"read","model":"L5290","serial":"WINDOWS-TEST","pads":[]}'
    Check 'Windows atomic reading save succeeds' $read.ok
    $requestId = [Guid]::NewGuid().ToString('N')
    $target = @{requestId=$requestId; model='L5290'; serial='WINDOWS-TEST'; transport='net'; address='192.0.2.1'; force=$false; forceYes=$false} | ConvertTo-Json -Compress
    # No engine is present in this isolated folder: no printer can be contacted.
    $result = Call-Api '/api/reset' $target
    Check 'missing engine failure returned' (!$result.ok -and $result.error -match 'could not start')
    $history = @(Call-Api '/api/history')
    Check ('Windows failure journal is readable: ' + ($history | ConvertTo-Json -Compress -Depth 8)) ($history.Count -eq 2 -and $history[1].status -eq 'failed')
    $records = @(Get-ChildItem -LiteralPath (Join-Path $testFolder 'data\attempts') -Filter '*.json')
    Check 'Windows attempt filename valid' ($records.Count -eq 1 -and $records[0].Name -match '^\d{10}-[0-9a-f]{32}\.json$')
    $duplicate = Call-Api '/api/reset' $target
    Check 'Windows duplicate refused durably' (!$duplicate.ok -and $duplicate.error -match 'already handled')
    $rawWrite = Call-Api '/api/run' "--yes`n--json`n--no-update`n--model`nL5290`n--ip`n192.0.2.1"
    Check 'Windows direct-write bypass refused' (!$rawWrite.ok -and $rawWrite.error -match 'Direct engine writes')
    $process.Kill(); $process.WaitForExit(); $process.Dispose(); $process = $null
    Remove-Item -LiteralPath (Join-Path $testFolder 'data\port.txt')
    $process = Start-TestHost
    Connect-TestHost
    $history = @(Call-Api '/api/history')
    Check 'service records survive Windows restart' ($history.Count -eq 2 -and $history[1].id -eq $requestId)
    $updates = Call-Api '/api/appupdate/status'
    Check 'Windows app updater reports actual version' ($updates.supported -and $updates.currentVersion -eq $expectedVersion)
    $preference = Call-Api '/api/appupdate/preferences' '0'
    Check 'automatic check preference persists' ($preference.ok -and !(Call-Api '/api/appupdate/status').autoCheck)
    $invalid = Call-Api '/api/appupdate/install' ''
    Check 'unprepared install does not close the host' (!$invalid.ok -and (Call-Api '/api/status').version -eq $expectedVersion)
    if (!$updates.tokenStored) {
        $saved = Call-Api '/api/appupdate/token' 'github_pat_LOCAL_TEST_ONLY_1234567890'
        Check 'Windows Credential Manager stores app access' ($saved.ok -and (Call-Api '/api/appupdate/status').tokenStored)
        $removed = Call-Api '/api/appupdate/token' ''
        Check 'saved app access can be removed' ($removed.ok -and !(Call-Api '/api/appupdate/status').tokenStored)
    }
    $stagedFolder=Join-Path $testFolder 'data\updates\99.0.0'
    $null=New-Item -ItemType Directory -Path $stagedFolder -Force
    $stagedExe=Join-Path $stagedFolder 'EpsonResetterPro.exe'
    Copy-Item -LiteralPath $testExe -Destination $stagedExe
    $originalHash=(Get-FileHash -LiteralPath $testExe -Algorithm SHA256).Hash.ToLowerInvariant()
    $manifest=@{version='99.0.0';hash=$originalHash;stagedPath=$stagedExe;appPath=$testExe}|ConvertTo-Json -Compress
    [IO.File]::WriteAllText((Join-Path $testFolder 'data\app-update-manifest.json'),$manifest,(New-Object Text.UTF8Encoding($false)))
    $queued=Call-Api '/api/appupdate/install' ''
    Check 'native update endpoint queues a verified local installation' ($queued.ok -and $queued.restarting)
    Check 'native host exits for the updater' $process.WaitForExit(10000)
    $process.Dispose();$process=$null
    $statusPath=Join-Path $testFolder 'data\app-update-status.json'
    $rolledBack=$false
    for($i=0;$i -lt 80;$i++) {
        if(Test-Path -LiteralPath $statusPath){$state=Get-Content -LiteralPath $statusPath -Raw|ConvertFrom-Json;if($state.state -eq 'rolled-back'){$rolledBack=$true;break}}
        Start-Sleep -Milliseconds 500
    }
    Check 'embedded installer rolls back a wrong application version' $rolledBack
    $process=Get-Process -Name EpsonResetterPro -ErrorAction SilentlyContinue|Where-Object {$_.Path -eq $testExe}|Select-Object -First 1
    Check 'rollback restarts the original application' ($null -ne $process -and !$process.HasExited)
    Check 'embedded installer restores the exact executable' ((Get-FileHash -LiteralPath $testExe -Algorithm SHA256).Hash.ToLowerInvariant() -eq $originalHash)
    "${script:checks} Windows executable checks passed (isolated folder; no printer operations)"
} finally {
    if ($process) {
        if (!$process.HasExited) { $process.Kill(); $process.WaitForExit() }
        $process.Dispose()
    }
    Get-Process -Name EpsonResetterPro -ErrorAction SilentlyContinue|Where-Object {$_.Path -eq $testExe}|ForEach-Object {$_.Kill();$_.WaitForExit()}
    $resolved = [IO.Path]::GetFullPath($testFolder)
    if ([IO.Path]::GetDirectoryName($resolved).TrimEnd('\') -ne $tempRoot -or [IO.Path]::GetFileName($resolved) -notmatch '^erp-win-[0-9a-f]{32}$') { throw 'Unexpected cleanup target' }
    Remove-Item -LiteralPath $resolved -Recurse -Force
}
