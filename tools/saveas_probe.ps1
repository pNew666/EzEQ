# saveas_probe.ps1 - drive the Save As prompt and prove a preset lands under the typed name.
#
# Save As used to take its name from the panel's name field and, on a collision,
# silently append 2, 3, 4 ... Clicking it on the factory "Flat" produced
# "Flat 2" with no opportunity to type anything, which is indistinguishable from
# the button doing nothing. It now opens a prompt.
#
# Testing it needs two things that are easy to get wrong:
#
#   1. The header buttons are real child windows. Posting WM_LBUTTONDOWN to the
#      parent at the button's coordinates does NOT reach them - the parent just
#      sees a click on empty header. BM_CLICK goes to the button itself.
#
#   2. Every DllImport that calls a ...W function needs CharSet.Unicode. The
#      default is Ansi, so GetWindowTextW hands back a StringBuilder read as
#      single-byte text and "Save As" arrives as "S" - the first wide character
#      followed by a zero byte that the Ansi marshaller takes as the terminator.
#      Without this, FindWindowExW("BUTTON", "Save As") silently returns nothing
#      and the test reports a working feature as broken.
#
# ASCII only: PowerShell 5.1 reads a BOM-less file as the system ANSI codepage.
#
#   powershell -File tools\saveas_probe.ps1
#   powershell -File tools\saveas_probe.ps1 -Name "Vocal tilt"

[CmdletBinding()]
param(
    [string] $Exe = '',
    [string] $Name = 'Probe Curve',
    [string] $OutDir = '',
    [switch] $KeepPresets
)

$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
if (-not $Exe) { $Exe = Join-Path $root 'build\EzEQ.exe' }
if (-not (Test-Path -LiteralPath $Exe)) { throw "not found: $Exe" }
$exeDir = Split-Path -Parent $Exe
$presetDir = Join-Path $exeDir 'presets'

Add-Type -AssemblyName System.Drawing

# -ReferencedAssemblies is required, not decorative: Add-Type compiles the C#
# before it would run any later Add-Type -AssemblyName, so loading System.Drawing
# afterwards is too late and Bitmap/Graphics do not resolve. Loading it first and
# naming it here is what makes the capture compile.
Add-Type -TypeDefinition @'
using System; using System.Runtime.InteropServices; using System.Text; using System.Collections.Generic;
public static class EzEQDlg {
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern bool EnumChildWindows(IntPtr p, EnumProc cb, IntPtr l);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetWindowTextW(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassNameW(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr FindWindowW(string c, string w);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr FindWindowExW(IntPtr p, IntPtr c, string cl, string wi);
    [DllImport("user32.dll")] public static extern IntPtr SendMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h,IntPtr a,int x,int y,int cx,int cy,uint f);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern bool IsWindow(IntPtr h);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern bool EnumWindows(EnumProc cb, IntPtr l);
    public delegate bool EnumProc(IntPtr h, IntPtr l);
    // Find a top-level window by class name.
    //
    // FindWindowW(lpClassName, lpWindowName) treats a non-NULL lpWindowName as a
    // filter: passing an empty string asks for windows whose TITLE is empty and
    // therefore never matches a titled dialog. Enumerating and comparing the
    // class name directly has no such ambiguity, and it also reports what it did
    // find, which FindWindow cannot.
    public static IntPtr ByClass(string cls){
        IntPtr found = IntPtr.Zero;
        EnumWindows((h,l)=>{ if (ClassOf(h) == cls) { found = h; return false; } return true; }, IntPtr.Zero);
        return found; }
    public static string ClassOf(IntPtr h){ var c=new StringBuilder(128); GetClassNameW(h,c,128); return c.ToString(); }
    public static List<string> TopLevel(){
        var o=new List<string>();
        EnumWindows((h,l)=>{ o.Add(h.ToString()+"  ["+ClassOf(h)+"]  \""+Text(h)+"\""); return true; }, IntPtr.Zero);
        return o; }
    public static List<string> Dump(IntPtr parent){
        var o=new List<string>();
        EnumChildWindows(parent, (h,l)=>{ var c=new StringBuilder(64); var t=new StringBuilder(160);
            GetClassNameW(h,c,64); GetWindowTextW(h,t,160);
            o.Add(h.ToString()+"  ["+c.ToString()+"]  \""+t.ToString()+"\""); return true; }, IntPtr.Zero);
        return o; }
    public static string Text(IntPtr h){ var t=new StringBuilder(200); GetWindowTextW(h,t,200); return t.ToString(); }
    // Read a control's text across process boundaries.
    //
    // GetWindowText does NOT work here: by design it cannot retrieve the text of
    // a control that belongs to another application and returns an empty string
    // instead. The prompt was correctly prefilled with "Flat" and correctly
    // accepted typed characters while this probe reported "" for both, because
    // it was asking the wrong question. WM_GETTEXT carries the buffer across, so
    // the reading is real.
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr SendMessageW(IntPtr h, uint m, IntPtr w, StringBuilder l);
    public static string TextX(IntPtr h){ var t=new StringBuilder(400); SendMessageW(h, 0x000D, (IntPtr)400, t); return t.ToString(); }

    // Capture the dialog so its appearance is checkable, not just its result.
    //
    // The round-5 report was about how this dialog LOOKS - clipped buttons, a
    // white box in a dark application, a label nobody notices - and a probe that
    // only asserts "a file appeared" would pass against every one of those. Same
    // PrintWindow approach as capture_window.ps1: PW_RENDERFULLCONTENT (0x2) so
    // the window renders itself into our DC instead of us reading the screen,
    // which on this machine has always-on-top overlays from other applications.
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr hdc, uint flags);
    public static bool Shot(IntPtr h, string path){
        RECT r; if (!GetWindowRect(h, out r)) return false;
        int w = r.Right - r.Left, ht = r.Bottom - r.Top;
        if (w <= 0 || ht <= 0) return false;
        using (var bmp = new System.Drawing.Bitmap(w, ht))
        using (var g = System.Drawing.Graphics.FromImage(bmp)) {
            IntPtr dc = g.GetHdc();
            bool ok = PrintWindow(h, dc, 0x2);
            g.ReleaseHdc(dc);
            bmp.Save(path, System.Drawing.Imaging.ImageFormat.Png);
            return ok;
        }
    }
}
'@ -ReferencedAssemblies 'System.Drawing'

