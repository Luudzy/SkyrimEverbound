<#
Starts staged Everbound clients through a portable MO2 profile and observes startup.
Profile redirection must already have been checked with a neutral process.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Mo2Root,
    [Parameter(Mandatory)][string]$QaRoot,
    [Parameter(Mandatory)][string]$Profile,
    [Parameter(Mandatory)][string]$VerifiedBackup,
    [ValidatePattern('^bin(?:-[A-Za-z0-9]+)*$')][string]$BinDirectory = 'bin',
    [switch]$EquipmentPilot,
    [int]$ExpectedLauncherExitCode,
    [ValidateRange(1,2)][int]$ClientCount = 1,
    [ValidateRange(1024,65534)][int]$CefDebugPortBase,
    [ValidateRange(5,3600)][int]$ObserveSeconds = 35
)

$ErrorActionPreference = 'Stop'
$portable = (Resolve-Path -LiteralPath $Mo2Root).Path
$qa = (Resolve-Path -LiteralPath $QaRoot).Path
$bin = Join-Path $qa $BinDirectory
$launcher = Join-Path $bin 'SkyrimTogether.exe'
$game = Join-Path $qa 'game'
$skyrim = Join-Path $game 'SkyrimSE.exe'
$profileDir = Join-Path (Join-Path $portable 'profiles') $Profile
$mo2 = Join-Path $portable 'ModOrganizer.exe'
$docs = Join-Path ([Environment]::GetFolderPath('MyDocuments')) 'My Games\Skyrim Special Edition'
$python = Join-Path $PSScriptRoot '..\.venv\Scripts\python.exe'
$guard = Join-Path $PSScriptRoot '..\scripts\saves_guard.py'

foreach ($file in @($launcher, $skyrim, $mo2, (Join-Path $portable 'portable.txt'),
                    (Join-Path $profileDir 'settings.ini'))) {
    if (-not (Test-Path -LiteralPath $file -PathType Leaf)) { throw "Missing QA file: $file" }
}
foreach ($directory in @($qa, $game, (Join-Path $game 'Data'), $bin)) {
    if ((Get-Item -LiteralPath $directory).Attributes -band [IO.FileAttributes]::ReparsePoint) {
        throw "QA directories must be local copies: $directory"
    }
}
$settings = Get-Content -LiteralPath (Join-Path $profileDir 'settings.ini') -Raw
if ($settings -notmatch '(?m)^LocalSaves=true\s*$' -or $settings -notmatch '(?m)^LocalSettings=true\s*$') {
    throw 'The selected profile must enable local saves and local INIs.'
}
if (Get-Process SkyrimTogether,SkyrimSE,ModOrganizer -ErrorAction SilentlyContinue) {
    throw 'Close other Skyrim and MO2 processes before starting this observed run.'
}

function Verify-Backup {
    & $python $guard --game-documents $docs verify --backup $VerifiedBackup
    if ($LASTEXITCODE -ne 0) { throw "Personal Skyrim files differ from the verified backup." }
}

function Get-QaClient {
    Get-Process SkyrimTogether -ErrorAction SilentlyContinue |
        Where-Object { $_.Path -eq $launcher }
}

$overlayHelper = Join-Path $bin 'TPProcess.exe'
function Get-QaOverlayHelper {
    Get-Process TPProcess -ErrorAction SilentlyContinue |
        Where-Object { $_.Path -eq $overlayHelper }
}

if (Get-QaOverlayHelper) {
    throw "A process is already using the selected QA overlay executable: $overlayHelper"
}

