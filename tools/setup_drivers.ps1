# 拉取第三方库（HAL / CMSIS / FreeRTOS）到本工程
# 用法：powershell -ExecutionPolicy Bypass -File tools\setup_drivers.ps1 [-CubeRepo <CubeF4 路径>]
param(
    [string]$CubeRepo = "C:\Users\zjl\STM32Cube\Repository\STM32Cube_FW_F4_V1.28.3"
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

if (-not (Test-Path $CubeRepo)) {
    throw "找不到 STM32Cube F4 固件包：$CubeRepo（可在 CubeMX 的 INSTALL/REMOVE 中安装 STM32Cube MCU Package for STM32F4）"
}

function CopyTree($from, $to) {
    New-Item -ItemType Directory -Force -Path $to | Out-Null
    Copy-Item -Path (Join-Path $from '*') -Destination $to -Recurse -Force
}

# CMSIS
CopyTree "$CubeRepo\Drivers\CMSIS\Include" "$root\Drivers\CMSIS\Include"
CopyTree "$CubeRepo\Drivers\CMSIS\Device\ST\STM32F4xx\Include" "$root\Drivers\CMSIS\Device\ST\STM32F4xx\Include"

# HAL：头文件全量 + 本工程用到的源文件
CopyTree "$CubeRepo\Drivers\STM32F4xx_HAL_Driver\Inc" "$root\Drivers\STM32F4xx_HAL_Driver\Inc"
$halSrc = @(
    "stm32f4xx_hal.c","stm32f4xx_hal_cortex.c","stm32f4xx_hal_rcc.c","stm32f4xx_hal_rcc_ex.c",
    "stm32f4xx_hal_gpio.c","stm32f4xx_hal_dma.c","stm32f4xx_hal_dma_ex.c",
    "stm32f4xx_hal_i2c.c","stm32f4xx_hal_i2c_ex.c","stm32f4xx_hal_uart.c","stm32f4xx_hal_usart.c",
    "stm32f4xx_hal_tim.c","stm32f4xx_hal_tim_ex.c","stm32f4xx_hal_flash.c","stm32f4xx_hal_flash_ex.c",
    "stm32f4xx_hal_pwr.c","stm32f4xx_hal_pwr_ex.c","stm32f4xx_hal_rtc.c","stm32f4xx_hal_rtc_ex.c",
    "stm32f4xx_hal_exti.c"
)
New-Item -ItemType Directory -Force -Path "$root\Drivers\STM32F4xx_HAL_Driver\Src" | Out-Null
foreach ($f in $halSrc) {
    Copy-Item "$CubeRepo\Drivers\STM32F4xx_HAL_Driver\Src\$f" "$root\Drivers\STM32F4xx_HAL_Driver\Src\$f" -Force
}

# FreeRTOS（内核 + GCC Cortex-M4F 端口 + heap_4）
$rtosSrc = "$CubeRepo\Middlewares\Third_Party\FreeRTOS\Source"
CopyTree "$rtosSrc\include" "$root\Middlewares\Third_Party\FreeRTOS\Source\include"
CopyTree "$rtosSrc\portable\GCC\ARM_CM4F" "$root\Middlewares\Third_Party\FreeRTOS\Source\portable\GCC\ARM_CM4F"
CopyTree "$rtosSrc\portable\MemMang" "$root\Middlewares\Third_Party\FreeRTOS\Source\portable\MemMang"
foreach ($f in @("tasks.c","queue.c","list.c","timers.c","event_groups.c","stream_buffer.c")) {
    Copy-Item "$rtosSrc\$f" "$root\Middlewares\Third_Party\FreeRTOS\Source\$f" -Force
}

Write-Host "第三方库已就位，可直接用 Keil 打开 MDK-ARM\MuseumGuard.uvprojx 编译。"
