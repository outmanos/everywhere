# Times the same searches against any program that answers Everything's window-message IPC: Everything itself and
# Everywhere's compatible window (Options > "Let programs made for Everything use Everywhere"). One client and one
# message layout for both, so the numbers compare like with like: each time runs from sending the query to receiving
# the whole reply, and so includes the search, the reply's packing and the trip between the processes.
#
#   powershell -ExecutionPolicy Bypass -File tools/bench/ipc-bench.ps1 `
#       -Target 'Everything=EVERYTHING_TASKBAR_NOTIFICATION_(1.5a)','Everywhere=EVERYTHING_TASKBAR_NOTIFICATION' -Runs 21
#
# Both programs must be running and finished indexing, as the same user and not elevated. Two requests per query: the
# count alone (no rows asked for) and the first page of 100 rows with name, path, size and date modified, sorted by name.
param(
    [string[]]$Target = @('Everything=EVERYTHING_TASKBAR_NOTIFICATION', 'Everywhere=EVERYTHING_TASKBAR_NOTIFICATION'),
    [int]$Runs = 21,
    [int]$Warmup = 3,
    [string]$Csv = '',
    # For a program that has just been started: wait for its window, then for its count of everything to reach this many and
    # hold still, and print how long that took from the start of this script. 0 skips the wait.
    [int]$WaitForTotal = 0,
    [int]$WaitTimeoutSec = 600
)

# A list given to `powershell -File` arrives as one comma-joined string.
$Target = @($Target | ForEach-Object { $_ -split ',' } | Where-Object { $_ })

$queries = [ordered]@{
    'one letter'             = 'e'
    'short word'             = 'abc'
    'common word'            = 'windows'
    'rare word'              = 'xylophone'
    'no match'               = 'zzqqxxjj'
    'two words'              = 'program files'
    'extension'              = 'ext:dll'
    'extension list'         = 'ext:jpg;png;gif'
    'wildcard'               = '*.txt'
    'regex'                  = 'regex:^lib.*\.dll$'
    'size'                   = 'size:>10mb'
    'date'                   = 'dm:2026 ext:log'
    'folders only'           = 'folder: node_modules'
    'path and extension'     = 'path:system32 ext:exe'
    'case and whole word'    = 'case:whole:Windows'
}