if (-not ('EverboundQaWindow' -as [type])) {
    Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
public static class EverboundQaWindow {
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    private static extern int GetWindowText(IntPtr window, System.Text.StringBuilder text, int capacity);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    private static extern int GetClassName(IntPtr window, System.Text.StringBuilder name, int capacity);
    private delegate bool WindowCallback(IntPtr window, IntPtr state);
    [DllImport("user32.dll")]
    private static extern bool EnumWindows(WindowCallback callback, IntPtr state);
    [DllImport("user32.dll")]
    private static extern bool IsWindowVisible(IntPtr window);
    [DllImport("user32.dll")]
    private static extern uint GetWindowThreadProcessId(IntPtr window, out int processId);
    [DllImport("user32.dll")]
    private static extern bool PostMessage(IntPtr window, uint message, IntPtr wParam, IntPtr lParam);

    [DllImport("user32.dll")]
    public static extern IntPtr GetForegroundWindow();

    public static string[] DescribeProcessWindows(int owner) {
        var result = new System.Collections.Generic.List<string>();
        EnumWindows((window, state) => {
            int processId;
            GetWindowThreadProcessId(window, out processId);
            if (processId != owner || !IsWindowVisible(window)) return true;
            var cls = new System.Text.StringBuilder(64);
            var txt = new System.Text.StringBuilder(256);
            GetClassName(window, cls, cls.Capacity);
            GetWindowText(window, txt, txt.Capacity);
            result.Add(cls.ToString() + ":" + txt.ToString());
            return true;
        }, IntPtr.Zero);
        return result.ToArray();
    }

    public static IntPtr Find(int owner) {
        IntPtr found = IntPtr.Zero;
        EnumWindows((window, state) => {
            int processId;
            GetWindowThreadProcessId(window, out processId);
            if (processId != owner || !IsWindowVisible(window)) return true;
            var name = new System.Text.StringBuilder(64);
            GetClassName(window, name, name.Capacity);
            if (name.ToString() != "Skyrim Together") return true;
            found = window;
            return false;
        }, IntPtr.Zero);
        return found;
    }

    public static bool Close(int owner) {
        IntPtr window = Find(owner);
        const uint closeMessage = 0x0010;
        return window != IntPtr.Zero && PostMessage(window, closeMessage, IntPtr.Zero, IntPtr.Zero);
    }
}
"@
}

$registryPath = 'Software\TiltedPhoques\TiltedEvolution\Skyrim Special Edition'
$expected = @{ TitlePath = $game; TitleExe = $skyrim }
$before = @{}
$key = [Microsoft.Win32.Registry]::CurrentUser.OpenSubKey($registryPath)
if ($null -ne $key) {
    try {
        foreach ($name in $expected.Keys) {
            if ($key.GetValueNames() -contains $name) {
                $before[$name] = @($key.GetValue($name), $key.GetValueKind($name))
            }
        }
    }
    finally { $key.Dispose() }
}

