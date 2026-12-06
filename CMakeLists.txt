cmake_minimum_required(VERSION 3.20)
if(NOT CMAKE_TOOLCHAIN_FILE)
  set(CMAKE_TOOLCHAIN_FILE ${CMAKE_CURRENT_SOURCE_DIR}/cmake/arm-none-eabi.cmake)
endif()
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
project(f769_player C ASM)

# Third-party sources (fetch_deps.ps1 / fetch_deps.sh put them in ./deps)
set(CUBE_F7 ${CMAKE_SOURCE_DIR}/deps/STM32CubeF7  CACHE PATH "STM32CubeF7 firmware package")
set(LVGL    ${CMAKE_SOURCE_DIR}/deps/lvgl         CACHE PATH "LVGL 9.2")
set(HELIX   ${CMAKE_SOURCE_DIR}/deps/libhelix-mp3 CACHE PATH "Helix fixed-point MP3 decoder")
set(HELIX_AAC ${CMAKE_SOURCE_DIR}/deps/arduino-libhelix/src CACHE PATH "Helix fixed-point AAC decoder (from arduino-libhelix)")
foreach(d ${CUBE_F7}/Drivers/STM32F7xx_HAL_Driver/Src ${LVGL}/src ${HELIX}/real ${HELIX_AAC}/libhelix-aac)
  if(NOT EXISTS ${d})
    message(FATAL_ERROR "Missing ${d} - run fetch_deps first (see README.md)")
  endif()
endforeach()

set(HAL  ${CUBE_F7}/Drivers/STM32F7xx_HAL_Driver)
set(DEV  ${CUBE_F7}/Drivers/CMSIS/Device/ST/STM32F7xx)
set(BSP  ${CUBE_F7}/Drivers/BSP)
set(RTOS ${CUBE_F7}/Middlewares/Third_Party/FreeRTOS/Source)
set(FAT  ${CUBE_F7}/Middlewares/Third_Party/FatFs/src)

set(CPU -mcpu=cortex-m7 -mthumb -mfpu=fpv5-d16 -mfloat-abi=hard)
add_compile_options(${CPU} -ffunction-sections -fdata-sections -fno-common -fsingle-precision-constant)
add_compile_definitions(STM32F769xx USE_HAL_DRIVER USE_STM32F769I_DISCO LV_CONF_INCLUDE_SIMPLE)
set(CMAKE_C_FLAGS_RELEASE "-O2 -g")
set(CMAKE_C_FLAGS_DEBUG   "-Og -g3")
set(CMAKE_C_STANDARD 11)

include_directories(
  Core App
  ${CUBE_F7}/Drivers/CMSIS/Include ${DEV}/Include ${HAL}/Inc
  ${BSP}/STM32F769I-Discovery ${BSP}/Components/Common
  ${RTOS}/include ${RTOS}/portable/GCC/ARM_CM7/r0p1
  ${FAT} ${HELIX}/pub ${HELIX}/real ${LVGL} ${LVGL}/src/libs/tjpgd)

# ---- vendor code (warnings off: not ours to fix) ----
file(GLOB HAL_SRC ${HAL}/Src/stm32f7xx_hal*.c)
list(FILTER HAL_SRC EXCLUDE REGEX "_template\\.c$")
list(APPEND HAL_SRC ${HAL}/Src/stm32f7xx_ll_fmc.c ${HAL}/Src/stm32f7xx_ll_sdmmc.c ${HAL}/Src/stm32f7xx_ll_usb.c)
add_library(vendor OBJECT
  ${HAL_SRC}
  ${DEV}/Source/Templates/system_stm32f7xx.c
  ${BSP}/STM32F769I-Discovery/stm32f769i_discovery.c
  ${BSP}/STM32F769I-Discovery/stm32f769i_discovery_audio.c
  ${BSP}/STM32F769I-Discovery/stm32f769i_discovery_lcd.c
  ${BSP}/STM32F769I-Discovery/stm32f769i_discovery_sd.c
  ${BSP}/STM32F769I-Discovery/stm32f769i_discovery_ts.c
  ${BSP}/Components/wm8994/wm8994.c ${BSP}/Components/otm8009a/otm8009a.c ${BSP}/Components/nt35510/nt35510.c
  ${BSP}/Components/ft6x06/ft6x06.c ${BSP}/Components/adv7533/adv7533.c
  ${RTOS}/tasks.c ${RTOS}/queue.c ${RTOS}/list.c
  ${RTOS}/portable/GCC/ARM_CM7/r0p1/port.c ${RTOS}/portable/MemMang/heap_4.c
  ${FAT}/ff.c ${FAT}/diskio.c ${FAT}/ff_gen_drv.c ${FAT}/option/ccsbcs.c)
