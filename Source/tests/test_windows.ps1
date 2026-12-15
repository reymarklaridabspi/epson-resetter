param([string]$Executable = (Join-Path $PSScriptRoot '..\out\EpsonResetterPro.exe'))
$ErrorActionPreference = 'Stop'
$tempRoot = [IO.Path]::GetFullPath([IO.Path]::GetTempPath()).TrimEnd('\')
$testFolder = Join-Path $tempRoot ('erp-win-' + [Guid]::NewGuid().ToString('N'))
$null = New-Item -ItemType Directory -Path $testFolder
$testExe = Join-Path $testFolder 'EpsonResetterPro.exe'
Copy-Item -LiteralPath $Executable -Destination $testExe
$script:checks = 0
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
    Check 'actual Windows executable starts' ($status.version -eq '1.4.0' -and !$status.engine)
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
    "${script:checks} Windows executable checks passed (isolated folder; no printer operations)"
} finally {
    if ($process) {
        if (!$process.HasExited) { $process.Kill(); $process.WaitForExit() }
        $process.Dispose()
    }
    $resolved = [IO.Path]::GetFullPath($testFolder)
    if ([IO.Path]::GetDirectoryName($resolved).TrimEnd('\') -ne $tempRoot -or [IO.Path]::GetFileName($resolved) -notmatch '^erp-win-[0-9a-f]{32}$') { throw 'Unexpected cleanup target' }
    Remove-Item -LiteralPath $resolved -Recurse -Force
}