[EzEQDlg]::SetProcessDPIAware() | Out-Null

# Start from no user presets so the result is unambiguous.
New-Item -ItemType Directory -Force -Path $presetDir | Out-Null
if (-not $KeepPresets) {
    Get-ChildItem $presetDir -Filter '*.fzeq' -ErrorAction SilentlyContinue | Remove-Item -Force
}
$before = @(Get-ChildItem $presetDir -Filter '*.fzeq' -ErrorAction SilentlyContinue | ForEach-Object { $_.Name })
Write-Host "  presets before : $($before.Count)  $($before -join ', ')"

$proc = Start-Process -FilePath $Exe -PassThru
$hwnd = [IntPtr]::Zero
$deadline = (Get-Date).AddSeconds(15)
while ((Get-Date) -lt $deadline) {
    Start-Sleep -Milliseconds 200
    if ($proc.HasExited) { throw "exited early: $($proc.ExitCode)" }
    $proc.Refresh()
    if ($proc.MainWindowHandle -ne [IntPtr]::Zero) { $hwnd = $proc.MainWindowHandle; break }
}
if ($hwnd -eq [IntPtr]::Zero) { throw 'no window' }
[EzEQDlg]::SetWindowPos($hwnd, [IntPtr]::Zero, 40, 40, 940, 640, 0x0014) | Out-Null
Start-Sleep -Milliseconds 900

Write-Host ""
Write-Host "  child controls:"
[EzEQDlg]::Dump($hwnd) | ForEach-Object { "    $_" }

$sa = [EzEQDlg]::FindWindowExW($hwnd, [IntPtr]::Zero, "BUTTON", "Save As")
if ($sa -eq [IntPtr]::Zero) { $proc.Kill(); throw 'could not find the Save As button' }