Verify-Backup
$start = [Diagnostics.ProcessStartInfo]::new($mo2)
$start.WorkingDirectory = $portable
$start.UseShellExecute = $false
$start.CreateNoWindow = $true
$start.Environment['TP_CLIENT_LOG_LEVEL'] = 'debug'
if ($EquipmentPilot) {
    $start.Environment['TP_ENGINEBRIDGE_EQUIPMENT'] = '1'
} else {
    [void]$start.Environment.Remove('TP_ENGINEBRIDGE_EQUIPMENT')
}
$gameArguments = '--exePath "' + $skyrim + '"'
foreach ($arg in @('--profile', $Profile, 'run', '--cwd', $bin, '--arguments', $gameArguments, $launcher)) {
    $start.ArgumentList.Add($arg)
}
$argumentsIndex = $start.ArgumentList.IndexOf($gameArguments)
function Set-ClientDebugPort([int]$offset) {
    if ($CefDebugPortBase) {
        $port = $CefDebugPortBase + $offset
        $start.ArgumentList[$argumentsIndex] = $gameArguments + " --remote-debugging-address=127.0.0.1 --remote-debugging-port=$port"
    }
}
Set-ClientDebugPort 0
$started = Get-Date
$seen = [Collections.Generic.Dictionary[int,Diagnostics.Process]]::new()
$windows = [Collections.Generic.HashSet[int]]::new()
$parents = [Collections.Generic.List[Diagnostics.Process]]::new()
$simultaneousWindows = 0
$exitCodes = [Collections.Generic.List[int]]::new()
try {
    $parents.Add([Diagnostics.Process]::Start($start))
    Write-Output "QA organizer pid=$($parents[0].Id)"
    $until = $started.AddSeconds($ObserveSeconds)
    while ((Get-Date) -lt $until) {
        $clients = @(Get-QaClient)
        $visible = @(foreach ($client in $clients) {
            $window = [EverboundQaWindow]::Find($client.Id)
            if ($window -eq [IntPtr]::Zero) { continue }
            if ($windows.Add($client.Id)) {
                $foreground = $window -eq [EverboundQaWindow]::GetForegroundWindow()
                $startupMs = [int]((Get-Date) - $started).TotalMilliseconds
                Write-Information "qa_window_ready pid=$($client.Id) hwnd=$($window.ToInt64()) foreground=$foreground elapsed_ms=$startupMs" -InformationAction Continue
            }
            $client
        })
        foreach ($client in $clients) {
            if ($seen.ContainsKey($client.Id)) { continue }
            try {
                # Retain a handle while the launcher is alive so its status survives process exit.
                [void]$client.Handle
                $seen.Add($client.Id, $client)
            }
            catch [InvalidOperationException] {
                Write-Output "launcher_handle_unavailable pid=$($client.Id)"
            }
        }
        $simultaneousWindows = [Math]::Max($simultaneousWindows, $visible.Count)
        if ($visible.Count -gt 0 -and $parents.Count -lt $ClientCount) {
            # Forward another launch through the current organizer, sharing the same disposable profile.
            Set-ClientDebugPort $parents.Count
            $parents.Add([Diagnostics.Process]::Start($start))
            Write-Output "QA additional launch pid=$($parents[-1].Id)"
        }
        if ($clients.Count -eq 0 -and $parents[0].HasExited) { break }
        Start-Sleep -Milliseconds 250
    }
    Write-Output "clients_observed=$($seen.Count) game_windows_observed=$($windows.Count) simultaneous_windows=$simultaneousWindows"
    if ($seen.Count -lt $ClientCount) {
        foreach ($parent in $parents) {
            if ($parent.HasExited) {
                Write-Output "organizer_diag pid=$($parent.Id) exited=true code=$($parent.ExitCode)"
            } else {
                $moWins = [EverboundQaWindow]::DescribeProcessWindows($parent.Id)
                Write-Output "organizer_diag pid=$($parent.Id) exited=false visible_windows=$($moWins -join ' | ')"
            }
        }
        $moLog = Join-Path $portable 'logs\mo_interface.log'
        if (Test-Path -LiteralPath $moLog -PathType Leaf) {
            Write-Output '--- mo_interface.log (tail) ---'
            Get-Content -LiteralPath $moLog -Tail 20
        }
        $usvfsLog = Get-ChildItem -LiteralPath (Join-Path $portable 'logs') -Filter 'usvfs-*.log' -ErrorAction SilentlyContinue |
            Sort-Object LastWriteTime -Descending | Select-Object -First 1
        if ($usvfsLog) {
            Write-Output "--- $($usvfsLog.Name) (tail) ---"
            Get-Content -LiteralPath $usvfsLog.FullName -Tail 15
        }
    }
}
finally {
    foreach ($client in @(Get-QaClient)) {
        if ([EverboundQaWindow]::Close($client.Id) -and $client.WaitForExit(8000)) { continue }
        if (-not $client.HasExited) { Write-Output "forced_stop pid=$($client.Id)"; Stop-Process -Id $client.Id }
    }
    foreach ($parent in $parents) {
        if (-not $parent.HasExited -and -not $parent.WaitForExit(5000)) {
            Stop-Process -Id $parent.Id
        }
    }
    foreach ($helper in @(Get-QaOverlayHelper)) {
        try {
            if ($helper.StartTime -ge $started -and !$helper.WaitForExit(2000)) {
                Write-Output "overlay_helper_forced_stop pid=$($helper.Id)"
                $helper.Kill()
                [void]$helper.WaitForExit(2000)
            }
        }
        catch [InvalidOperationException] {
            Write-Output "overlay_helper_already_exited"
        }
        catch [ComponentModel.Win32Exception] {
            Write-Warning "Could not stop the staged overlay helper: $_"
        }
        finally { $helper.Dispose() }
    }
    foreach ($entry in $seen.GetEnumerator()) {
        $client = $entry.Value
        try {
            if ($client.HasExited) {
                $exitCodes.Add($client.ExitCode)
                Write-Output "launcher_exit pid=$($entry.Key) code=$($client.ExitCode)"
            }
        }
        finally { $client.Dispose() }
    }
    $key = [Microsoft.Win32.Registry]::CurrentUser.OpenSubKey($registryPath, $true)
    if ($null -ne $key) {
        try {
            foreach ($name in $expected.Keys) {
                if ($key.GetValue($name) -ne $expected[$name]) { continue }
                if ($before.ContainsKey($name)) {
                    $key.SetValue($name, $before[$name][0], $before[$name][1])
                } else {
                    $key.DeleteValue($name, $false)
                }
            }
        }
        finally { $key.Dispose() }
    }
    Verify-Backup
}

$artifacts = Get-ChildItem -LiteralPath $bin,$game -Recurse -File -ErrorAction SilentlyContinue |
    Where-Object { $_.LastWriteTime -ge $started -and $_.Extension -in '.log','.dmp' }
$artifacts | Select-Object Name,Length
if (Get-QaOverlayHelper) { throw "The staged QA overlay helper is still running." }
if ($PSBoundParameters.ContainsKey('ExpectedLauncherExitCode')) {
    if ($windows.Count -ne 0 -or $exitCodes.Count -ne 1 -or $exitCodes[0] -ne $ExpectedLauncherExitCode) { exit 1 }
    exit 0
}
if ($simultaneousWindows -lt $ClientCount -or $exitCodes.Count -ne $ClientCount) { exit 1 }
if ($exitCodes | Where-Object { $_ -ne 0 }) { exit 1 }
