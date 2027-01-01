# Installer and service test for Windows. Builds the installer from a staged app, installs it silently, checks what
# it did, and uninstalls it. Prints "ok: ..." and "FAIL: ..." lines like the window test, so the output can be given
# to tools/windows_matrix.py with --window-log.
#
#   powershell -ExecutionPolicy Bypass -File tools/installer_test.ps1 [-Stage target\stage-dev] > installer.log
#
# Without administrator rights it checks the per-user installation, a copy that was not installed, the modes that
# need no service, and (when an Everywhere service is running) that the service lists only what the user may list.
# Run elevated on a machine without an EverywhereIndex service (a clean VM or a CI runner), it also installs for all
# users with the service, stops and starts it, runs the helper and administrator modes, installs and removes the
# service from a copy as Options does, and uninstalls. It never touches a service it did not create, and refuses to
# run when Everywhere is installed or its shortcuts exist, so nothing of the machine's own is replaced or removed.
param(
    [string]$Stage = (Join-Path $PSScriptRoot '..\target\stage-dev'),
    # Another installer script beside everywhere.iss, to see that a check fails with an older one.
    [string]$Script = 'everywhere.iss'
)
# Not Stop: in Windows PowerShell a native program's error output (es before the backend is up) would end the script.
$ErrorActionPreference = 'Continue'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$Stage = (Resolve-Path $Stage).Path
$failures = 0
function Check([bool]$ok, [string]$what) {
    if ($ok) { Write-Output "ok: $what" } else { Write-Output "FAIL: $what"; $script:failures++ }
}
function Note([string]$text) { Write-Output "  $text" }

$appId = '{753F0556-0DEC-4937-B300-5C5A919ED88B}_is1'
$userKey = "HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\$appId"
$machineKey = "HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\$appId"
$userPrograms = [Environment]::GetFolderPath('Programs')
$userDesktop = [Environment]::GetFolderPath('Desktop')
$commonPrograms = [Environment]::GetFolderPath('CommonPrograms')
$commonDesktop = [Environment]::GetFolderPath('CommonDesktopDirectory')
$elevated = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole(
    [Security.Principal.WindowsBuiltInRole]::Administrator)

# Nothing of the machine's own may be in the way.
$inTheWay = @($userKey, $machineKey) | Where-Object { Test-Path $_ }
$inTheWay += @("$userPrograms\Everywhere.lnk", "$userDesktop\Everywhere.lnk", "$commonPrograms\Everywhere.lnk",
    "$commonDesktop\Everywhere.lnk") | Where-Object { Test-Path $_ }
if ($inTheWay) {
    Write-Output "Everywhere is installed here or its shortcuts exist; not testing: $($inTheWay -join ', ')"
    exit 2
}
foreach ($name in 'everywhere.exe', 'everywhered.exe', 'es.exe') {
    if (-not (Test-Path (Join-Path $Stage $name))) { Write-Output "the staged app has no $name ($Stage)"; exit 2 }
}
$iscc = (Get-Command iscc -ErrorAction SilentlyContinue).Source
if (-not $iscc) {
    $iscc = @("$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe", "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe",
        "$env:ProgramFiles\Inno Setup 6\ISCC.exe") | Where-Object { Test-Path $_ } | Select-Object -First 1
}
if (-not $iscc) { Write-Output 'Inno Setup (ISCC.exe) is not installed'; exit 2 }

$work = Join-Path ([IO.Path]::GetTempPath()) ("everywhere-installer-test-" + [Guid]::NewGuid().ToString('N').Substring(0, 8))
New-Item -ItemType Directory -Force $work | Out-Null
$data = Join-Path $work 'data'          # LOCALAPPDATA of every backend started here
$tree = Join-Path $work 'tree'          # what the backends index
New-Item -ItemType Directory -Force $data, (Join-Path $tree 'sub') | Out-Null
Set-Content -Path (Join-Path $tree 'installer-probe.txt') -Value 'x' -Encoding ascii
Set-Content -Path (Join-Path $tree 'sub\installer-probe-inner.txt') -Value 'x' -Encoding ascii
$backends = @()
$installedForAll = $false
$serviceFromCopy = $false

function Wait-Until([scriptblock]$condition, [int]$seconds = 30) {
    $deadline = (Get-Date).AddSeconds($seconds)
    while ((Get-Date) -lt $deadline) {
        if (& $condition) { return $true }
        Start-Sleep -Milliseconds 250
    }
    return [bool](& $condition)
}