$id = 'Bench' + [Guid]::NewGuid().ToString('N')
Add-Type -TypeDefinition @"
using System;
using System.Diagnostics;
using System.Runtime.InteropServices;
public static class $id {
    delegate IntPtr WndProcT(IntPtr h, uint m, IntPtr w, IntPtr l);
    [StructLayout(LayoutKind.Sequential, CharSet=CharSet.Unicode)] struct WNDCLASS {
        public uint style; public WndProcT proc; public int cb; public int wb; public IntPtr inst; public IntPtr icon; public IntPtr cur; public IntPtr bg; public string menu; public string cls; }
    [StructLayout(LayoutKind.Sequential)] struct CDS { public IntPtr dwData; public int cbData; public IntPtr lpData; }
    [StructLayout(LayoutKind.Sequential)] struct MSG { public IntPtr h; public uint m; public IntPtr w; public IntPtr l; public uint t; public int x; public int y; }
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern ushort RegisterClassW(ref WNDCLASS c);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern IntPtr CreateWindowExW(uint ex, string cls, string name, uint style, int x, int y, int w, int h, IntPtr parent, IntPtr menu, IntPtr inst, IntPtr p);
    [DllImport("user32.dll")] static extern IntPtr DefWindowProcW(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern IntPtr FindWindowW(string cls, string t);
    [DllImport("user32.dll")] static extern IntPtr SendMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32.dll")] static extern bool PeekMessageW(out MSG m, IntPtr h, uint a, uint b, uint remove);
    [DllImport("user32.dll")] static extern bool TranslateMessage(ref MSG m);
    [DllImport("user32.dll")] static extern IntPtr DispatchMessageW(ref MSG m);
    [DllImport("kernel32.dll")] static extern IntPtr GetModuleHandleW(string n);
    static WndProcT keep; static bool Got; static uint Total; static int Bytes; static IntPtr Me;
    static IntPtr Proc(IntPtr h, uint m, IntPtr w, IntPtr l) {
        if (m == 0x4A) {
            var c = (CDS)Marshal.PtrToStructure(l, typeof(CDS));
            Bytes = c.cbData;
            Total = c.cbData >= 4 ? (uint)Marshal.ReadInt32(c.lpData, 0) : 0;
            Got = true;
            return (IntPtr)1;
        }
        return DefWindowProcW(h, m, w, l);
    }
    public static void Init() {
        keep = Proc; var wc = new WNDCLASS(); wc.proc = keep; wc.inst = GetModuleHandleW(null); wc.cls = "B" + Guid.NewGuid().ToString("N");
        RegisterClassW(ref wc);
        Me = CreateWindowExW(0, wc.cls, "", 0, 0, 0, 0, 0, IntPtr.Zero, IntPtr.Zero, wc.inst, IntPtr.Zero);
    }
    public static bool Exists(string cls) { return FindWindowW(cls, null) != IntPtr.Zero; }
    // One query (version 2, Unicode). Returns milliseconds, or -1 when there was no reply in 30 s. total and bytes come back by ref.
    public static double Once(string cls, string search, uint max, uint request, out uint total, out int bytes) {
        total = 0; bytes = 0;
        var srv = FindWindowW(cls, null); if (srv == IntPtr.Zero) return -2;
        byte[] s = System.Text.Encoding.Unicode.GetBytes(search + "\0");
        byte[] buf = new byte[28 + s.Length];
        BitConverter.GetBytes((uint)Me.ToInt64()).CopyTo(buf, 0); BitConverter.GetBytes(0x1234u).CopyTo(buf, 4);
        BitConverter.GetBytes(0u).CopyTo(buf, 8); BitConverter.GetBytes(0u).CopyTo(buf, 12); BitConverter.GetBytes(max).CopyTo(buf, 16);
        BitConverter.GetBytes(request).CopyTo(buf, 20); BitConverter.GetBytes(1u).CopyTo(buf, 24);
        s.CopyTo(buf, 28);
        var pin = GCHandle.Alloc(buf, GCHandleType.Pinned);
        var cds = new CDS(); cds.dwData = (IntPtr)18; cds.cbData = buf.Length; cds.lpData = pin.AddrOfPinnedObject();
        var pc = Marshal.AllocHGlobal(Marshal.SizeOf(typeof(CDS))); Marshal.StructureToPtr(cds, pc, false);
        Got = false;
        var sw = Stopwatch.StartNew();
        SendMessageW(srv, 0x4A, Me, pc);
        MSG msg;
        while (!Got && sw.ElapsedMilliseconds < 30000) {
            while (PeekMessageW(out msg, IntPtr.Zero, 0, 0, 1)) { TranslateMessage(ref msg); DispatchMessageW(ref msg); }
        }
        sw.Stop();
        pin.Free(); Marshal.FreeHGlobal(pc);
        if (!Got) return -1;
        total = Total; bytes = Bytes;
        return sw.Elapsed.TotalMilliseconds;
    }
}
"@
Invoke-Expression "[$id]::Init()"

$targets = foreach ($t in $Target) { $name, $class = $t -split '=', 2; [pscustomobject]@{ Name = $name; Class = $class } }
$started = [Diagnostics.Stopwatch]::StartNew()
foreach ($t in $targets) {
    while (-not (Invoke-Expression "[$id]::Exists(`$t.Class)")) {
        if ($WaitForTotal -le 0 -or $started.Elapsed.TotalSeconds -gt $WaitTimeoutSec) { throw "No window of class $($t.Class) for $($t.Name): is it running?" }
        Start-Sleep -Milliseconds 100
    }
}
if ($WaitForTotal -gt 0) {
    foreach ($t in $targets) {
        $last = -1; $steady = 0
        while ($steady -lt 3) {
            $total = [uint32]0; $bytes = 0
            $ms = Invoke-Expression "[$id]::Once(`$t.Class, '', 0, 1, [ref]`$total, [ref]`$bytes)"
            if ($ms -ge 0 -and $total -ge $WaitForTotal -and $total -eq $last) { $steady++ } else { $steady = 0 }
            $last = $total
            if ($started.Elapsed.TotalSeconds -gt $WaitTimeoutSec) { throw "$($t.Name) reached only $last entries in $WaitTimeoutSec s" }
            Start-Sleep -Milliseconds 500
        }
        '{0}: {1} entries ready {2:n1} s after this script started (the last 1.5 s of that was waiting to see the count hold)' -f $t.Name, $last, ($started.Elapsed.TotalSeconds - 1.5)
    }
}

function Measure-Query($t, $query, $max, $request) {
    $times = New-Object System.Collections.Generic.List[double]
    $total = [uint32]0; $bytes = 0
    for ($i = 0; $i -lt ($Warmup + $Runs); $i++) {
        $ms = Invoke-Expression "[$id]::Once(`$t.Class, `$query, `$max, `$request, [ref]`$total, [ref]`$bytes)"
        if ($ms -lt 0) { return [pscustomobject]@{ Total = -1; Median = [double]::NaN; P95 = [double]::NaN; Min = [double]::NaN; Bytes = 0 } }
        if ($i -ge $Warmup) { $times.Add($ms) }
    }
    $sorted = $times | Sort-Object
    [pscustomobject]@{
        Total  = $total
        Median = $sorted[[int][Math]::Floor(($sorted.Count - 1) * 0.5)]
        P95    = $sorted[[int][Math]::Floor(($sorted.Count - 1) * 0.95)]
        Min    = $sorted[0]
        Bytes  = $bytes
    }
}

$rows = New-Object System.Collections.Generic.List[object]
# request flags: name 0x1, path 0x2, size 0x10, date modified 0x40
foreach ($mode in @(@{ Name = 'count only'; Max = 0; Request = 0x1 }, @{ Name = 'first 100 rows'; Max = 100; Request = 0x53 })) {
    foreach ($q in $queries.GetEnumerator()) {
        foreach ($t in $targets) {
            $r = Measure-Query $t $q.Value $mode.Max $mode.Request
            $rows.Add([pscustomobject]@{ Mode = $mode.Name; Query = $q.Key; Search = $q.Value; Target = $t.Name; Results = $r.Total; MedianMs = [Math]::Round($r.Median, 2); P95Ms = [Math]::Round($r.P95, 2); MinMs = [Math]::Round($r.Min, 2); ReplyBytes = $r.Bytes })
        }
    }
}

# One line per query with the targets side by side.
foreach ($mode in $rows | Select-Object -ExpandProperty Mode -Unique) {
    "`n== $mode (median ms over $Runs runs; results in brackets) =="
    foreach ($q in $queries.Keys) {
        $line = '{0,-22}' -f $q
        foreach ($t in $targets) {
            $r = $rows | Where-Object { $_.Mode -eq $mode -and $_.Query -eq $q -and $_.Target -eq $t.Name }
            $line += '  {0}: {1,8} ms [{2}]' -f $t.Name, $r.MedianMs, $r.Results
        }
        $line
    }
}
if ($Csv) { $rows | Export-Csv -NoTypeInformation -Encoding utf8 $Csv; "`nWrote $Csv" }
