param(
    [Parameter(Mandatory)]
    [string]$BinaryDirectory,
    [switch]$FreshProfile
)

$ErrorActionPreference = 'Stop'
$bin = (Resolve-Path -LiteralPath $BinaryDirectory).Path
$scratch = Join-Path ([IO.Path]::GetTempPath()) ("everywhere-smoke-" + [guid]::NewGuid())
$root = Join-Path $scratch 'files with spaces'
$pipe = 'everywhere-standalone-' + [guid]::NewGuid()
$backend = $null
$gui = $null
$consoleEncoding = [Console]::OutputEncoding

function Start-FixtureProcess($name, $arguments, $redirect) {
    $info = [Diagnostics.ProcessStartInfo]::new((Join-Path $bin $name))
    $info.UseShellExecute = $false
    $info.RedirectStandardInput = $redirect
    $info.RedirectStandardOutput = $redirect
    $info.RedirectStandardError = $redirect
    $info.Environment['APPDATA'] = $scratch
    $info.Environment['LOCALAPPDATA'] = $scratch
    if ($FreshProfile) { $info.Environment['USERPROFILE'] = $root }
    # These arguments are paths ending in a file or directory name, or fixed switches and search text.
    $info.Arguments = ($arguments | ForEach-Object { '"' + $_ + '"' }) -join ' '
    return [Diagnostics.Process]::Start($info)
}

try {
    [Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
    New-Item -ItemType Directory -Path $root | Out-Null
    $name = 'caf' + [char]0x00e9 + ' needle.txt'
    Set-Content -LiteralPath (Join-Path $root $name) -Value 'fixture'
    $arguments = @('--standalone', $pipe)
    if (!$FreshProfile) { $arguments += $root }
    $backend = Start-FixtureProcess 'everywhered.exe' $arguments $true
    $ready = $backend.StandardOutput.ReadLineAsync()
    if (!$ready.Wait(5000) -or $ready.Result -ne 'ready') {
        $detail = if ($backend.HasExited) { $backend.StandardError.ReadToEnd() } else { 'timed out' }
        throw "Standalone backend did not start. Run the smoke test as a standard user. $detail"
    }

    $deadline = [DateTime]::UtcNow.AddSeconds(10)
    do {
        $rows = & (Join-Path $bin 'es.exe') -socket $pipe -name -json needle | ConvertFrom-Json
        if ($LASTEXITCODE -ne 0) { throw 'CLI search failed.' }
        if ($rows.Count -eq 1) { break }
        Start-Sleep -Milliseconds 100
    } until ([DateTime]::UtcNow -ge $deadline)
    if ($rows.Count -ne 1 -or $rows[0].name -ne $name) { throw "Expected $name in CLI results." }

    $image = Join-Path $scratch 'results.png'
    $gui = Start-FixtureProcess 'everywhere.exe' @('--socket', $pipe, '--search', 'needle', '--screenshot', $image) $false
    if (!$gui.WaitForExit(15000) -or $gui.ExitCode -ne 0 -or !(Test-Path -LiteralPath $image)) {
        throw 'The GUI did not render a search from the Windows backend.'
    }
    Write-Output 'Windows standalone pipe, CLI search, and GUI search passed.'
} finally {
    [Console]::OutputEncoding = $consoleEncoding
    if ($gui -and !$gui.HasExited) { $gui.Kill(); $gui.WaitForExit() }
    if ($backend -and !$backend.HasExited) {
        $backend.StandardInput.Close()
        if (!$backend.WaitForExit(2000)) { $backend.Kill(); $backend.WaitForExit() }
    }
    if (Test-Path -LiteralPath $scratch) { Remove-Item -LiteralPath $scratch -Recurse -Force }
}
