# make_icon.ps1 - rebuild icon\eq_icon.ico with fewer frames, to shrink it.
#
#   powershell -File tools\make_icon.ps1                       # the default keep-set
#   powershell -File tools\make_icon.ps1 -Sizes 16,32,48,64
#   powershell -File tools\make_icon.ps1 -List                 # show what is in there
#
# Why this exists
# ---------------
# The supplied eq_icon.ico was 54199 B for six frames (16/32/48/64/128/256). Those
# frames are ALREADY PNG-compressed - a 64x64 32bpp DIB would be 64*64*4 = 16384 B
# of pixels, and the frame is 3003 B - so the file is not carrying raw bitmaps and
# there is nothing to win by re-encoding it. Measured, in fact, re-encoding through
# System.Drawing's PNG encoder made every frame BIGGER (16x16: 399 -> 1158 B) and
# threw outright on the 128 frame.
#
# So the only lever is resolution. This copies the frames that are kept out of the
# source BYTE FOR BYTE - no decode, no resample, no re-encode - and writes a new
# ICO containing just those. Dropping the 128 and 256 frames is what removes the
# weight: they are 10069 + 37709 = 47778 B of the 54199 B total.
#
# What dropping them costs: Explorer's "Extra large icons" and "Large icons"
# views ask for 256 and 96. With no frame that big, Windows scales up the largest
# one present, so those two views get a softer icon. Every other place an icon
# appears - title bar, taskbar, Alt-Tab, the file properties sheet - asks for 16,
# 32 or 48 and is served by a native frame unchanged.
#
# ASCII only, same rule as every other .ps1 here.

[CmdletBinding()]
param(
    # Frame sizes to keep. Anything not listed is dropped.
    [int[]] $Sizes = @(16, 32, 48, 64),
    [string] $InPath  = '',
    [string] $OutPath = '',
    [string] $ProjectRoot = '',
    # Report the source's frames and exit without writing anything.
    [switch] $List
)

$ErrorActionPreference = 'Stop'

if (-not $ProjectRoot) {
    $ProjectRoot = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
}
$ProjectRoot = (Resolve-Path -LiteralPath $ProjectRoot).Path
if (-not $InPath)  { $InPath  = Join-Path $ProjectRoot 'icon\eq_icon.ico' }
$InPath = (Resolve-Path -LiteralPath $InPath).Path
# Writing back over the source would destroy the frames being dropped, so the
# default output is a sibling file; -OutPath can still point at the source input
# deliberately, and that is what the build does once the result is accepted.
$src0 = [IO.File]::ReadAllBytes($InPath)

if ([BitConverter]::ToUInt16($src0, 0) -ne 0 -or [BitConverter]::ToUInt16($src0, 2) -ne 1) {
    throw "$InPath is not an ICO (bad reserved/type field)"
}
$count = [BitConverter]::ToUInt16($src0, 4)

# --- read the source directory --------------------------------------------
#
# Each entry is 16 bytes. Width and height are single bytes where 0 means 256 -
# the one place in this format where 0 means "big" rather than "empty". The bpp
# field is meaningless for a PNG frame and is copied through untouched, because
# nothing here interprets the payload.
$entries = @()
for ($i = 0; $i -lt $count; $i++) {
    $o = 6 + $i * 16
    $w = [int]$src0[$o];     if ($w -eq 0) { $w = 256 }
    $h = [int]$src0[$o + 1]; if ($h -eq 0) { $h = 256 }
    $entries += [pscustomobject]@{
        Index  = $i
        W      = $w
        H      = $h
        Bytes  = [BitConverter]::ToUInt32($src0, $o + 8)
        Offset = [BitConverter]::ToUInt32($src0, $o + 12)
        Header = $src0[$o..($o + 15)]
    }
}

Write-Host "  source      : $InPath"
Write-Host "  source size : $($src0.Length) B, $count frame(s)"
Write-Host ""
Write-Host "  frame   size      payload"
foreach ($e in $entries) {
    # A PNG frame starts with the 8-byte PNG signature; a DIB frame starts with
    # the BITMAPINFOHEADER size (40). Saying which is which is the difference
    # between "this file is inefficient" and "this file is already compressed".
    $off = [int]$e.Offset
    $isPng = ($src0[$off] -eq 0x89 -and $src0[$off+1] -eq 0x50 -and $src0[$off+2] -eq 0x4E -and $src0[$off+3] -eq 0x47)
    $kind = 'DIB'
    if ($isPng) { $kind = 'PNG' }
    $keep = ''
    if ($Sizes -contains $e.W) { $keep = '  <- keep' }
    Write-Host ("    {0,3}   {1,5}x{2,-4} {3,7} B  {4}{5}" -f $e.Index, $e.W, $e.H, $e.Bytes, $kind, $keep)
}

if ($List) { exit 0 }

# --- select and copy verbatim ---------------------------------------------
$keep = @($entries | Where-Object { $Sizes -contains $_.W } | Sort-Object W)
if ($keep.Count -eq 0) { throw "none of the requested sizes are present: $($Sizes -join ', ')" }
$dropped = @($entries | Where-Object { $Sizes -notcontains $_.W } | Sort-Object W)

if (-not $OutPath) { $OutPath = Join-Path (Split-Path -Parent $InPath) 'eq_icon.small.ico' }

$ms = New-Object IO.MemoryStream
$bw = New-Object IO.BinaryWriter($ms)
$bw.Write([uint16]0)                # reserved
$bw.Write([uint16]1)                # type: 1 = icon
$bw.Write([uint16]$keep.Count)

# Directory first, then every payload. The offset of the first payload depends on
# how many entries there are, so it cannot be written until the count is known -
# which is this line.
$offset = 6 + 16 * $keep.Count
foreach ($e in $keep) {
    $hdr = [byte[]]$e.Header
    # Patch only the payload length and the offset; width, height, planes and bpp
    # are carried over from the source entry so a PNG frame keeps claiming 32bpp
    # exactly as it did before.
    $lenB = [BitConverter]::GetBytes([uint32]$e.Bytes)
    $offB = [BitConverter]::GetBytes([uint32]$offset)
    for ($k = 0; $k -lt 4; $k++) { $hdr[8 + $k] = $lenB[$k]; $hdr[12 + $k] = $offB[$k] }
    $bw.Write($hdr)
    $offset += [int]$e.Bytes
}
foreach ($e in $keep) {
    $bw.Write($src0, [int]$e.Offset, [int]$e.Bytes)
}
$bw.Flush()
$out = $ms.ToArray()
$bw.Dispose(); $ms.Dispose()

[IO.File]::WriteAllBytes($OutPath, $out)

Write-Host ""
Write-Host "  kept        : $(($keep | ForEach-Object { $_.W }) -join ', ')"
if ($dropped.Count -gt 0) {
    Write-Host "  dropped     : $(($dropped | ForEach-Object { $_.W }) -join ', ')"
}
$pct = [int](100 - ($out.Length * 100 / $src0.Length))
Write-Host "  written     : $OutPath"
Write-Host "  size        : $($src0.Length) -> $($out.Length) B  (-$pct%)"
