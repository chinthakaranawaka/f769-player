#!/bin/sh
# Downloads the third-party code into ./deps (Linux / macOS / WSL, needs git).
set -e
cd "$(dirname "$0")"; mkdir -p deps; cd deps
[ -d lvgl ]         || git clone --depth 1 --branch v9.2.2 https://github.com/lvgl/lvgl.git
[ -d libhelix-mp3 ] || git clone --depth 1 https://github.com/ultraembedded/libhelix-mp3.git
[ -d arduino-libhelix ] || git clone --depth 1 https://github.com/pschatzmann/arduino-libhelix.git
if [ ! -d STM32CubeF7 ]; then
  git clone --depth 1 --filter=blob:none --sparse https://github.com/STMicroelectronics/STM32CubeF7.git
  cd STM32CubeF7
  git sparse-checkout set --skip-checks Drivers Utilities/Fonts Middlewares/Third_Party/FreeRTOS Middlewares/Third_Party/FatFs
  git submodule update --init --depth 1 Drivers/STM32F7xx_HAL_Driver Drivers/CMSIS/Device/ST/STM32F7xx Drivers/BSP/STM32F769I-Discovery \
    Middlewares/Third_Party/FreeRTOS Middlewares/Third_Party/FatFs
  for c in wm8994 otm8009a nt35510 ft6x06 adv7533 Common; do git submodule update --init --depth 1 Drivers/BSP/Components/$c; done
fi
echo "Dependencies ready in deps/"
