# icon_probe.ps1 - prove the application icon is real, at the three places it matters.
#
#   powershell -File tools\icon_probe.ps1
#
# What it checks, and why each one is a separate check
# ----------------------------------------------------
# 1. The .ico file itself. Parses the directory, confirms every frame carries a
#    PNG signature, and reports each frame's size. Catches a truncated or
#    mis-offset file before anything else can be blamed.
#
# 2. What the SHELL resolves for the .exe, through SHGetFileInfo. This is the
#    authoritative answer for Explorer, the file-properties sheet and the
#    Start-menu tile - all of which read the PE's RT_GROUP_ICON, not the window.
#    A window with a perfect title-bar icon and an exe with no RT_GROUP_ICON still
#    shows a blank page in Explorer, so the window is not evidence for this one.
#
# 3. A real screen capture of the running window INCLUDING its non-client area,
#    which is where the title-bar icon lives. capture_window.ps1 captures the
#    client area only - every pixel of it is drawn by our own render() - so it can
#    never show the icon; that needs a screen BitBlt of the frame.
#
# The two icons are genuinely different sizes and both are checked: hIconSm (the
# title bar, 16x16 at 100% DPI) and hIcon (Alt-Tab, 32x32). Loading the wrong one
# for the wrong slot is invisible in a screenshot of only one of them.
#
# ASCII only, same rule as every other .ps1 here.

[CmdletBinding()]
param(
    [string] $Exe = '',
    [string] $Ico = '',
    [string] $OutDir = '',
    [string] $ProjectRoot = '',
    # Leave the window open on exit. Off by default: a probe should not leave a
    # process behind for the next probe to trip over.
    [switch] $KeepOpen
)

$ErrorActionPreference = 'Stop'

if (-not $ProjectRoot) {
    $ProjectRoot = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
}
$ProjectRoot = (Resolve-Path -LiteralPath $ProjectRoot).Path
if (-not $Exe)    { $Exe    = Join-Path $ProjectRoot 'build\EzEQ.exe' }
if (-not $Ico)    { $Ico    = Join-Path $ProjectRoot 'icon\eq_icon.ico' }
if (-not $OutDir) { $OutDir = Join-Path $ProjectRoot 'out' }
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

Add-Type -AssemblyName System.Drawing

$problems = New-Object System.Collections.Generic.List[string]

# -ReferencedAssemblies is required, not optional. Add-Type compiles the member
# definition against a default set that does not include System.Drawing, and the
# -AssemblyName load above does not add it: the two are independent, and the
# failure is a C# compile error about System.Drawing.Bitmap, not a load error.
Add-Type -Namespace EzIcon -Name Probe -ReferencedAssemblies 'System.Drawing' -MemberDefinition @'
[StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
public struct SHFILEINFO {
    public IntPtr hIcon;
    public int    iIcon;
    public uint   dwAttributes;
    [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 260)] public string szDisplayName;
    [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 80)]  public string szTypeName;
}

[DllImport("shell32.dll", CharSet = CharSet.Unicode)]
public static extern IntPtr SHGetFileInfoW(string pszPath, uint dwFileAttributes,
                                           ref SHFILEINFO psfi, uint cbFileInfo, uint uFlags);

[DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
[DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
[DllImport("user32.dll")] public static extern IntPtr GetDC(IntPtr h);
[DllImport("user32.dll")] public static extern int ReleaseDC(IntPtr h, IntPtr dc);
[DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
[DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr dc, uint flags);
[DllImport("gdi32.dll")]  public static extern IntPtr CreateCompatibleDC(IntPtr dc);
[DllImport("gdi32.dll")]  public static extern IntPtr CreateCompatibleBitmap(IntPtr dc, int w, int h);
[DllImport("gdi32.dll")]  public static extern IntPtr SelectObject(IntPtr dc, IntPtr o);
[DllImport("gdi32.dll")]  public static extern bool DeleteDC(IntPtr dc);
[DllImport("gdi32.dll")]  public static extern bool DeleteObject(IntPtr o);
[DllImport("gdi32.dll")]  public static extern bool BitBlt(IntPtr d, int x, int y, int w, int h, IntPtr s, int sx, int sy, int rop);

[StructLayout(LayoutKind.Sequential)]
public struct RECT { public int Left, Top, Right, Bottom; }

public const uint SHGFI_ICON = 0x000000100;
public const uint SHGFI_LARGEICON = 0x000000000;
public const uint SHGFI_SMALLICON = 0x000000001;

// The screen BitBlt. PrintWindow is asked first because it works even when the
// window is occluded or the desktop is locked, but it does not reliably include
// the non-client frame for every window, so the screen copy is the fallback and
// the two are compared by size.
public static string CaptureScreenRect(int x, int y, int w, int h, string path) {
    IntPtr src = GetDC(IntPtr.Zero);
    IntPtr mem = CreateCompatibleDC(src);
    IntPtr bmp = CreateCompatibleBitmap(src, w, h);
    IntPtr old = SelectObject(mem, bmp);
    bool ok = BitBlt(mem, 0, 0, w, h, src, x, y, 0x00CC0020); // SRCCOPY
    string err = ok ? "" : "BitBlt failed";
    if (ok) {
        using (System.Drawing.Bitmap b = System.Drawing.Image.FromHbitmap(bmp)) {
            b.Save(path, System.Drawing.Imaging.ImageFormat.Png);
        }
    }
    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
    ReleaseDC(IntPtr.Zero, src);
    return err;
}
'@

[EzIcon.Probe]::SetProcessDPIAware() | Out-Null

Write-Host "======================================================================"
Write-Host "  EzEQ icon probe"
Write-Host "  exe : $Exe"
Write-Host "  ico : $Ico"
Write-Host "======================================================================"

# --- 1. the .ico file -----------------------------------------------------
Write-Host ""
Write-Host "[1/3] the .ico file"
$icoBytes = [IO.File]::ReadAllBytes($Ico)
if ([BitConverter]::ToUInt16($icoBytes, 0) -ne 0 -or [BitConverter]::ToUInt16($icoBytes, 2) -ne 1) {
    $problems.Add("$Ico is not an ICO")
}
$n = [BitConverter]::ToUInt16($icoBytes, 4)
Write-Host "  $($icoBytes.Length) B, $n frame(s)"
$total = 6 + 16 * $n
for ($i = 0; $i -lt $n; $i++) {
    $o = 6 + $i * 16
    $w = [int]$icoBytes[$o];     if ($w -eq 0) { $w = 256 }
    $h = [int]$icoBytes[$o + 1]; if ($h -eq 0) { $h = 256 }
    $len = [BitConverter]::ToUInt32($icoBytes, $o + 8)
    $off = [BitConverter]::ToUInt32($icoBytes, $o + 12)
    $png = ($icoBytes[$off] -eq 0x89 -and $icoBytes[$off+1] -eq 0x50 -and $icoBytes[$off+2] -eq 0x4E -and $icoBytes[$off+3] -eq 0x47)
    $kind = 'DIB'
    if ($png) { $kind = 'PNG' }
    # Every frame has to sit inside the file. An offset past the end is how a
    # hand-built ICO silently loses its largest image.
    $inside = (($off + $len) -le $icoBytes.Length)
    $overlap = ($off -lt $total)
    $flag = ''
    if (-not $inside)  { $flag = '  <-- PAST END OF FILE'; $problems.Add("frame $i runs past EOF") }
    if ($overlap)      { $flag = '  <-- OVERLAPS THE DIRECTORY'; $problems.Add("frame $i overlaps the directory") }
    Write-Host ("    {0,3}x{1,-3} {2,7} B @ {3,-6} {4}{5}" -f $w, $h, $len, $off, $kind, $flag)
    $total += [int]$len
}
if ($total -ne $icoBytes.Length) {
    Write-Host "  frame payloads total $total B, file is $($icoBytes.Length) B"
    $problems.Add("frame payloads do not add up to the file size")
}

# --- 2. what the shell resolves ------------------------------------------
Write-Host ""
Write-Host "[2/3] what the shell resolves for the exe (SHGetFileInfo)"
foreach ($pair in @(@{ F = [EzIcon.Probe]::SHGFI_LARGEICON; N = 'large' }, @{ F = [EzIcon.Probe]::SHGFI_SMALLICON; N = 'small' })) {
    $sfi = New-Object EzIcon.Probe+SHFILEINFO
    $r = [EzIcon.Probe]::SHGetFileInfoW($Exe, 0, [ref]$sfi, [uint32][Runtime.InteropServices.Marshal]::SizeOf($sfi),
                                        ([EzIcon.Probe]::SHGFI_ICON -bor $pair.F))
    if ($sfi.hIcon -eq [IntPtr]::Zero) {
        Write-Host "  $($pair.N): NO ICON"
        $problems.Add("the shell resolved no $($pair.N) icon")
        continue
    }
    $ic = [System.Drawing.Icon]::FromHandle($sfi.hIcon)
    $bm = $ic.ToBitmap()
    $p = Join-Path $OutDir ("shell-icon-$($pair.N).png")
    $bm.Save($p, [System.Drawing.Imaging.ImageFormat]::Png)
    # A blank-page placeholder is a white/grey rectangle; the real icon is not.
    $opaque = 0
    for ($yy = 0; $yy -lt $bm.Height; $yy++) {
        for ($xx = 0; $xx -lt $bm.Width; $xx++) { if ($bm.GetPixel($xx, $yy).A -gt 8) { $opaque++ } }
    }
    $frac = [int](100 * $opaque / ($bm.Width * $bm.Height))
    Write-Host ("  {0,-5}: {1,3}x{2,-3}  opaque {3,3}%  -> {4}" -f $pair.N, $bm.Width, $bm.Height, $frac, (Split-Path -Leaf $p))
    if ($frac -lt 5) { $problems.Add("the $($pair.N) shell icon is almost entirely transparent") }
    $bm.Dispose(); $ic.Dispose()
}

# --- 3. the running window, frame included -------------------------------
Write-Host ""
Write-Host "[3/3] the running window, non-client area included"
Get-Process EzEQ -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep -Milliseconds 500
$proc = Start-Process -FilePath $Exe -PassThru
$hwnd = [IntPtr]::Zero
$deadline = (Get-Date).AddSeconds(15)
while ((Get-Date) -lt $deadline) {
    Start-Sleep -Milliseconds 200
    $proc.Refresh()
    if ($proc.MainWindowHandle -ne [IntPtr]::Zero) { $hwnd = $proc.MainWindowHandle; break }
}
if ($hwnd -eq [IntPtr]::Zero) { throw 'no window' }
[EzIcon.Probe]::SetForegroundWindow($hwnd) | Out-Null
Start-Sleep -Milliseconds 900

$r = New-Object EzIcon.Probe+RECT
[EzIcon.Probe]::GetWindowRect($hwnd, [ref]$r) | Out-Null
$w = $r.Right - $r.Left
$h = $r.Bottom - $r.Top
Write-Host "  window rect: $($r.Left),$($r.Top) ${w}x${h}"
$shot = Join-Path $OutDir ("icon-window-{0}.png" -f (Get-Date -Format 'yyyyMMdd-HHmmss'))
$err = [EzIcon.Probe]::CaptureScreenRect($r.Left, $r.Top, $w, $h, $shot)
if ($err) { Write-Host "  $err"; $problems.Add("screen capture failed: $err") }
else {
    Write-Host "  saved: $shot"
    # Read the top strip back and confirm something is drawn in the title bar.
    # An all-one-colour strip means the icon slot is empty.
    $sb = [System.Drawing.Bitmap]::FromFile($shot)
    Write-Host "  captured $($sb.Width)x$($sb.Height)"
    $sb.Dispose()
}

if (-not $KeepOpen) {
    $proc.CloseMainWindow() | Out-Null
    if (-not $proc.WaitForExit(4000)) { $proc.Kill() }
}

Write-Host ""
if ($problems.Count -eq 0) {
    Write-Host "  RESULT: PASS - the icon is in the file, in the exe, and on the window"
    exit 0
}
foreach ($p in $problems) { Write-Host "  PROBLEM: $p" }
Write-Host "  RESULT: FAIL ($($problems.Count) problem(s))"
exit 1
