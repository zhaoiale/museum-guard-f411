# 串口日志记录器
# 用法：
#   powershell -ExecutionPolicy Bypass -File tools\record_serial.ps1 -Port COM5
#   powershell ... -Port COM5 -Baud 115200 -DurationMin 30 -Note "敲击标定"
# 输出：data\sessions\<时间戳>_<Note>.log，每行前缀 PC 时间 HH:mm:ss.fff

param(
    [string]$Port,
    [int]$Baud = 115200,
    [int]$DurationMin = 0,
    [string]$Note = "record"
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$sessionDir = Join-Path $root 'data\sessions'
if (-not (Test-Path $sessionDir)) { New-Item -ItemType Directory -Force $sessionDir | Out-Null }

if (-not $Port) {
    $ports = [System.IO.Ports.SerialPort]::GetPortNames()
    if ($ports.Count -eq 0) {
        Write-Host "没有检测到串口，先插 USB-TTL 再看设备管理器。" -ForegroundColor Red
        exit 1
    }
    Write-Host ("可用串口: " + ($ports -join ', '))
    $Port = $ports[$ports.Count - 1]
    Write-Host "未指定 -Port，默认使用 $Port"
}

$stamp = Get-Date -Format 'yyyyMMdd_HHmm'
$safeNote = ($Note -replace '[^\w\u4e00-\u9fa5\-]', '_')
$file = Join-Path $sessionDir ("{0}_{1}.log" -f $stamp, $safeNote)

$sp = New-Object System.IO.Ports.SerialPort $Port, $Baud, 'None', 8, 'One'
$sp.NewLine = "`n"
$sp.ReadTimeout = 2000
$sp.DtrEnable = $true
$sp.RtsEnable = $true

try {
    $sp.Open()
    Write-Host "记录中 -> $file  (Ctrl+C 停止)" -ForegroundColor Green
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    while ($true) {
        if ($DurationMin -gt 0 -and $sw.Elapsed.TotalMinutes -ge $DurationMin) { break }
        try {
            $line = $sp.ReadLine()
        } catch [System.TimeoutException] {
            continue
        }
        $ts = Get-Date -Format 'HH:mm:ss.fff'
        Add-Content -Path $file -Value ("{0}|{1}" -f $ts, $line.TrimEnd()) -Encoding UTF8
    }
    Write-Host "到时结束：$file" -ForegroundColor Yellow
}
finally {
    if ($sp.IsOpen) { $sp.Close() }
    $sp.Dispose()
    Write-Host "已保存：$file"
}
