# Downloads the third-party code into .\deps (Windows PowerShell, needs git).
$ErrorActionPreference = "Stop"
Set-Location $PSScriptRoot
New-Item -ItemType Directory -Force deps | Out-Null
Set-Location deps
if (-not (Test-Path lvgl))         { git clone --depth 1 --branch v9.2.2 https://github.com/lvgl/lvgl.git }
if (-not (Test-Path libhelix-mp3)) { git clone --depth 1 https://github.com/ultraembedded/libhelix-mp3.git }
if (-not (Test-Path arduino-libhelix)) { git clone --depth 1 https://github.com/pschatzmann/arduino-libhelix.git }
if (-not (Test-Path STM32CubeF7)) {
  git clone --depth 1 --filter=blob:none --sparse https://github.com/STMicroelectronics/STM32CubeF7.git
  Set-Location STM32CubeF7
  git sparse-checkout set --skip-checks Drivers Utilities/Fonts Middlewares/Third_Party/FreeRTOS Middlewares/Third_Party/FatFs
  git submodule update --init --depth 1 Drivers/STM32F7xx_HAL_Driver Drivers/CMSIS/Device/ST/STM32F7xx Drivers/BSP/STM32F769I-Discovery Middlewares/Third_Party/FreeRTOS Middlewares/Third_Party/FatFs
  foreach ($c in "wm8994","otm8009a","nt35510","ft6x06","adv7533","Common") { git submodule update --init --depth 1 "Drivers/BSP/Components/$c" }
  Set-Location ..
}
Write-Host "Dependencies ready in deps\"
