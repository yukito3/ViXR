# ViXR のマルチサイズアイコン res\app.ico を生成する
#   powershell -ExecutionPolicy Bypass -File tools\make-icon.ps1
param(
    [string]$Out = (Join-Path (Split-Path $PSScriptRoot -Parent) 'res\app.ico')
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing

function New-RoundRectPath([float]$x, [float]$y, [float]$w, [float]$h, [float]$r) {
    $p = New-Object System.Drawing.Drawing2D.GraphicsPath
    if ($r -lt 0.5) {
        $p.AddRectangle((New-Object System.Drawing.RectangleF($x, $y, $w, $h)))
    } else {
        $d = [Math]::Min(2.0 * $r, [Math]::Min($w, $h))
        $p.AddArc($x, $y, $d, $d, 180, 90)
        $p.AddArc($x + $w - $d, $y, $d, $d, 270, 90)
        $p.AddArc($x + $w - $d, $y + $h - $d, $d, $d, 0, 90)
        $p.AddArc($x, $y + $h - $d, $d, $d, 90, 90)
        $p.CloseFigure()
    }
    return $p
}

function New-Color([int]$r, [int]$g, [int]$b, [int]$a = 255) {
    return [System.Drawing.Color]::FromArgb($a, $r, $g, $b)
}

function New-IconBitmap([int]$size) {
    $bmp = New-Object System.Drawing.Bitmap($size, $size, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::AntiAlias
    $g.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
    $g.CompositingQuality = [System.Drawing.Drawing2D.CompositingQuality]::HighQuality
    $g.Clear([System.Drawing.Color]::Transparent)

    $s = [float]($size / 256.0)
    $inset = if ($size -ge 32) { [float]([Math]::Max(1.0, 8.0 * $s)) } else { [float]0.0 }
    $tw = [float]($size - 2.0 * $inset)
    $tr = if ($size -ge 40) { [float](54.0 * $s) } else { [float]($size * 0.22) }

    # 1) Dark rounded tile background
    $tilePath = New-RoundRectPath $inset $inset $tw $tw $tr
    $bgRect = New-Object System.Drawing.RectangleF($inset, $inset, $tw, $tw)
    $bgBrush = New-Object System.Drawing.Drawing2D.LinearGradientBrush(
        $bgRect, (New-Color 0x1E 0x22 0x35), (New-Color 0x09 0x0B 0x12), 45.0)
    $g.FillPath($bgBrush, $tilePath)

    # Subtle accent rim
    $rimW = [float]([Math]::Max(1.2, 4.0 * $s))
    $rimPath = New-RoundRectPath ($inset + $rimW / 2.0) ($inset + $rimW / 2.0) ($tw - $rimW) ($tw - $rimW) ([Math]::Max(0.0, $tr - $rimW / 2.0))
    $rimBrush = New-Object System.Drawing.Drawing2D.LinearGradientBrush(
        $bgRect, (New-Color 0x8B 0x5C 0xF6 210), (New-Color 0x22 0xD3 0xEE 210), 45.0)
    $rimPen = New-Object System.Drawing.Pen($rimBrush, $rimW)
    $g.DrawPath($rimPen, $rimPath)

    # 2) Stacked catalog card behind (gives catalog+slide identity)
    if ($size -ge 24) {
        $backPath = New-RoundRectPath (42.0 * $s) (36.0 * $s) (152.0 * $s) (122.0 * $s) (18.0 * $s)
        $backBrush = New-Object System.Drawing.SolidBrush((New-Color 0x8B 0x5C 0xF6 72))
        $g.FillPath($backBrush, $backPath)
        $backPen = New-Object System.Drawing.Pen((New-Color 0xA7 0x8B 0xFA 140), [float]([Math]::Max(1.0, 2.5 * $s)))
        $g.DrawPath($backPen, $backPath)
        $backPen.Dispose()
        $backBrush.Dispose()
        $backPath.Dispose()
    }

    # 3) Main gradient photo/slide frame
    $fx = if ($size -ge 24) { [float](50.0 * $s) } else { [float]($size * 0.16) }
    $fy = if ($size -ge 24) { [float](64.0 * $s) } else { [float]($size * 0.20) }
    $fw = if ($size -ge 24) { [float](164.0 * $s) } else { [float]($size * 0.68) }
    $fh = if ($size -ge 24) { [float](132.0 * $s) } else { [float]($size * 0.60) }
    $fr = if ($size -ge 32) { [float](20.0 * $s) } else { [float]($size * 0.12) }

    if ($size -ge 40) {
        $shPath = New-RoundRectPath $fx ($fy + 8.0 * $s) $fw $fh $fr
        $shBrush = New-Object System.Drawing.SolidBrush((New-Color 0x00 0x00 0x00 130))
        $g.FillPath($shBrush, $shPath)
        $shBrush.Dispose()
        $shPath.Dispose()
    }

    $framePath = New-RoundRectPath $fx $fy $fw $fh $fr
    $frameRect = New-Object System.Drawing.RectangleF($fx, $fy, $fw, $fh)
    $frameBrush = New-Object System.Drawing.Drawing2D.LinearGradientBrush(
        $frameRect, (New-Color 0x8B 0x5C 0xF6), (New-Color 0x22 0xD3 0xEE), 38.0)
    $g.FillPath($frameBrush, $framePath)

    # 4) Mountain & Sun picture glyph inside frame (clipped to frame)
    $g.SetClip($framePath)
    $mtn1 = [System.Drawing.PointF[]]@(
        (New-Object System.Drawing.PointF(($fx - 4.0 * $s), ($fy + $fh + 4.0 * $s))),
        (New-Object System.Drawing.PointF(($fx + $fw * 0.36), ($fy + $fh * 0.42))),
        (New-Object System.Drawing.PointF(($fx + $fw * 0.72), ($fy + $fh + 4.0 * $s)))
    )
    $mtn2 = [System.Drawing.PointF[]]@(
        (New-Object System.Drawing.PointF(($fx + $fw * 0.40), ($fy + $fh + 4.0 * $s))),
        (New-Object System.Drawing.PointF(($fx + $fw * 0.72), ($fy + $fh * 0.56))),
        (New-Object System.Drawing.PointF(($fx + $fw + 4.0 * $s), ($fy + $fh + 4.0 * $s)))
    )
    $whiteSoft = New-Object System.Drawing.SolidBrush((New-Color 0xFF 0xFF 0xFF 235))
    $whiteMid  = New-Object System.Drawing.SolidBrush((New-Color 0xE0 0xF2 0xFE 190))
    $g.FillPolygon($whiteMid, $mtn2)
    $g.FillPolygon($whiteSoft, $mtn1)

    # Sun circle
    $sunR = [float]([Math]::Max(1.5, $fw * 0.105))
    $sunX = [float]($fx + $fw * 0.72 - $sunR)
    $sunY = [float]($fy + $fh * 0.25 - $sunR)
    $g.FillEllipse($whiteSoft, $sunX, $sunY, $sunR * 2.0, $sunR * 2.0)
    $g.ResetClip()

    # 5) Catalog 3-dot indicator bar at bottom-left on larger icons
    if ($size -ge 40) {
        $dotY = [float](208.0 * $s)
        $dotR = [float](7.0 * $s)
        $colors = @(
            (New-Color 0x8B 0x5C 0xF6 230),
            (New-Color 0x58 0x98 0xF2 230),
            (New-Color 0x22 0xD3 0xEE 230)
        )
        for ($i = 0; $i -lt 3; $i++) {
            $b = New-Object System.Drawing.SolidBrush($colors[$i])
            $g.FillEllipse($b, [float]((62.0 + $i * 26.0) * $s), $dotY, $dotR * 2.0, $dotR * 2.0)
            $b.Dispose()
        }
    }

    $whiteSoft.Dispose()
    $whiteMid.Dispose()
    $frameBrush.Dispose()
    $framePath.Dispose()
    $rimPen.Dispose()
    $rimBrush.Dispose()
    $rimPath.Dispose()
    $bgBrush.Dispose()
    $tilePath.Dispose()
    $g.Dispose()
    return $bmp
}

function Get-PngBytes([System.Drawing.Bitmap]$bmp) {
    $ms = New-Object System.IO.MemoryStream
    $bmp.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png)
    $arr = $ms.ToArray()
    $ms.Dispose()
    return ,$arr
}

function Get-DibBytes([System.Drawing.Bitmap]$bmp) {
    $w = $bmp.Width
    $h = $bmp.Height
    $rect = New-Object System.Drawing.Rectangle(0, 0, $w, $h)
    $data = $bmp.LockBits($rect, [System.Drawing.Imaging.ImageLockMode]::ReadOnly, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $stride = $data.Stride
    $raw = New-Object byte[] ($stride * $h)
    [Runtime.InteropServices.Marshal]::Copy($data.Scan0, $raw, 0, $raw.Length)
    $bmp.UnlockBits($data)

    $maskStride = [int][Math]::Ceiling($w / 32.0) * 4
    $ms = New-Object System.IO.MemoryStream
    $bw = New-Object System.IO.BinaryWriter($ms)
    $bw.Write([uint32]40)
    $bw.Write([int32]$w)
    $bw.Write([int32](2 * $h))
    $bw.Write([uint16]1)
    $bw.Write([uint16]32)
    $bw.Write([uint32]0)
    $bw.Write([uint32]($w * $h * 4 + $maskStride * $h))
    $bw.Write([int32]0)
    $bw.Write([int32]0)
    $bw.Write([uint32]0)
    $bw.Write([uint32]0)
    for ($y = $h - 1; $y -ge 0; $y--) {
        $bw.Write($raw, $y * $stride, $w * 4)
    }
    for ($y = $h - 1; $y -ge 0; $y--) {
        $row = New-Object byte[] $maskStride
        for ($x = 0; $x -lt $w; $x++) {
            if ($raw[$y * $stride + $x * 4 + 3] -eq 0) {
                $row[$x -shr 3] = $row[$x -shr 3] -bor (0x80 -shr ($x -band 7))
            }
        }
        $bw.Write($row)
    }
    $bw.Flush()
    $arr = $ms.ToArray()
    $bw.Dispose()
    $ms.Dispose()
    return ,$arr
}

$sizes = @(16, 20, 24, 32, 40, 48, 64, 96, 128, 256)
$entries = @()
foreach ($sz in $sizes) {
    $bmp = New-IconBitmap $sz
    $bytes = if ($sz -le 48) { Get-DibBytes $bmp } else { Get-PngBytes $bmp }
    $bmp.Dispose()
    $entries += [pscustomobject]@{ Size = $sz; Bytes = $bytes }
}

$outFull = [IO.Path]::GetFullPath($Out)
$outDir = Split-Path $outFull -Parent
if (-not (Test-Path $outDir)) { New-Item -ItemType Directory -Force $outDir | Out-Null }

$fs = [IO.File]::Create($outFull)
try {
    $bw = New-Object System.IO.BinaryWriter($fs)
    $bw.Write([uint16]0)
    $bw.Write([uint16]1)
    $bw.Write([uint16]$entries.Count)
    $offset = 6 + 16 * $entries.Count
    foreach ($e in $entries) {
        $dim = if ($e.Size -ge 256) { 0 } else { $e.Size }
        $bw.Write([byte]$dim)
        $bw.Write([byte]$dim)
        $bw.Write([byte]0)
        $bw.Write([byte]0)
        $bw.Write([uint16]1)
        $bw.Write([uint16]32)
        $bw.Write([uint32]$e.Bytes.Length)
        $bw.Write([uint32]$offset)
        $offset += $e.Bytes.Length
    }
    foreach ($e in $entries) {
        $bw.Write($e.Bytes)
    }
    $bw.Flush()
} finally {
    $fs.Dispose()
}
"Generated $outFull ($((Get-Item $outFull).Length) bytes, sizes: $($sizes -join ', '))"
