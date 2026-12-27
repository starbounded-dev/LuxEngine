# Scripted Tracy capture of the Release editor, so every before/after run is the same.
# Developer tool; needs tracy-capture / tracy-csvexport matching the vendored Tracy client.
#
#   .\tools\profiling\run_capture.ps1 -Mode warmup -Label x
#   .\tools\profiling\run_capture.ps1 -Mode play   -Label base -Run 1
#   .\tools\profiling\run_capture.ps1 -Mode edit   -Label base -Run 1 [-PathTrace] [-WarmupSeconds 60]
#   .\tools\profiling\run_capture.ps1 -Mode load   -Label base -Run 1
#   .\tools\profiling\run_capture.ps1 -Mode cpu    -Label base -Run 1 [-TargetFps 60]
#
# cpu: no profiler attached; per-thread CPU time in Play over the window, written to a CSV.
#
# The project is a copy of LuxSampleProject (default scene: Benchmark) under bin\, and the editor
# runs with its own LUX_USER_DATA_DIR, so no tracked file and no user preference is touched.
param(
	[Parameter(Mandatory)][ValidateSet('warmup', 'play', 'edit', 'load', 'cpu')][string]$Mode,
	[Parameter(Mandatory)][string]$Label,
	[int]$Run = 1,
	[string]$Scene = 'Scenes/Benchmark.luxscene',
	[int]$WarmupSeconds = 10,
	[int]$CaptureSeconds = 30,
	[int]$TargetFps = 0,
	[switch]$PathTrace
)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$tracy = Join-Path $root 'bin\tools\tracy-0.13.1'
$editorDir = Join-Path $root 'Editor'
$editorExe = Join-Path $root 'bin\Release-windows-x86_64\Editor\Editor.exe'
$project = Join-Path $root 'bin\LuxPerfProject'
$userData = Join-Path $root 'bin\perf\userdata'
$out = Join-Path $root "bin\perf\$Label"
New-Item -ItemType Directory -Force $out | Out-Null

if (-not (Test-Path $editorExe)) { throw "No Release editor at $editorExe" }
if (Get-Process Editor -ErrorAction SilentlyContinue) { throw 'An Editor.exe is already running; close it first.' }

# bin\LuxPerfProject sits at the same depth as Editor\LuxSampleProject's scripts expect (..\..\..\..).
if (-not (Test-Path $project)) {
	Copy-Item (Join-Path $editorDir 'LuxSampleProject') $project -Recurse
}
$luxproj = Join-Path $project 'LuxSample.luxproj'
$pristine = Get-Content (Join-Path $editorDir 'LuxSampleProject\LuxSample.luxproj') -Raw
$text = $pristine -replace '(?m)^(\s*StartScene:).*$', "`$1 $Scene"
[IO.File]::WriteAllText($luxproj, $text)

# TargetSamples is the maximum, so a still camera keeps tracing instead of stopping at 256.
# The copy's scene is rewritten from the sample every run, so -PathTrace never sticks.
$sceneText = Get-Content (Join-Path $editorDir "LuxSampleProject\Assets\$Scene") -Raw
if ($PathTrace) { $sceneText = $sceneText -replace '(?m)^(Scene:.*?)(\r?)$', "`$1`$2`nPathTracing:`n  Enabled: true`n  TargetSamples: 65536`$2" }
[IO.File]::WriteAllText((Join-Path $project "Assets\$Scene"), $sceneText)

# Fresh user data every run: same layout, VSync off, Immediate present, no frame limit.
if (Test-Path $userData) { Remove-Item $userData -Recurse -Force }
New-Item -ItemType Directory -Force $userData | Out-Null
# The flame graph derives frame spacing from consecutive CPU zones. Capture every frame
# in this isolated profile so sampled frames do not distort that interval.
$settings = @"
Lux Application Settings:
  Core.ThreadingPolicy: Multi
  Profiler.DetailedFramesPerSecond: 0
  Editor.VSync: 0
  Editor.TargetFrameRate: $TargetFps
  Editor.PreferImmediatePresentMode: 1
