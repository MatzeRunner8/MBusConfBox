# Erzeugt src\app.ico (Zaehler mit Busleitung auf dunklem Grund) in mehreren Groessen als PNG-ICO.
param([string]$Out = "$PSScriptRoot\..\src\app.ico")
Add-Type -AssemblyName System.Drawing

function New-RoundRect([float]$x, [float]$y, [float]$w, [float]$h, [float]$r) {
    $p = New-Object System.Drawing.Drawing2D.GraphicsPath
    $d = 2 * $r
    $p.AddArc($x, $y, $d, $d, 180, 90)
    $p.AddArc($x + $w - $d, $y, $d, $d, 270, 90)
    $p.AddArc($x + $w - $d, $y + $h - $d, $d, $d, 0, 90)
    $p.AddArc($x, $y + $h - $d, $d, $d, 90, 90)
    $p.CloseFigure()
    return $p
}

function New-IconBitmap([int]$s) {
    $bmp = New-Object System.Drawing.Bitmap $s, $s, ([System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.SmoothingMode = 'AntiAlias'
    $g.PixelOffsetMode = 'HighQuality'
    $g.Clear([System.Drawing.Color]::Transparent)
    $k = $s / 256.0

    # Hintergrund: abgerundetes Quadrat, dunkles Petrol
    $bg = New-RoundRect (8*$k) (8*$k) (240*$k) (240*$k) (48*$k)
    $rect = New-Object System.Drawing.RectangleF (8*$k), (8*$k), (240*$k), (240*$k)
    $lg = New-Object System.Drawing.Drawing2D.LinearGradientBrush $rect, ([System.Drawing.Color]::FromArgb(255, 30, 70, 86)), ([System.Drawing.Color]::FromArgb(255, 14, 32, 42)), 90
    $g.FillPath($lg, $bg)

    # Busleitung unten: zwei Adern
    $pw = [float]([Math]::Max(1.5, 12*$k))
    $penBus = New-Object System.Drawing.Pen ([System.Drawing.Color]::FromArgb(255, 255, 176, 64)), $pw
    $g.DrawLine($penBus, [float](36*$k), [float](206*$k), [float](220*$k), [float](206*$k))
    $g.DrawLine($penBus, [float](128*$k), [float](176*$k), [float](128*$k), [float](206*$k))

    # Zaehlergehaeuse mit Ziffernanzeige
    $body = New-RoundRect (58*$k) (40*$k) (140*$k) (136*$k) (22*$k)
    $g.FillPath((New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::FromArgb(255, 236, 242, 245))), $body)
    $disp = New-RoundRect (76*$k) (62*$k) (104*$k) (44*$k) (8*$k)
    $g.FillPath((New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::FromArgb(255, 24, 52, 64))), $disp)
    if ($s -ge 32) {
        $dig = New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::FromArgb(255, 96, 220, 190))
        for ($i = 0; $i -lt 4; $i++) {
            $g.FillRectangle($dig, [float]((86 + $i * 23) * $k), [float](72*$k), [float](15*$k), [float](24*$k))
        }
    }
    # zwei Tasten
    $btn = New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::FromArgb(255, 30, 70, 86))
    $g.FillEllipse($btn, [float](92*$k), [float](124*$k), [float](26*$k), [float](26*$k))
    $g.FillEllipse($btn, [float](138*$k), [float](124*$k), [float](26*$k), [float](26*$k))
    $g.Dispose()
    return $bmp
}

$sizes = 16, 20, 24, 32, 40, 48, 64, 128, 256
$images = @()
foreach ($s in $sizes) {
    $bmp = New-IconBitmap $s
    $ms = New-Object System.IO.MemoryStream
    $bmp.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png)
    $images += , $ms.ToArray()
    $bmp.Dispose()
}

$fs = New-Object System.IO.MemoryStream
$bw = New-Object System.IO.BinaryWriter $fs
$bw.Write([UInt16]0); $bw.Write([UInt16]1); $bw.Write([UInt16]$sizes.Count)
$offset = 6 + 16 * $sizes.Count
for ($i = 0; $i -lt $sizes.Count; $i++) {
    $s = $sizes[$i]
    $b = if ($s -ge 256) { 0 } else { $s }
    $bw.Write([byte]$b); $bw.Write([byte]$b); $bw.Write([byte]0); $bw.Write([byte]0)
    $bw.Write([UInt16]1); $bw.Write([UInt16]32)
    $bw.Write([UInt32]$images[$i].Length); $bw.Write([UInt32]$offset)
    $offset += $images[$i].Length
}
foreach ($img in $images) { $bw.Write($img) }
$bw.Flush()
$full = [System.IO.Path]::GetFullPath($Out)
[System.IO.File]::WriteAllBytes($full, $fs.ToArray())
Write-Output "Icon geschrieben: $full"
