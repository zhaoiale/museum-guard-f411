Add-Type -AssemblyName System.Drawing

$size = 8
$bmpW = 6; $bmpH = 9

function Render-Glyph([char]$ch, [int]$fs) {
    $bmp = New-Object System.Drawing.Bitmap $bmpW, $bmpH
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.Clear([System.Drawing.Color]::Black)
    $g.TextRenderingHint = [System.Drawing.Text.TextRenderingHint]::SingleBitPerPixelGridFit
    $f = New-Object System.Drawing.Font('Consolas', $fs, [System.Drawing.FontStyle]::Regular, [System.Drawing.GraphicsUnit]::Pixel)
    $b = New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::White)
    $g.DrawString([string]$ch, $f, $b, -1, -2)
    $cols = @()
    for ($x = 0; $x -lt $bmpW; $x++) {
        $v = 0
        for ($y = 0; $y -lt $bmpH - 1; $y++) {
            if ($bmp.GetPixel($x, $y).R -gt 96) { $v = $v -bor (1 -shl $y) }
        }
        $cols += $v
    }
    $g.Dispose(); $bmp.Dispose()
    return $cols
}

# preview: print A, g, 0 as 6x8 grids
foreach ($ch in @('A','g','0','#')) {
    $c = Render-Glyph $ch $size
    Write-Output ("char '" + $ch + "' = " + ($c -join ','))
    for ($y = 0; $y -lt 8; $y++) {
        $row = ''
        for ($x = 0; $x -lt 6; $x++) {
            if (($c[$x] -shr $y) -band 1) { $row += '#' } else { $row += '.' }
        }
        Write-Output $row
    }
    Write-Output ''
}