# A backend keeps running while its standard input is open and nothing arrives on it. A pipe from a process that
# writes nothing does that (a .NET redirected input writes a byte order mark, and a PowerShell pipeline starts the
# program only once the command before it ends).
function Start-Backend([string]$exe, [string[]]$arguments) {
    $pipe = $arguments[1]
    $quoted = ($arguments | ForEach-Object { "`"$_`"" }) -join ' '
    $sleeper = "`"$PSHOME\powershell.exe`" -NoProfile -Command `"Start-Sleep -Seconds 600 # $pipe`""
    $previous = $env:LOCALAPPDATA
    $env:LOCALAPPDATA = $data
    try {
        Start-Process -FilePath $env:ComSpec -ArgumentList "/s /c `"$sleeper | `"$exe`" $quoted 2> `"$work\$pipe.err`"`"" -WindowStyle Hidden | Out-Null
    } finally {
        $env:LOCALAPPDATA = $previous
    }
    $script:backends += $pipe
}

function Show-BackendError([string]$pipe) {
    $file = Join-Path $work "$pipe.err"
    if (Test-Path $file) { Get-Content $file | Select-Object -First 5 | ForEach-Object { Note "${pipe}: $_" } }
}

function Stop-Backends {
    foreach ($pipe in $script:backends) {
        Get-CimInstance Win32_Process -ErrorAction SilentlyContinue |
            Where-Object { $_.CommandLine -and $_.CommandLine.Contains($pipe) -and $_.ProcessId -ne $PID } |
            ForEach-Object { Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }
    }
    $script:backends = @()
}

# Until a window started with -instance answers a second start. One that runs as administrator answers none: it gets time.
function Wait-Window {
    if ($elevated) { Start-Sleep -Seconds 4; return $true }
    return Wait-Until { [bool]([IO.Directory]::GetFiles('\\.\pipe\') -match "installer-test-$PID") } 20
}

# The names es prints for a search inside the test tree, once the backend answers.
function Find-Names([string]$es, [string]$pipe, [string]$text, [string]$folder = $tree) {
    $script:found = @()
    Wait-Until {
        $out = & $es -socket $pipe -path $folder -name $text 2>$null
        $script:found = @($out | Where-Object { $_ } | ForEach-Object { $_.Trim().TrimEnd('/', '\') })
        $LASTEXITCODE -eq 0 -and $script:found.Count -gt 0
    } 30 | Out-Null
    return @($script:found)
}

function Get-Machine([string]$path) {
    $bytes = [IO.File]::ReadAllBytes($path)
    $pe = [BitConverter]::ToInt32($bytes, 0x3C)
    return [BitConverter]::ToUInt16($bytes, $pe + 4)
}

function Get-LinkTarget([string]$path) {
    if (-not (Test-Path $path)) { return '' }
    return (New-Object -ComObject WScript.Shell).CreateShortcut($path).TargetPath
}

try {
    # The installer is built from the staged app.
    $out = Join-Path $work 'out'
    & $iscc /Q "/DStageDir=$Stage" /DAppVersion=0.0.0 "/DOutputDir=$out" (Join-Path $repo "packaging\windows\$Script") | Out-Null
    $setup = Join-Path $out 'Everywhere-Setup-0.0.0.exe'
    Check (Test-Path $setup) 'the installer is built from the staged program'
    if (-not (Test-Path $setup)) { throw 'no installer' }

    # Per user, without administrator rights, manual indexing, with the desktop shortcut and Everything's installer
    # options. The program those options run keeps its settings and registry keys in the test's own places (APPDATA and
    # EVERYWHERE_TEST_REGISTRY_ROOT, inherited from Setup), so the user's own are not touched.
    $app = Join-Path $work 'app'
    $appData = Join-Path $work 'appdata'
    New-Item -ItemType Directory -Force $appData | Out-Null
    $registryRoot = 'Software\EverywhereInstallerTest-' + [Guid]::NewGuid().ToString('N').Substring(0, 8)
    $testKey = "HKCU:\$registryRoot"
    $savedAppData = $env:APPDATA
    $env:APPDATA = $appData
    # The backend's config file, with a kind already there that the FAT option must keep.
    $localData = Join-Path $work 'localappdata'
    New-Item -ItemType Directory -Force (Join-Path $localData 'Everywhere') | Out-Null
    $backendConfig = Join-Path $localData 'Everywhere\everywhered.conf'
    # With the byte order mark that the installer of 1.0.0 wrote, and a name outside ASCII.
    $folderName = 'D:\' + [char]0xE9 + [char]0x65E5
    [IO.File]::WriteAllText($backendConfig, "# kept`r`nauto-include-fixed = refs`r`n# $folderName`r`n", (New-Object Text.UTF8Encoding $true))
    $savedLocalData = $env:LOCALAPPDATA
    $env:LOCALAPPDATA = $localData
    $env:EVERYWHERE_TEST_REGISTRY_ROOT = $registryRoot
    try {
        $p = Start-Process -FilePath $setup -Wait -PassThru -ArgumentList '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART',
            '/CURRENTUSER', "/DIR=`"$app`"", '/INDEXINGMODE=manual', '/TASKS=desktopicon,checkupdates,startup,foldermenu,urlprotocol,efuassociation,fatvolumes',
            "/LOG=`"$work\setup.log`""
    } finally {
        $env:APPDATA = $savedAppData
        $env:LOCALAPPDATA = $savedLocalData
        Remove-Item Env:EVERYWHERE_TEST_REGISTRY_ROOT -ErrorAction SilentlyContinue
    }
    $fixed = @(Get-Content $backendConfig | Where-Object { $_ -match '^\s*auto-include-fixed\s*=' })
    $comment = @(Get-Content $backendConfig | Where-Object { $_ -eq '# kept' })
    if ($fixed.Count -ne 1 -or $fixed[0] -notmatch '=\s*refs,\s*fat\s*$') { Note "backend config: $((Get-Content $backendConfig) -join ' | ')" }
    Check ($fixed.Count -eq 1 -and $fixed[0] -match '=\s*refs,\s*fat\s*$' -and $comment.Count -eq 1) 'the installer option "Automatically index FAT volumes" adds fat to the volumes indexed automatically, keeping the rest'
    $first = [IO.File]::ReadAllBytes($backendConfig)[0]
    $kept = [IO.File]::ReadAllText($backendConfig, (New-Object Text.UTF8Encoding $false)).Contains($folderName)
    Check ($first -eq [byte][char]'#' -and $kept) 'the backend''s config file has no byte order mark after it, and its other lines are as they were'
    $run = (Get-ItemProperty "$testKey\Run" -Name Everywhere -ErrorAction SilentlyContinue).Everywhere
    Check ($run -and $run.Contains("$app\everywhere.exe")) 'the installer option "Start on system startup" adds Everywhere to the user''s startup'
    Check (Test-Path "$testKey\Classes\Folder\shell\Search Everywhere...") 'the installer option "Show folder context menu item" adds the folder menu item'
    Check ($null -ne (Get-ItemProperty "$testKey\Classes\es" -ErrorAction SilentlyContinue).'URL Protocol') 'the installer option "es: URL Protocol" registers the es: protocol'
    Check (Test-Path "$testKey\Classes\.efu") 'the installer option "EFU file association" associates .efu files'
    $ini = Join-Path $appData 'Everywhere\Everywhere.ini'
    Check ((Test-Path $ini) -and ((Get-Content $ini -Raw) -match '(?m)^checkUpdates=true')) 'the installer option "Check for updates on startup" turns the check on'
    $installed = $p.ExitCode -eq 0 -and (Test-Path "$app\everywhere.exe") -and (Test-Path "$app\everywhered.exe") -and
        (Test-Path "$app\es.exe") -and (Test-Path $userKey)
    if (-not $installed) { Note "setup exit $($p.ExitCode)" }
    Check $installed 'the installer installs the program for the current user'
    $machines = @('everywhere.exe', 'everywhered.exe', 'es.exe') | ForEach-Object { if (Test-Path "$app\$_") { Get-Machine "$app\$_" } }
    Check ($machines.Count -eq 3 -and -not ($machines | Where-Object { $_ -ne 0x8664 })) 'the installed programs are 64-bit (x64)'
    Check ((Get-LinkTarget "$userPrograms\Everywhere.lnk") -ieq "$app\everywhere.exe") 'the installer makes a Start menu shortcut'
    Check ((Get-LinkTarget "$userDesktop\Everywhere.lnk") -ieq "$app\everywhere.exe") 'the installer makes a desktop shortcut when it is asked to'
    $mode = if (Test-Path "$app\indexing-mode") { (Get-Content "$app\indexing-mode" -Raw).Trim() } else { '' }
    Check ($mode -eq 'manual') 'the installer can leave indexing to be set up later (manual mode)'
    Get-Process everywhere -ErrorAction SilentlyContinue | Where-Object { $_.Path -ieq "$app\everywhere.exe" } | Stop-Process -Force
    # Installed again over a copy from before the window was everywhere.exe: the old everywhere-gui.exe goes.
    Set-Content -Path "$app\everywhere-gui.exe" -Value 'old'
    $p = Start-Process -FilePath $setup -Wait -PassThru -ArgumentList '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART',
        '/CURRENTUSER', "/DIR=`"$app`"", '/INDEXINGMODE=manual', '/TASKS=desktopicon', "/LOG=`"$work\setup-again.log`""
    Check ($p.ExitCode -eq 0 -and -not (Test-Path "$app\everywhere-gui.exe") -and (Test-Path "$app\everywhere.exe")) 'installing over a copy from before the rename removes everywhere-gui.exe'
    Get-Process everywhere -ErrorAction SilentlyContinue | Where-Object { $_.Path -ieq "$app\everywhere.exe" } | Stop-Process -Force

    # The installed backend indexes a folder without the service.
    $es = "$app\es.exe"
    $pipe = 'everywhere-installer-test-' + [Guid]::NewGuid().ToString('N').Substring(0, 8)
    Start-Backend "$app\everywhered.exe" @('--standalone', $pipe, $tree) | Out-Null
    $names = Find-Names $es $pipe 'installer-probe'
    Check ($names -contains 'installer-probe.txt' -and $names -contains 'installer-probe-inner.txt') 'a folder is indexed and searched without the service'
    Stop-Backends

    # Administrator mode needs elevation; without it the backend says so instead of indexing.
    if (-not $elevated) {
        $err = Join-Path $work 'admin.err'
        $p = Start-Process -FilePath "$app\everywhered.exe" -ArgumentList '--administrator', 'everywhere-installer-admin', "`"$tree`"" -Wait -PassThru -NoNewWindow -RedirectStandardError $err -RedirectStandardOutput (Join-Path $work 'admin.out')
        $message = if (Test-Path $err) { Get-Content $err -Raw } else { '' }
        Check ($p.ExitCode -ne 0 -and $message -match 'administrator') 'administrator mode will not start without elevation, and says why'
    }

    # A copy that was never installed runs: the window program starts from its own folder (with its own Qt files) and
    # lists its languages, the backend indexes and es searches.
    $portable = Join-Path $work 'portable'
    Copy-Item -Recurse $Stage $portable
    Remove-Item "$portable\indexing-mode" -ErrorAction SilentlyContinue
    Set-Content "$portable\portable-settings" '1' -Encoding ascii
    # (The staged app ships only the Windows platform plugin, so no offscreen platform here; this switch opens no window.)
    $menuFile = Join-Path $work 'languages.txt'
    $gui = Start-Process -FilePath "$portable\everywhere.exe" -ArgumentList '--dump-languages', "`"$menuFile`"" -PassThru -WindowStyle Hidden
    if (-not $gui.WaitForExit(60000)) { Stop-Process -Id $gui.Id -Force; Note 'the window program did not finish listing its languages' }
    $menus = if (Test-Path $menuFile) { Get-Content $menuFile } else { @() }
    $pipe = 'everywhere-installer-portable-' + [Guid]::NewGuid().ToString('N').Substring(0, 8)
    Start-Backend "$portable\everywhered.exe" @('--standalone', $pipe, $tree) | Out-Null
    $names = Find-Names "$portable\es.exe" $pipe 'installer-probe'
    Check (($menus | Measure-Object).Count -gt 10 -and $names -contains 'installer-probe.txt') 'a copy of the program that was not installed runs and searches'
    Stop-Backends

    # Everything's switches that choose indexing as administrator or running as administrator: they write the indexing
    # mode beside the program (the copy's folder, which this account may write) and exit.
    function Set-ModeBySwitch([string]$switch) {
        $w = Start-Process -FilePath "$portable\everywhere.exe" -ArgumentList $switch -PassThru -WindowStyle Hidden
        if (-not $w.WaitForExit(30000)) { Stop-Process -Id $w.Id -Force; return "timeout" }
        $mode = if (Test-Path "$portable\indexing-mode") { (Get-Content -Raw "$portable\indexing-mode").Trim() } else { 'manual' }
        return "$($w.ExitCode) $mode"
    }
    Check ((Set-ModeBySwitch '-enable-index-as-admin') -eq '0 helper') '-enable-index-as-admin indexes in a process running as administrator from then on'
    Check ((Set-ModeBySwitch '-disable-run-as-admin') -eq '0 helper') '-disable-run-as-admin leaves indexing as administrator alone'
    Check ((Set-ModeBySwitch '-disable-index-as-admin') -eq '0 manual') '-disable-index-as-admin goes back to indexing as the user'
    Check ((Set-ModeBySwitch '-enable-run-as-admin') -eq '0 administrator') '-enable-run-as-admin runs the program as administrator from then on'
    Check ((Set-ModeBySwitch '-disable-run-as-admin') -eq '0 manual') '-disable-run-as-admin goes back to running as the user'
    Remove-Item "$portable\indexing-mode" -ErrorAction SilentlyContinue

    # The service lists for a user only what that user may list (Everything's lists every name to any user).
    $service = Get-Service EverywhereIndex -ErrorAction SilentlyContinue
    if ($service -and $service.Status -eq 'Running' -and -not $elevated) {
        $pipe = 'everywhere-installer-client-' + [Guid]::NewGuid().ToString('N').Substring(0, 8)
        Start-Backend "$app\everywhered.exe" @('--service-client', $pipe, $tree) | Out-Null
        $open = Find-Names $es $pipe 'installer-probe'
        Stop-Backends
        $shut = "$env:SystemRoot\System32\config"
        $listable = $true
        try { Get-ChildItem $shut -ErrorAction Stop | Out-Null } catch { $listable = $false }
        $pipe = 'everywhere-installer-shut-' + [Guid]::NewGuid().ToString('N').Substring(0, 8)
        Start-Backend "$app\everywhered.exe" @('--service-client', $pipe, $shut) | Out-Null
        # The service scans as LocalSystem, as Everything's does (docs/decisions/0003-windows-raw-indexing.md), so a
        # folder this user cannot list still has its names in the answer.
        $answer = ''
        Wait-Until {
            $script:answer = (& cmd /c "`"$es`" -socket $pipe -path `"$shut`" -get-result-count 2>&1") -join ' '
            $script:answer -match '^\s*[1-9]\d*\s*$'
        } 30 | Out-Null
        Stop-Backends
        if (-not $listable) {
            $names = $script:answer -match '^\s*[1-9]\d*\s*$'
            if (-not $names) { Note "es in $shut through the service: $($script:answer)" }
            Check ($open -contains 'installer-probe.txt' -and $names) 'the service lists names to any user, as Everything''s does, even where that user cannot list'
        }
    }

    # Uninstalling removes the program, its shortcuts, its registration and the files it made.
    $env:APPDATA = $appData
    $env:EVERYWHERE_TEST_REGISTRY_ROOT = $registryRoot
    try {
        $p = Start-Process -FilePath "$app\unins000.exe" -Wait -PassThru -ArgumentList '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART'
    } finally {
        $env:APPDATA = $savedAppData
        Remove-Item Env:EVERYWHERE_TEST_REGISTRY_ROOT -ErrorAction SilentlyContinue
    }
    $gone = Wait-Until { -not (Test-Path $userKey) -and -not (Test-Path "$app\everywhere.exe") -and -not (Test-Path "$app\indexing-mode") -and
        -not (Test-Path "$userPrograms\Everywhere.lnk") -and -not (Test-Path "$userDesktop\Everywhere.lnk") } 60
    Check $gone 'the uninstaller removes the program, its shortcuts and its registration'
    $left = @("$testKey\Classes\Folder\shell\Search Everywhere...", "$testKey\Classes\es", "$testKey\Classes\.efu") | Where-Object { Test-Path $_ }
    if (Get-ItemProperty "$testKey\Run" -Name Everywhere -ErrorAction SilentlyContinue) { $left += 'Run' }
    if ($left) { Note "left after uninstalling: $($left -join ', ')" }
    Check (-not $left) 'the uninstaller takes out the startup entry, folder menu item, es: protocol and .efu association it added'
    Remove-Item $testKey -Recurse -Force -ErrorAction SilentlyContinue

    # Installed over, and uninstalled, while the window runs in the tray (its settings and data in the test's own places).
    $trayApp = Join-Path $work 'app tray'
    $trayRoaming = Join-Path $work 'tray-roaming'
    $trayLocal = Join-Path $work 'tray-local'
    $elsewhere = Join-Path $work 'elsewhere'
    New-Item -ItemType Directory -Force $trayRoaming, $trayLocal, $elsewhere | Out-Null
    Set-Content (Join-Path $elsewhere 'kept.txt') 'x' -Encoding ascii
    function Invoke-Setup([string[]]$more = @()) {
        $p = Start-Process -FilePath $setup -Wait -PassThru -ArgumentList (@('/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART',
            '/CURRENTUSER', "/DIR=`"$trayApp`"", '/INDEXINGMODE=manual', "/LOG=`"$work\setup-tray.log`"") + $more)
        return $p.ExitCode
    }
    function Start-Tray {
        $script:tray = Start-Process -FilePath "$trayApp\everywhere.exe" -ArgumentList '--startup', '-instance', "installer-test-$PID" -PassThru
        $script:tray.Handle | Out-Null
        $up = Wait-Until { @(Get-CimInstance Win32_Process -Filter "ParentProcessId=$($script:tray.Id) and Name='everywhered.exe'").Count -gt 0 } 20
        # It has a window to ask once it answers a second start.
        return $up -and (Wait-Window)
    }
    # The uninstaller's first process ends once the one it copied to a temporary folder has.
    function Invoke-Uninstall([string[]]$more) {
        Start-Process -FilePath "$trayApp\unins000.exe" -Wait -ArgumentList (@('/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART') + $more)
        Wait-Until { -not (Test-Path $userKey) -and -not (Test-Path "$trayApp\unins000.exe") } 15 | Out-Null
        if (Test-Path $trayApp) { Note "left: $((Get-ChildItem -Recurse -File $trayApp | Select-Object -First 5 -ExpandProperty Name) -join ', ')" }
    }
    $env:APPDATA = $trayRoaming
    $env:LOCALAPPDATA = $trayLocal
    try {
        Invoke-Setup '/TASKS=fatvolumes' | Out-Null
        $config = "$trayLocal\Everywhere\everywhered.conf"
        $text = if (Test-Path $config) { [Text.Encoding]::GetEncoding(28591).GetString([IO.File]::ReadAllBytes($config)) } else { '' }
        Check ($text -eq "auto-include-fixed = fat`r`n") 'a config file the installer makes has no byte order mark'
        $started = Start-Tray
        $code = Invoke-Setup @()
        $closed = $script:tray.WaitForExit(1000)
        Check ($started -and $code -eq 0 -and $closed) 'installing over a copy that runs in the tray closes it and finishes'
        if (-not $closed) { Stop-Process -Id $script:tray.Id -Force }
        # What an uninstallation that was cut short leaves: a window that runs, and no registration.
        $started = Start-Tray
        Remove-Item $userKey, "$trayApp\unins000.*" -Recurse -Force
        $code = Invoke-Setup @()
        Check ($started -and $code -eq 0 -and $script:tray.WaitForExit(1000) -and (Test-Path $userKey) -and (Test-Path "$trayApp\unins000.exe")) 'installing over what an unfinished uninstallation left works'
        if (-not $script:tray.HasExited) { Stop-Process -Id $script:tray.Id -Force }
        $started = Start-Tray
        Invoke-Uninstall @()
        $closed = $script:tray.WaitForExit(1000)
        Check ($started -and $closed -and -not (Test-Path $trayApp) -and -not (Test-Path $userKey)) 'uninstalling while it runs in the tray closes it and leaves nothing in the program folder'
        Check ($closed -and $script:tray.ExitCode -eq 0) 'and the window ended by itself, not by force'
        if (-not $closed) { Stop-Process -Id $script:tray.Id -Force; Wait-Until { -not (Test-Path $userKey) } 10 | Out-Null }
        Check ((Test-Path "$trayRoaming\Everywhere\Everywhere.ini") -and (Test-Path $config)) 'the settings and data stay when nothing is asked'
        # Removed only when asked to, and nothing that a junction in them leads to.
        Invoke-Setup @() | Out-Null
        cmd /c mklink /J "$trayRoaming\Everywhere\link" "$elsewhere" | Out-Null
        $started = Start-Tray
        Invoke-Uninstall '/REMOVEDATA=1'
        Check ($started -and -not (Test-Path "$trayRoaming\Everywhere") -and -not (Test-Path "$trayLocal\Everywhere") -and
            (Test-Path $trayRoaming) -and (Test-Path $trayLocal)) 'the uninstaller removes the settings and data when asked to, and nothing above them'
        Check (Test-Path "$elsewhere\kept.txt") 'what a junction in the settings folder leads to survives'
        if (-not $script:tray.HasExited) { Stop-Process -Id $script:tray.Id -Force }
        # Settings kept in the installation folder.
        foreach ($remove in $false, $true) {
            New-Item -ItemType Directory -Force "$trayRoaming\Everywhere" | Out-Null
            Set-Content "$trayRoaming\Everywhere\Everywhere.ini" 'x' -Encoding ascii
            Invoke-Setup @() | Out-Null
            Set-Content "$trayApp\portable-settings" '1' -Encoding ascii
            $started = Start-Tray
            $made = Wait-Until { Test-Path "$trayApp\Everywhere\Everywhere.ini" } 10
            $more = @('/NOCANCEL', '/REMOVEDATA=1') | Select-Object -First (1 + [int]$remove)
            Invoke-Uninstall $more
            if (-not $script:tray.HasExited) { Stop-Process -Id $script:tray.Id -Force }
            $others = Test-Path "$trayRoaming\Everywhere\Everywhere.ini"
            if ($remove) {
                Check ($started -and $made -and $others -and -not (Test-Path $trayApp)) 'settings kept in the installation folder are removed when asked to, and no others'
            } else {
                $names = @(Get-ChildItem $trayApp -ErrorAction SilentlyContinue | ForEach-Object { $_.Name })
                Check ($started -and $made -and $others -and "$names" -eq 'Everywhere' -and (Test-Path "$trayApp\Everywhere\Everywhere.ini")) 'settings kept in the installation folder stay when nothing is asked'
            }
        }
    } finally {
        $env:APPDATA = $savedAppData
        $env:LOCALAPPDATA = $savedLocalData
        if ($script:tray -and -not $script:tray.HasExited) { Stop-Process -Id $script:tray.Id -Force }
    }

    # A user command that fails is reported, as Everything's installer reports "Failed to execute user command":
    # HKCU\Software\Policies is read-only for a standard user, so the option cannot be set there. (Elevated, it can be.)
    if (-not $elevated) {
        $failApp = Join-Path $work 'app-fail'
        $env:APPDATA = $appData
        $env:LOCALAPPDATA = $localData
        $env:EVERYWHERE_TEST_REGISTRY_ROOT = 'Software\Policies\EverywhereInstallerTest-' + [Guid]::NewGuid().ToString('N').Substring(0, 8)
        try {
            $p = Start-Process -FilePath $setup -Wait -PassThru -ArgumentList '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART',
                '/CURRENTUSER', "/DIR=`"$failApp`"", '/INDEXINGMODE=manual', '/TASKS=urlprotocol', "/LOG=`"$work\setup-fail.log`""
            $logText = Get-Content "$work\setup-fail.log" -Raw -ErrorAction SilentlyContinue
            if ($logText -notmatch 'Failed to execute user command') { Note "setup-fail.log: $(($logText -split "`n" | Select-Object -Last 5) -join ' | ')" }
            Check ($p.ExitCode -eq 0 -and $logText -match 'Failed to execute user command: everywhere.exe -install-url-protocol \(error 1\)') 'the installer reports a user command that fails ("Failed to execute user command / Unable to run user command") and finishes'
            Start-Process -FilePath "$failApp\unins000.exe" -Wait -ArgumentList '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART'
            Wait-Until { -not (Test-Path $userKey) } 60 | Out-Null
        } finally {
            $env:APPDATA = $savedAppData
            $env:LOCALAPPDATA = $savedLocalData
            Remove-Item Env:EVERYWHERE_TEST_REGISTRY_ROOT -ErrorAction SilentlyContinue
        }
    }

    # The all-users install switches, against the test's own places (they need elevation, not the service).
    $switches = Join-Path $PSScriptRoot 'all_users_switches_test.ps1'
    if ($elevated -and -not (Test-Path $switches)) {
        Check $false 'the test of the all-users switches is there (tools\all_users_switches_test.ps1)'
    } elseif ($elevated) {
        & $switches -Stage $Stage | ForEach-Object {
            if ($_ -like 'FAIL:*') { $script:failures++ }
            if ($_ -notmatch '^\d+ failed$') { $_ }
        }
    }

    if (-not $elevated) {
        Write-Output '  (not elevated: the service, helper and administrator checks were not run)'
    } elseif (Get-Service EverywhereIndex -ErrorAction SilentlyContinue) {
        Write-Output '  (an EverywhereIndex service exists here: the service checks were not run, so it is left alone)'
    } else {
        # For all users, with the service.
        $script:installedForAll = $true
        $p = Start-Process -FilePath $setup -Wait -PassThru -ArgumentList '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART',
            '/ALLUSERS', '/INDEXINGMODE=service', "/LOG=`"$work\setup-service.log`""
        $pf = Join-Path $env:ProgramFiles 'Everywhere'
        $svc = Get-CimInstance Win32_Service -Filter "Name='EverywhereIndex'" -ErrorAction SilentlyContinue
        Check ($p.ExitCode -eq 0 -and $svc -and $svc.PathName -ieq "`"$pf\everywhered.exe`" --service" -and $svc.StartMode -eq 'Auto' -and
            $svc.StartName -eq 'LocalSystem') 'the installer installs the Everywhere Service, started with Windows'
        Check ([bool](Wait-Until { (Get-Service EverywhereIndex).Status -eq 'Running' } 30)) 'the service runs after it is installed'
        Stop-Service EverywhereIndex
        $stopped = (Get-Service EverywhereIndex).Status -eq 'Stopped'
        Start-Service EverywhereIndex
        Check ($stopped -and (Get-Service EverywhereIndex).Status -eq 'Running') 'the service stops and starts again'
        $pipe = 'everywhere-installer-service-' + [Guid]::NewGuid().ToString('N').Substring(0, 8)
        Start-Backend "$pf\everywhered.exe" @('--service-client', $pipe, $tree) | Out-Null
        $names = Find-Names "$pf\es.exe" $pipe 'installer-probe'
        Check ($names -contains 'installer-probe.txt') 'the service indexes for the program running as the user'
        Stop-Backends

        # The helper process and administrator mode, which need elevation (this process has it).
        $helper = 'everywhere-installer-helper-' + [Guid]::NewGuid().ToString('N').Substring(0, 8)
        $hp = Start-Process -FilePath "$pf\everywhered.exe" -ArgumentList '--index-as-admin', $helper -PassThru -WindowStyle Hidden -RedirectStandardError "$work\$helper.err"
        $pipe = 'everywhere-installer-hc-' + [Guid]::NewGuid().ToString('N').Substring(0, 8)
        Start-Backend "$pf\everywhered.exe" @('--helper-client', $pipe, $helper, "$($hp.Id)", $tree) | Out-Null
        $names = Find-Names "$pf\es.exe" $pipe 'installer-probe'
        if ($names -notcontains 'installer-probe.txt') { Show-BackendError $pipe; Show-BackendError $helper }
        Check ($names -contains 'installer-probe.txt') 'the indexing process runs as administrator for the program'
        Stop-Backends
        Stop-Process -Id $hp.Id -Force -ErrorAction SilentlyContinue
        $pipe = 'everywhere-installer-admin-' + [Guid]::NewGuid().ToString('N').Substring(0, 8)
        Start-Backend "$pf\everywhered.exe" @('--administrator', $pipe, $tree) | Out-Null
        $names = Find-Names "$pf\es.exe" $pipe 'installer-probe'
        Check ($names -contains 'installer-probe.txt') 'the program indexes when it runs as administrator'
        Stop-Backends

        # A window whose first scan the service has just begun (its settings and data in the test's own places).
        function Start-ServiceWindow {
            $env:APPDATA = Join-Path $work 'service-roaming'
            $env:LOCALAPPDATA = Join-Path $work ('service-local-' + [Guid]::NewGuid().ToString('N').Substring(0, 8))
            New-Item -ItemType Directory -Force $env:APPDATA, $env:LOCALAPPDATA | Out-Null
            try {
                $w = Start-Process -FilePath "$pf\everywhere.exe" -ArgumentList '--startup', '-instance', "installer-test-$PID" -PassThru
                $w.Handle | Out-Null
            } finally {
                $env:APPDATA = $savedAppData
                $env:LOCALAPPDATA = $savedLocalData
            }
            Wait-Window | Out-Null
            return $w
        }
        $installAgain = '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', '/ALLUSERS', '/INDEXINGMODE=service'
        $w = Start-ServiceWindow
        $before = (Get-CimInstance Win32_Service -Filter "Name='EverywhereIndex'").ProcessId
        $p = Start-Process -FilePath $setup -Wait -PassThru -ArgumentList ($installAgain + "/LOG=`"$work\setup-over.log`"")
        $svc = Get-CimInstance Win32_Service -Filter "Name='EverywhereIndex'"
        Check ($p.ExitCode -eq 0 -and $w.WaitForExit(1000) -and $svc.State -eq 'Running' -and $svc.ProcessId -ne $before) 'installing over a running window and service closes both and starts the new service'
        # A service that was removed while something held it: it runs on, marked for deletion.
        $w = Start-ServiceWindow
        sc.exe delete EverywhereIndex | Out-Null
        Remove-Item $machineKey, "$pf\unins000.*" -Recurse -Force
        $p = Start-Process -FilePath $setup -Wait -PassThru -ArgumentList ($installAgain + "/LOG=`"$work\setup-half.log`"")
        $svc = Get-CimInstance Win32_Service -Filter "Name='EverywhereIndex'"
        $log = Get-Content "$work\setup-half.log" -Raw -ErrorAction SilentlyContinue
        if ($log -match 'Failed to execute[^\r\n]*') { Note $Matches[0] }
        Check ($p.ExitCode -eq 0 -and $w.WaitForExit(1000) -and $svc.State -eq 'Running' -and (Test-Path $machineKey)) 'installing over a half removed service installs and starts it again'

        # Uninstalling removes the service.
        $w = Start-ServiceWindow
        $uninstaller = Join-Path $pf 'unins000.exe'
        Start-Process -FilePath $uninstaller -Wait -ArgumentList '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART'
        Check ([bool](Wait-Until { -not (Get-Service EverywhereIndex -ErrorAction SilentlyContinue) -and -not (Test-Path $machineKey) } 60)) 'the uninstaller removes the service'
        $empty = Wait-Until { -not (Test-Path $pf) } 10
        if (-not $empty) { Note "left: $((Get-ChildItem -Recurse -File $pf | Select-Object -First 5 -ExpandProperty Name) -join ', ')" }
        Check ($empty -and $w.WaitForExit(1000)) 'and closes the window, leaving nothing in the program folder'
        if (-not $w.HasExited) { Stop-Process -Id $w.Id -Force }

        # An administrator command that fails is reported and the installation finishes, as Everything's installer
        # reports "Failed to execute admin command": the test makes the service's start ask for one that does not exist.
        $env:EVERYWHERE_TEST_FAIL_ADMIN_COMMAND = '1'
        try {
            $p = Start-Process -FilePath $setup -Wait -PassThru -ArgumentList '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART',
                '/ALLUSERS', '/INDEXINGMODE=service', "/LOG=`"$work\setup-admin-fail.log`""
        } finally {
            Remove-Item Env:EVERYWHERE_TEST_FAIL_ADMIN_COMMAND -ErrorAction SilentlyContinue
        }
        $logText = Get-Content "$work\setup-admin-fail.log" -Raw -ErrorAction SilentlyContinue
        if ($logText -notmatch 'Failed to execute admin command') { Note "setup-admin-fail.log: $(($logText -split "`n" | Select-Object -Last 5) -join ' | ')" }
        Check ($p.ExitCode -eq 0 -and $logText -match 'Failed to execute admin command: sc\.exe start EverywhereInstallerTestNoSuchService \(error 1060\)' -and
            (Test-Path (Join-Path $pf 'everywhere.exe'))) 'the installer reports an administrator command that fails ("Failed to execute admin command / Unable to run admin command") and finishes'
        Start-Process -FilePath $uninstaller -Wait -ArgumentList '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART'
        Check ([bool](Wait-Until { -not (Get-Service EverywhereIndex -ErrorAction SilentlyContinue) -and -not (Test-Path $machineKey) } 60)) 'and its uninstaller removes the service it registered'

        # From a copy that was not installed, as Options does: install the service, then remove it before the files go.
        $script:serviceFromCopy = $true
        $p = Start-Process -FilePath "$portable\everywhered.exe" -ArgumentList '--install-service' -Wait -PassThru -WindowStyle Hidden
        $svc = Get-CimInstance Win32_Service -Filter "Name='EverywhereIndex'" -ErrorAction SilentlyContinue
        $copy = Join-Path $env:ProgramData 'Everywhere\everywhered.exe'
        Check ($p.ExitCode -eq 0 -and $svc -and $svc.State -eq 'Running' -and $svc.PathName -ieq "`"$copy`" --service") 'a copy that was not installed installs and starts the service'
        # Everything's portable program cannot be replaced while its service runs; this service runs its own copy, so
        # the portable one can be updated in place.
        $replaced = $true
        try {
            Copy-Item "$portable\everywhered.exe" "$portable\everywhered.exe.new" -ErrorAction Stop
            Move-Item -Force "$portable\everywhered.exe.new" "$portable\everywhered.exe" -ErrorAction Stop
        } catch { $replaced = $false }
        Check ($replaced -and (Get-Service EverywhereIndex).Status -eq 'Running') 'the portable program can be replaced while the service runs (the service runs its own copy)'

        # The window program's service switches, as Everything's: each does it and exits 0.
        $window = "$portable\everywhere.exe"
        $p = Start-Process -FilePath $window -ArgumentList '-stop-service' -Wait -PassThru -WindowStyle Hidden
        Check ($p.ExitCode -eq 0 -and (Get-Service EverywhereIndex).Status -eq 'Stopped') '-stop-service stops the service'
        $p = Start-Process -FilePath $window -ArgumentList '-start-service' -Wait -PassThru -WindowStyle Hidden
        Check ($p.ExitCode -eq 0 -and (Get-Service EverywhereIndex).Status -eq 'Running') '-start-service starts the service'
        $p = Start-Process -FilePath $window -ArgumentList '-uninstall-service' -Wait -PassThru -WindowStyle Hidden
        Check ($p.ExitCode -eq 0 -and [bool](Wait-Until { -not (Get-Service EverywhereIndex -ErrorAction SilentlyContinue) } 30)) '-uninstall-service removes the service'
        $p = Start-Process -FilePath $window -ArgumentList '-start-service' -Wait -PassThru -WindowStyle Hidden
        Check ($p.ExitCode -ne 0) '-start-service fails when there is no service'
        $p = Start-Process -FilePath $window -ArgumentList '-install-service' -Wait -PassThru -WindowStyle Hidden
        $svc = Get-CimInstance Win32_Service -Filter "Name='EverywhereIndex'" -ErrorAction SilentlyContinue
        Check ($p.ExitCode -eq 0 -and $svc -and $svc.State -eq 'Running' -and $svc.PathName -ieq "`"$copy`" --service") '-install-service installs and starts the service'

        # -index-as-admin and -admin choose for one run: the window starts the indexing process of that mode.
        function Get-BackendFor([string]$switch, [string]$flag) {
            $w = Start-Process -FilePath $window -ArgumentList $switch -PassThru
            $found = Wait-Until { Get-CimInstance Win32_Process -Filter "Name='everywhered.exe'" | Where-Object { $_.CommandLine -like "*$flag*" -and $_.ExecutablePath -like "$portable*" } } 30
            Stop-Process -Id $w.Id -Force -ErrorAction SilentlyContinue
            Get-CimInstance Win32_Process -Filter "Name='everywhered.exe'" | Where-Object { $_.ExecutablePath -like "$portable*" } | ForEach-Object { Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }
            return [bool]$found
        }
        Check (Get-BackendFor '-index-as-admin' '--helper-client') '-index-as-admin indexes in a process running as administrator this time'
        Check (Get-BackendFor '-admin' '--administrator') '-admin runs as administrator this time'
        Check (-not (Test-Path "$portable\indexing-mode")) 'and neither changes the saved indexing mode'
        $p = Start-Process -FilePath "$portable\everywhered.exe" -ArgumentList '--uninstall-service' -Wait -PassThru -WindowStyle Hidden
        Check ($p.ExitCode -eq 0 -and [bool](Wait-Until { -not (Get-Service EverywhereIndex -ErrorAction SilentlyContinue) -and -not (Test-Path $copy) } 30)) 'the service is removed from a copy that was not installed, with its program'
    }
} finally {
    Stop-Backends
    # Whatever this run installed goes, even when a step above failed: the uninstallers first, then anything of
    # theirs that is left and points into this run's folder (and nothing else).
    foreach ($userUninstaller in "$work\app\unins000.exe", "$work\app tray\unins000.exe") {
        if ((Test-Path $userKey) -and (Test-Path $userUninstaller)) {
            Start-Process -FilePath $userUninstaller -Wait -ArgumentList '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART'
            Wait-Until { -not (Test-Path $userKey) } 60 | Out-Null
        }
    }
    if ((Test-Path $userKey) -and ((Get-ItemProperty $userKey).InstallLocation -like "$work*")) { Remove-Item $userKey }
    foreach ($link in "$userPrograms\Everywhere.lnk", "$userDesktop\Everywhere.lnk") {
        if ((Get-LinkTarget $link) -like "$work*") { Remove-Item $link }
    }
    $machineUninstaller = Join-Path $env:ProgramFiles 'Everywhere\unins000.exe'
    if ($elevated -and $script:installedForAll -and (Test-Path $machineUninstaller)) {
        Start-Process -FilePath $machineUninstaller -Wait -ArgumentList '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART'
    }
    if ($elevated -and $script:serviceFromCopy -and (Get-Service EverywhereIndex -ErrorAction SilentlyContinue)) {
        Start-Process -FilePath (Join-Path $work 'portable\everywhered.exe') -Wait -ArgumentList '--uninstall-service' -WindowStyle Hidden
    }
    Start-Sleep -Milliseconds 500
    Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue
}
Write-Output "$failures failed"
exit $failures
