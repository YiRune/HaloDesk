#Requires -Version 7.2
# Only the local test-version workflow uses this. The installer helper can
# escalate to TerminateProcess, which is not an acceptable update strategy.
if (-not ('HaloDesk.TestUpdate.Tray' -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.ComponentModel;
using System.Diagnostics;
using System.Runtime.InteropServices;
namespace HaloDesk.TestUpdate {
    public static class Tray {
        [DllImport("user32.dll", CharSet=CharSet.Unicode)]
        private static extern IntPtr FindWindowExW(IntPtr parent, IntPtr after, string name, string title);
        [DllImport("user32.dll")]
        private static extern uint GetWindowThreadProcessId(IntPtr window, out uint owner);
        [DllImport("user32.dll", SetLastError=true)]
        private static extern bool PostThreadMessageW(uint thread, uint message, UIntPtr wp, IntPtr lp);

        // Use the same UI thread as installer_shutdown.cpp. Other copies of
        // HaloDesk can own the same class. Never post by class name alone.
        public static uint ThreadFor(int pid) {
            IntPtr window = IntPtr.Zero;
            uint thread = 0;
            while ((window = FindWindowExW(IntPtr.Zero, window, "LumeNativeApplicationTray", null)) != IntPtr.Zero) {
                uint owner;
                uint current = GetWindowThreadProcessId(window, out owner);
                if (current == 0 || owner != pid) continue;
                if (thread != 0 && thread != current) throw new InvalidOperationException("Ambiguous HaloDesk tray threads");
                thread = current;
            }
            return thread;
        }
        public static void RequestExit(Process original, uint thread) {
            // Once cleanup starts, the tray can already be destroyed. Just wait.
            uint current = ThreadFor(original.Id);
            if (current == 0 || original.HasExited) return;
            if (current != thread) throw new InvalidOperationException("HaloDesk tray thread changed");
            if (!PostThreadMessageW(thread, 0x0012 /* WM_QUIT */, UIntPtr.Zero, IntPtr.Zero)) {
                int error = Marshal.GetLastWin32Error();
                if (!original.HasExited && ThreadFor(original.Id) == thread) throw new Win32Exception(error);
            }
        }
    }
}
'@
}

function Get-TestRuntimeOwners([string]$Directory) {
    $paths = @('HaloDesk.exe','HaloDeskIconHost.exe','taskbar-runtime\x64\LumeTaskbarCore.exe',
               'taskbar-runtime\arm64\LumeTaskbarCore.exe') | ForEach-Object { Join-Path $Directory $_ }
    foreach ($p in Get-Process -Name HaloDesk,HaloDeskIconHost,LumeTaskbarCore -ErrorAction SilentlyContinue) {
        $image = $p.Path
        if ($p.HasExited) { continue }
        if (!$image) { throw "Cannot verify runtime image for PID=$($p.Id)" }
        if ($image -in $paths) { $p }
    }
}

function Stop-TestRuntimeGracefully([string]$Directory, [switch]$CheckOnly, [int]$TimeoutMs=15000) {
    $image = Join-Path $Directory 'HaloDesk.exe'
    $owners = @(Get-TestRuntimeOwners $Directory)
    $shells = @($owners | Where-Object Path -eq $image)
    if ($shells.Count -gt 1) { throw "Multiple installed shells under $Directory. No shutdown requested." }
    if ($shells.Count) {
        $original = $shells[0]
        # Retain the original process handle through all polls. Never retarget a new PID.
        $null = $original.SafeHandle
        if ($original.SessionId -ne [Diagnostics.Process]::GetCurrentProcess().SessionId -or $original.Path -ne $image) {
            throw "Wrong session or image for HaloDesk PID=$($original.Id)"
        }
        $thread = [HaloDesk.TestUpdate.Tray]::ThreadFor($original.Id)
        if (!$thread) { throw "No verified tray thread for HaloDesk PID=$($original.Id). Exit HaloDesk via its tray menu, then retry." }
        Write-Output "Verified HaloDesk PID=$($original.Id) trayThread=$thread components=$($owners.Count)"
        if ($CheckOnly) { return }
        $timer = [Diagnostics.Stopwatch]::StartNew()
        # WebView can consume the first quit before the native message loop resumes.
        while (!$original.HasExited -and $timer.ElapsedMilliseconds -lt $TimeoutMs) {
            [HaloDesk.TestUpdate.Tray]::RequestExit($original, $thread)
            if ($original.WaitForExit(250)) { break }
        }
        if (!$original.HasExited) { throw "Normal exit timed out for HaloDesk PID=$($original.Id). No forced exit." }
        if ($original.ExitCode -ne 0) { throw "HaloDesk PID=$($original.Id) exited with code $($original.ExitCode). Check shutdown diagnostics." }
        Write-Output "HaloDesk PID=$($original.Id) exited normally"
    }
    if ($CheckOnly) { return }
    $timer = [Diagnostics.Stopwatch]::StartNew()
    do {
        $remaining = @(Get-TestRuntimeOwners $Directory)
        if (!$remaining.Count) { return }
        if ($image -in $remaining.Path) { throw "HaloDesk restarted under $Directory. Aborting replacement." }
        Start-Sleep -Milliseconds 100
    } while ($timer.ElapsedMilliseconds -lt $TimeoutMs)
    throw "Runtime components still active under $Directory (PID=$($remaining.Id -join ',')). No forced exit."
}