target_compile_options(vendor PRIVATE -w)

file(GLOB HELIX_SRC ${HELIX}/mp3dec.c ${HELIX}/mp3tabs.c ${HELIX}/real/*.c)
add_library(helix OBJECT ${HELIX_SRC})
# helix_port.h replaces real/assembly.h (which has no Cortex-M / GCC C fallback)
target_compile_options(helix PRIVATE -w -O3 -include ${CMAKE_SOURCE_DIR}/App/helix_port.h)

# Helix AAC (LC + HE-AAC/SBR); generic C build selected with ESP_PLATFORM; SBR is enabled in ConfigHelix.h
file(GLOB HELIX_AAC_SRC ${HELIX_AAC}/libhelix-aac/*.c)
add_library(helix_aac OBJECT ${HELIX_AAC_SRC})
target_include_directories(helix_aac BEFORE PRIVATE ${HELIX_AAC} ${HELIX_AAC}/libhelix-aac)
target_compile_definitions(helix_aac PRIVATE ESP_PLATFORM USE_DEFAULT_STDLIB)
target_compile_options(helix_aac PRIVATE -w -O3)

file(GLOB_RECURSE LVGL_SRC ${LVGL}/src/*.c)
add_library(lvgl OBJECT ${LVGL_SRC})
target_compile_options(lvgl PRIVATE -w)

# ---- application ----
add_executable(${PROJECT_NAME}
  ${DEV}/Source/Templates/gcc/startup_stm32f769xx.s
  Core/main.c Core/stm32f7xx_it.c Core/lv_port.c Core/syscalls.c Core/sdram_f769.c
  App/player.c App/audio_out.c App/dsp.c App/tags.c App/library.c App/config.c App/sd_diskio.c
  App/esp_at.c App/at_parser.c App/radio.c App/icy.c App/ui.c App/textutil.c App/hls.c App/ts_demux.c
  $<TARGET_OBJECTS:vendor> $<TARGET_OBJECTS:helix> $<TARGET_OBJECTS:helix_aac> $<TARGET_OBJECTS:lvgl>)
target_compile_options(${PROJECT_NAME} PRIVATE -Wall -Wextra -Wno-unused-parameter)
# hot audio paths: decoder (above) and DSP get -O3
set_source_files_properties(App/dsp.c PROPERTIES COMPILE_OPTIONS "-O3")
set_source_files_properties(App/player.c PROPERTIES INCLUDE_DIRECTORIES "${HELIX_AAC}/libhelix-aac")
set_target_properties(${PROJECT_NAME} PROPERTIES SUFFIX ".elf")
target_link_options(${PROJECT_NAME} PRIVATE ${CPU}
  -T${CMAKE_SOURCE_DIR}/STM32F769NIHx_FLASH.ld --specs=nano.specs
  -Wl,--gc-sections -Wl,--no-warn-rwx-segments -Wl,-Map=${PROJECT_NAME}.map -Wl,--print-memory-usage)
target_link_libraries(${PROJECT_NAME} PRIVATE m)

add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
  COMMAND ${CMAKE_OBJCOPY} -O binary ${PROJECT_NAME}.elf ${PROJECT_NAME}.bin
  COMMAND ${CMAKE_OBJCOPY} -O ihex   ${PROJECT_NAME}.elf ${PROJECT_NAME}.hex
  COMMAND ${CMAKE_SIZE} ${PROJECT_NAME}.elf)
