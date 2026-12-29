# Draws app.ico. Only needed to change the icon: powershell -File make_icon.ps1
Add-Type -AssemblyName System.Drawing
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
function RoundRect([double]$x, [double]$y, [double]$w, [double]$h, [double]$r) {
    $p = New-Object Drawing.Drawing2D.GraphicsPath; $d = 2 * $r
    $p.AddArc($x, $y, $d, $d, 180, 90); $p.AddArc($x + $w - $d, $y, $d, $d, 270, 90)
    $p.AddArc($x + $w - $d, $y + $h - $d, $d, $d, 0, 90); $p.AddArc($x, $y + $h - $d, $d, $d, 90, 90)
    $p.CloseFigure(); $p
}
# A chip (the ECU) with the letter K. Coordinates are for a 256 px canvas.
function Draw([int]$size) {
    $big = New-Object Drawing.Bitmap 1024, 1024
    $g = [Drawing.Graphics]::FromImage($big); $g.SmoothingMode = 'AntiAlias'; $g.ScaleTransform(4, 4)
    $rect = New-Object Drawing.RectangleF 0, 0, 256, 256
    $bg = New-Object Drawing.Drawing2D.LinearGradientBrush $rect, ([Drawing.Color]::FromArgb(74, 140, 255)), ([Drawing.Color]::FromArgb(29, 78, 200)), 60
    $g.FillPath($bg, (RoundRect 6 6 244 244 54))
    $white = [Drawing.Brushes]::White
    if ($size -ge 32) {
        $pen = New-Object Drawing.Pen ([Drawing.Color]::White), 14
        $g.DrawPath($pen, (RoundRect 66 66 124 124 20))
        foreach ($o in 94, 128, 162) {
            $g.FillPath($white, (RoundRect ($o - 7) 36 14 30 5)); $g.FillPath($white, (RoundRect ($o - 7) 190 14 30 5))
            $g.FillPath($white, (RoundRect 36 ($o - 7) 30 14 5)); $g.FillPath($white, (RoundRect 190 ($o - 7) 30 14 5))
        }
        $s = 1.0
    } else { $s = 2.2 }  # small sizes: the letter only
    $k = New-Object Drawing.Pen ([Drawing.Color]::White), (17 * $s)
    foreach ($l in (-21, -36, -21, 36), (-21, 8, 24, -36), (-5, -8, 26, 36)) {
        $q = $l | ForEach-Object { 128 + $s * $_ }
        $g.DrawLine($k, [single]$q[0], [single]$q[1], [single]$q[2], [single]$q[3])
    }
    $b = New-Object Drawing.Bitmap $size, $size
    $h = [Drawing.Graphics]::FromImage($b); $h.InterpolationMode = 'HighQualityBicubic'; $h.PixelOffsetMode = 'HighQuality'
    $h.DrawImage($big, (New-Object Drawing.Rectangle 0, 0, $size, $size))
    $m = New-Object IO.MemoryStream; $b.Save($m, [Drawing.Imaging.ImageFormat]::Png)
    $big.Dispose(); $b.Dispose()
    , $m.ToArray()
}
$sizes = 16, 20, 24, 32, 40, 48, 64, 128, 256
$png = $sizes | ForEach-Object { , (Draw $_) }
$out = New-Object IO.MemoryStream; $w = New-Object IO.BinaryWriter $out
$w.Write([uint16]0); $w.Write([uint16]1); $w.Write([uint16]$sizes.Count)
$at = 6 + 16 * $sizes.Count
for ($i = 0; $i -lt $sizes.Count; $i++) {
    $n = [byte]($sizes[$i] % 256)
    $w.Write($n); $w.Write($n); $w.Write([uint16]0); $w.Write([uint16]1); $w.Write([uint16]32); $w.Write([uint32]$png[$i].Length); $w.Write([uint32]$at)
    $at += $png[$i].Length
}
foreach ($p in $png) { $w.Write([byte[]]$p) }
[IO.File]::WriteAllBytes((Join-Path $here 'app.ico'), $out.ToArray())
