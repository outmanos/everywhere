# Everything's -install-all-users-... and -uninstall-all-users-... switches, run elevated. The program is pointed at a
# registry key of the test's own under HKEY_LOCAL_MACHINE and a shortcut folder of its own (EVERYWHERE_TEST_REGISTRY_ROOT,
# EVERYWHERE_TEST_SHORTCUT_ROOT) and a settings file of its own (-config), so the machine's real places are not touched.
# Prints "ok: ..." and "FAIL: ..." lines for tools/windows_matrix.py; tools/installer_test.ps1 runs it when elevated.
#
#   powershell -ExecutionPolicy Bypass -File tools/all_users_switches_test.ps1 [-Stage target\stage-dev] > all-users.log
param(
    [string]$Stage = (Join-Path $PSScriptRoot '..\target\stage-dev')
)
$ErrorActionPreference = 'Continue'
$Stage = (Resolve-Path $Stage).Path
$program = Join-Path $Stage 'everywhere.exe'
$failures = 0
function Check([bool]$ok, [string]$what) {
    if ($ok) { Write-Output "ok: $what" } else { Write-Output "FAIL: $what"; $script:failures++ }
}
$elevated = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole(
    [Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $elevated) { Write-Output 'not elevated: the all-users switches were not checked'; exit 2 }
if (-not (Test-Path $program)) { Write-Output "no $program"; exit 2 }

# Keys an earlier run of this test could not remove.
$software = [Microsoft.Win32.Registry]::LocalMachine.OpenSubKey('Software')
$software.GetSubKeyNames() | Where-Object { $_ -like 'EverywhereAllUsersTest-*' } |
    ForEach-Object { [Microsoft.Win32.Registry]::LocalMachine.DeleteSubKeyTree("Software\$_", $false) }
$software.Close()
$id = [Guid]::NewGuid().ToString('N').Substring(0, 8)
$root = "Software\EverywhereAllUsersTest-$id"
$machine = "HKLM:\$root"
$user = "HKCU:\$root"
$work = Join-Path ([IO.Path]::GetTempPath()) "everywhere-all-users-test-$id"
New-Item -ItemType Directory -Force $work | Out-Null
$config = Join-Path $work 'settings.ini'
Set-Content -Path $config -Value "[options]`r`nprobe=1" -Encoding ascii

function Get-Default([string]$key) {
    if (-not (Test-Path $key)) { return '' }
    return (Get-Item $key).GetValue('')
}
function Get-LinkTarget([string]$path) {
    if (-not (Test-Path $path)) { return '' }
    return (New-Object -ComObject WScript.Shell).CreateShortcut($path).TargetPath
}
function Invoke-Switch([string]$switch) {
    $env:EVERYWHERE_TEST_REGISTRY_ROOT = $root
    $env:EVERYWHERE_TEST_SHORTCUT_ROOT = $work
    try {
        $p = Start-Process -FilePath $program -ArgumentList "-config `"$config`" -$switch" -Wait -PassThru -WindowStyle Hidden
        return $p.ExitCode
    } finally {
        Remove-Item Env:EVERYWHERE_TEST_REGISTRY_ROOT, Env:EVERYWHERE_TEST_SHORTCUT_ROOT -ErrorAction SilentlyContinue
    }
}

$quoted = "`"$program`""
$parts = [ordered]@{
    'folder-context-menu'   = @{ what = 'the folder context menu'; on = { (Get-Default "$machine\Classes\Directory\shell\Everywhere\command") -eq "$quoted -path `"%1`"" -and
            (Get-Default "$machine\Classes\Directory\Background\shell\Everywhere\command") -eq "$quoted -path `"%V`"" -and
            (Get-Default "$machine\Classes\Drive\shell\Everywhere\command") -eq "$quoted -path `"%1`"" };
        off = { -not (Test-Path "$machine\Classes\Directory\shell\Everywhere") -and -not (Test-Path "$machine\Classes\Drive\shell\Everywhere") } }
    'url-protocol'          = @{ what = 'the es: URL protocol'; on = { (Get-Default "$machine\Classes\es\shell\open\command") -eq "$quoted -url `"%1`"" };
        off = { -not (Test-Path "$machine\Classes\es") } }
    'efu-association'       = @{ what = 'the .efu file association'; on = { (Get-Default "$machine\Classes\.efu") -eq 'Everywhere.FileList' -and
            (Get-Default "$machine\Classes\Everywhere.FileList\shell\open\command") -eq "$quoted -filelist `"%1`"" };
        off = { -not (Test-Path "$machine\Classes\.efu") -and -not (Test-Path "$machine\Classes\Everywhere.FileList") } }
    'start-menu-shortcuts'  = @{ what = 'the Start menu shortcut'; on = { (Get-LinkTarget "$work\AllUsers\Programs\Everywhere.lnk") -ieq $program };
        off = { -not (Test-Path "$work\AllUsers\Programs\Everywhere.lnk") } }
    'desktop-shortcut'      = @{ what = 'the desktop shortcut'; on = { (Get-LinkTarget "$work\AllUsers\Desktop\Everywhere.lnk") -ieq $program };
        off = { -not (Test-Path "$work\AllUsers\Desktop\Everywhere.lnk") } }
    'run-on-system-startup' = @{ what = 'the sign-in entry'; on = { $v = (Get-ItemProperty "$machine\Run" -ErrorAction SilentlyContinue).Everywhere
            [bool]$v -and $v.Contains($program) };
        off = { -not (Get-ItemProperty "$machine\Run" -ErrorAction SilentlyContinue).Everywhere } }
}

try {
    foreach ($name in $parts.Keys) {
        $part = $parts[$name]
        $code = Invoke-Switch "install-all-users-$name"
        Check ($code -eq 0 -and (& $part.on)) "-install-all-users-$name adds $($part.what) for all users"
        $code = Invoke-Switch "uninstall-all-users-$name"
        Check ($code -eq 0 -and (& $part.off)) "-uninstall-all-users-$name removes $($part.what) for all users"
    }
    $userTouched = (Test-Path $user) -or (Test-Path "$work\Programs") -or (Test-Path "$work\Desktop")
    $settings = (Get-Content $config -Raw).Trim()
    Check (-not $userTouched -and $settings -eq "[options]`r`nprobe=1") 'the all-users switches leave this user''s places and Options as they were'
} finally {
    # (Remove-Item -Recurse leaves registry keys behind in Windows PowerShell 5.1.)
    [Microsoft.Win32.Registry]::LocalMachine.DeleteSubKeyTree($root, $false)
    [Microsoft.Win32.Registry]::CurrentUser.DeleteSubKeyTree($root, $false)
    Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue
}
Write-Output "$failures failed"
exit $failures