"@
[IO.File]::WriteAllText((Join-Path $userData 'App.lsettings'), $settings)
$prefs = @"
UserPrefs:
  ShowSplashScreen: false
  StartupProject: $($luxproj -replace '\\', '/')
  RecentProjects: []
"@
[IO.File]::WriteAllText((Join-Path $userData 'UserPreferences.yaml'), $prefs)

Add-Type @"
using System;
using System.Runtime.InteropServices;
using System.Text;
public static class Win {
	[DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
	[DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
	[DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int cmd);
	[DllImport("user32.dll")] public static extern bool BringWindowToTop(IntPtr h);
	[DllImport("user32.dll")] public static extern bool AttachThreadInput(uint from, uint to, bool attach);
	[DllImport("kernel32.dll")] public static extern uint GetCurrentThreadId();
	[DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
	[DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
	[DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
	[StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
	[DllImport("kernel32.dll")] public static extern IntPtr OpenThread(uint access, bool inherit, uint id);
	[DllImport("kernel32.dll")] public static extern bool CloseHandle(IntPtr h);
	[DllImport("kernel32.dll")] static extern int GetThreadDescription(IntPtr h, out IntPtr text);
	[DllImport("kernel32.dll")] static extern IntPtr LocalFree(IntPtr p);
	[DllImport("ntdll.dll")] static extern int NtQueryInformationThread(IntPtr h, int cls, out IntPtr info, int length, IntPtr returned);
	public static string ThreadName(uint id) {
		IntPtr h = OpenThread(0x0800, false, id); // THREAD_QUERY_LIMITED_INFORMATION
		if (h == IntPtr.Zero) return "";
		IntPtr text; string name = "";
		if (GetThreadDescription(h, out text) >= 0 && text != IntPtr.Zero) { name = Marshal.PtrToStringUni(text); LocalFree(text); }
		CloseHandle(h);
		return name;
	}
	public static long ThreadStart(uint id) {
		IntPtr h = OpenThread(0x0040, false, id); // THREAD_QUERY_INFORMATION
		if (h == IntPtr.Zero) return 0;
		IntPtr start;
		int status = NtQueryInformationThread(h, 9, out start, IntPtr.Size, IntPtr.Zero); // Win32 start address
		CloseHandle(h);
		return status == 0 ? start.ToInt64() : 0;
	}
}
"@

function Get-ForegroundPid {
	$id = [uint32]0
	[void][Win]::GetWindowThreadProcessId([Win]::GetForegroundWindow(), [ref]$id)
	return $id
}

$env:LUX_DIR = $root
$env:LUX_USER_DATA_DIR = $userData
$env:LUX_THREADING_POLICY = 'Multi'
$env:LUX_NO_WATCHDOG = '1'
Remove-Item Env:LUX_PLAY_SELFTEST, Env:LUX_STARTUP_SELFTEST -ErrorAction SilentlyContinue
if ($Mode -in 'play', 'cpu') { $env:LUX_PLAY_SELFTEST = '2000000000' }
if ($Mode -in 'load', 'warmup') { $env:LUX_STARTUP_SELFTEST = Join-Path $out "startup_$Mode$Run.txt" }

$trace = Join-Path $out "${Label}_${Mode}${Run}.tracy"
$capture = $null
if ($Mode -eq 'load') {
	# TRACY_ON_DEMAND records nothing until a profiler connects, so it waits before the editor starts.
	$capture = Start-Process "$tracy\tracy-capture.exe" -ArgumentList '-o', "`"$trace`"", '-a', '127.0.0.1', '-f' `
		-PassThru -WindowStyle Hidden -RedirectStandardOutput (Join-Path $out "capture_$Mode$Run.log")
	$null = $capture.Handle
	Start-Sleep -Milliseconds 800
}

$started = Get-Date
$editor = Start-Process $editorExe -ArgumentList '-C', "`"$editorDir`"" -WorkingDirectory $editorDir -PassThru
$null = $editor.Handle

$deadline = (Get-Date).AddMinutes(8)
$cpuCores = 0
$focused = 0; $samples = 0; $others = @{}
function Set-EditorFocus {
	$editor.Refresh()
	$h = $editor.MainWindowHandle
	if ($h -eq [IntPtr]::Zero) { return }
	if ((Get-ForegroundPid) -eq $editor.Id) { return }
	# Windows refuses SetForegroundWindow from a background process unless it shares the input queue
	# of the thread that owns the foreground window (or just pressed ALT).
	$ignored = [uint32]0
	$front = [Win]::GetWindowThreadProcessId([Win]::GetForegroundWindow(), [ref]$ignored)
	$self = [Win]::GetCurrentThreadId()
	[void][Win]::AttachThreadInput($self, $front, $true)
	[Win]::keybd_event(0x12, 0, 0, [UIntPtr]::Zero)
	[void][Win]::ShowWindow($h, 3)
	[void][Win]::BringWindowToTop($h)
	[void][Win]::SetForegroundWindow($h)
	[Win]::keybd_event(0x12, 0, 2, [UIntPtr]::Zero)
	[void][Win]::AttachThreadInput($self, $front, $false)
}
function Get-EditorLog {
	Get-ChildItem $userData -Recurse -Filter '*.log' -ErrorAction SilentlyContinue |
		ForEach-Object { try { $s = [IO.File]::Open($_.FullName, 'Open', 'Read', 'ReadWrite'); $r = New-Object IO.StreamReader($s); $r.ReadToEnd(); $r.Close() } catch {} }
}

if ($Mode -eq 'cpu') {
	while (-not ((Get-EditorLog) -match '\[PlayTest\] playing')) {
		if ($editor.HasExited) { throw "Editor exited early with code $($editor.ExitCode)" }
		if ((Get-Date) -gt $deadline) { Stop-Process -Id $editor.Id -Force; throw 'Timed out waiting for Play' }
		Start-Sleep -Milliseconds 500
	}
	Set-EditorFocus
	Start-Sleep -Seconds $WarmupSeconds
	Set-EditorFocus
	function Get-ThreadTimes {
		$editor.Refresh()
		$times = @{}
		foreach ($thread in $editor.Threads) { try { $times[$thread.Id] = $thread.TotalProcessorTime.TotalSeconds } catch {} }
		$times
	}
	$before = Get-ThreadTimes; $cpuStart = $editor.TotalProcessorTime.TotalSeconds; $wallStart = Get-Date
	for ($i = 0; $i -lt $CaptureSeconds; $i++) {
		$samples++
		if ((Get-ForegroundPid) -eq $editor.Id) { $focused++ }
		Start-Sleep -Seconds 1
	}
	$after = Get-ThreadTimes; $wall = ((Get-Date) - $wallStart).TotalSeconds
	$editor.Refresh()
	$cpuCores = ($editor.TotalProcessorTime.TotalSeconds - $cpuStart) / $wall
	$modules = $editor.Modules | ForEach-Object { [pscustomobject]@{ Name = $_.ModuleName; Base = $_.BaseAddress.ToInt64(); End = $_.BaseAddress.ToInt64() + $_.ModuleMemorySize } }
	$rows = foreach ($id in $after.Keys) {
		$used = $after[$id] - $(if ($before.ContainsKey($id)) { $before[$id] } else { 0 })
		$start = [Win]::ThreadStart($id)
		$module = $modules | Where-Object { $start -ge $_.Base -and $start -lt $_.End } | Select-Object -First 1
		[pscustomobject]@{ id = $id; name = [Win]::ThreadName($id); module = $module.Name; cores = [math]::Round($used / $wall, 4) }
	}
	$rows | Sort-Object cores -Descending | Export-Csv -NoTypeInformation (Join-Path $out "threads_$Run.csv")
	$client = 'n/a'
	Stop-Process -Id $editor.Id -Force
	$null = $editor.WaitForExit(30000)
} elseif ($Mode -in 'play', 'edit') {
	# edit: nothing to wait for in the log, so -WarmupSeconds has to cover loading (run -Mode warmup first).
	while ($Mode -eq 'play' -and -not ((Get-EditorLog) -match '\[PlayTest\] playing')) {
		if ($editor.HasExited) { throw "Editor exited early with code $($editor.ExitCode)" }
		if ((Get-Date) -gt $deadline) { Stop-Process -Id $editor.Id -Force; throw 'Timed out waiting for Play' }
		Start-Sleep -Milliseconds 500
	}
	Set-EditorFocus
	Start-Sleep -Seconds $WarmupSeconds
	Set-EditorFocus
	$capture = Start-Process "$tracy\tracy-capture.exe" -ArgumentList '-o', "`"$trace`"", '-a', '127.0.0.1', '-f', '-s', "$CaptureSeconds" `
		-PassThru -WindowStyle Hidden -RedirectStandardOutput (Join-Path $out "capture_$Mode$Run.log")
	$null = $capture.Handle
	Start-Sleep -Milliseconds 300
	Set-EditorFocus
	# CPU time of the whole editor process over the capture window, uninstrumented threads included.
	$editor.Refresh()
	$cpuStart = $editor.TotalProcessorTime.TotalSeconds
	$wallStart = Get-Date
	while (-not $capture.HasExited) {
		$samples++
		$front = Get-ForegroundPid
		if ($front -eq $editor.Id) { $focused++ }
		else { $others[(Get-Process -Id $front -ErrorAction SilentlyContinue).ProcessName + ''] = $true }
		if ($editor.HasExited) { break }
		if ((Get-Date) -gt $deadline) { break }
		# Only inside the window: afterwards the client may still be draining its queue.
		$wall = ((Get-Date) - $wallStart).TotalSeconds
		if ($wall -gt 5 -and $wall -le $CaptureSeconds) { $editor.Refresh(); $cpuCores = ($editor.TotalProcessorTime.TotalSeconds - $cpuStart) / $wall }
		Start-Sleep -Seconds 1
	}
	$editor.Refresh()
	$rect = New-Object Win+RECT
	[void][Win]::GetClientRect($editor.MainWindowHandle, [ref]$rect)
	$client = "$($rect.R)x$($rect.B)"
	Stop-Process -Id $editor.Id -Force
	$null = $editor.WaitForExit(30000)
} else {
	while (-not $editor.HasExited) {
		Set-EditorFocus
		$samples++
		$front = Get-ForegroundPid
		if ($front -eq $editor.Id) { $focused++ }
		else { $others[(Get-Process -Id $front -ErrorAction SilentlyContinue).ProcessName + ''] = $true }
		if ((Get-Date) -gt $deadline) { Stop-Process -Id $editor.Id -Force; throw 'Timed out waiting for the editor to close' }
		Start-Sleep -Milliseconds 500
	}
	$client = 'n/a'
}

if ($capture) {
	if (-not $capture.WaitForExit(180000)) { Stop-Process -Id $capture.Id -Force; throw 'tracy-capture did not finish' }
}

$logText = (Get-EditorLog) -join "`n"
[IO.File]::WriteAllText((Join-Path $out "editor_$Mode$Run.log"), $logText)
$summary = [ordered]@{
	mode = $Mode; run = $Run; scene = $Scene; clientSize = $client
	focusedSamples = $focused; samples = $samples; otherForeground = @($others.Keys)
	cpuCores = [math]::Round($cpuCores, 2)
	seconds = [math]::Round(((Get-Date) - $started).TotalSeconds, 1)
	trace = $(if (Test-Path $trace) { [math]::Round((Get-Item $trace).Length / 1MB, 1) } else { 0 })
}
$summary | ConvertTo-Json -Compress | Tee-Object -FilePath (Join-Path $out "run_$Mode$Run.json")