# PostMessage, not SendMessage.
#
# SendMessage from another process blocks this thread inside the target's window
# procedure, and the two threads' input queues end up attached. Creating a window
# in that state fails with ERROR_INVALID_WINDOW_HANDLE (1400) - which is exactly
# what happened here, and it is a property of the test rather than of the
# program: a real mouse click arrives through the input queue and the button
# posts WM_COMMAND normally.
#
# Posting is asynchronous, so the click is delivered the same way a real one is.
[EzEQDlg]::PostMessageW($sa, 0x00F5, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null   # BM_CLICK
Start-Sleep -Milliseconds 1500

$dlg = [EzEQDlg]::ByClass("EzEQ_NamePrompt")
Write-Host ""
Write-Host "  prompt window  : $dlg  $(if ($dlg -ne [IntPtr]::Zero) { '-> appeared' } else { '-> DID NOT APPEAR' })"
if ($dlg -eq [IntPtr]::Zero) {
    Write-Host "  top-level windows seen:"
    [EzEQDlg]::TopLevel() | Where-Object { $_ -match 'EzEQ|Save preset' } | ForEach-Object { "    $_" }
    $proc.CloseMainWindow() | Out-Null
    if (-not $proc.WaitForExit(4000)) { $proc.Kill() }
    Write-Host '  RESULT: FAIL'
    exit 1
}

$ed = [EzEQDlg]::FindWindowExW($dlg, [IntPtr]::Zero, "EDIT", $null)
Write-Host "  prefilled name : '$([EzEQDlg]::TextX($ed))'"

# Type the name one character at a time via WM_CHAR, which is what a keyboard
# would deliver. SetWindowTextW would skip the EN_CHANGE path entirely and prove
# less about the real flow.
foreach ($ch in $Name.ToCharArray()) {
    [EzEQDlg]::PostMessageW($ed, 0x0102, [IntPtr][int]$ch, [IntPtr]1) | Out-Null
}
Start-Sleep -Milliseconds 500
Write-Host "  after typing   : '$([EzEQDlg]::TextX($ed))'"

# Picture of the dialog as the user sees it, taken while it is still open and
# still holding the typed name.
if (-not $OutDir) { $OutDir = Join-Path $root 'out' }
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$stamp   = Get-Date -Format 'yyyyMMdd-HHmmss'
$shotPath = Join-Path $OutDir ("saveas-{0}.png" -f $stamp)
$shotOk = [EzEQDlg]::Shot($dlg, $shotPath)
if ($shotOk -and (Test-Path -LiteralPath $shotPath)) {
    $sz = (Get-Item -LiteralPath $shotPath).Length
    Write-Host "  dialog capture : $shotPath  ($sz B)"
} else {
    Write-Host "  dialog capture : FAILED"
}

# Save and Cancel are PAINTED buttons now, not controls.
#
# They used to be real BUTTON children and this probe posted BM_CLICK /
# WM_COMMAND IDOK to them. Neither exists any more: the dialog draws its own
# buttons so that nothing can be clipped by a frame whose size was guessed, and
# so that they match the dark theme instead of appearing as system widgets. A
# painted button has no handle and no command - it is hit-tested straight from
# WM_LBUTTONDOWN/WM_LBUTTONUP - so the probe has to send what a mouse sends,
# which is also the path the user actually takes.
#
# The geometry is read back from ez_ui.cpp rather than hardcoded. If the layout
# moves and this probe is not updated, it fails loudly at the regex instead of
# clicking a patch of empty background and reporting a phantom bug in the app.
$uiSrc = Join-Path $PSScriptRoot '..\src\ez_ui.cpp'
$uiTxt = [IO.File]::ReadAllText($uiSrc)
function Const([string]$name) {
    $m = [regex]::Match($uiTxt, ('const int\s+' + $name + '\s*=\s*(\d+)'))
    if (-not $m.Success) { throw "saveas_probe: could not read $name out of ez_ui.cpp" }
    return [int]$m.Groups[1].Value
}
$cw  = Const 'kPromptClientW'; $chh = Const 'kPromptClientH'
$pad = Const 'kPromptPad';     $bw  = Const 'kPromptBtnW'
$bh  = Const 'kPromptBtnH';    $bg  = Const 'kPromptBtnGap'
$saveRight = $cw - $pad - $bw - $bg
$saveCx = $saveRight - [int]($bw / 2)
$saveCy = ($chh - $pad - $bh) + [int]($bh / 2)
$lp = [IntPtr](($saveCy -shl 16) -bor $saveCx)
Write-Host "  Save button    : client ($saveCx,$saveCy)  [read back from ez_ui.cpp]"

[EzEQDlg]::PostMessageW($dlg, 0x0201, [IntPtr]1, $lp) | Out-Null   # WM_LBUTTONDOWN
Start-Sleep -Milliseconds 250
[EzEQDlg]::PostMessageW($dlg, 0x0202, [IntPtr]0, $lp) | Out-Null   # WM_LBUTTONUP
Start-Sleep -Milliseconds 1200
Write-Host "  prompt closed  : $(-not [EzEQDlg]::IsWindow($dlg))"

Start-Sleep -Milliseconds 500
$after = @(Get-ChildItem $presetDir -Filter '*.fzeq' -ErrorAction SilentlyContinue | ForEach-Object { $_.Name })
Write-Host ""
Write-Host "  presets after  : $($after.Count)  $($after -join ', ')"

$want = $Name + '.fzeq'
Write-Host "  expected file  : $want"
Write-Host "  created        : $($after -contains $want)"

$proc.CloseMainWindow() | Out-Null
if (-not $proc.WaitForExit(4000)) { $proc.Kill() }

Write-Host ""
if ($after -contains $want) {
    Write-Host "  RESULT: PASS - Save As used the typed name"
    exit 0
}
Write-Host '  RESULT: FAIL'
exit 1
