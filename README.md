# F769 MP3 Player + Internet Radio

Firmware for the **STM32F769I-DISCO** board (32F769IDISCOVERY). It plays MP3 files from the microSD card
and MP3 internet radio over an **ESP-01** Wi-Fi module. It has a full DSP chain and a touch UI built with LVGL 9.

![player](docs/shot_player.png)

## Features

| Area | What it does |
|---|---|
| **SD player** | Scans all folders (5 levels deep) for `.mp3` and `.wav` files, up to 2000 tracks, with FAT32 or exFAT. Has play/pause, next/prev, a seek bar, shuffle, repeat all/one and gapless-style auto-advance. |
| **WAV** | PCM WAV at 8, 16, 24 or 32 bits, or 32-bit float, mono or stereo, 8–96 kHz. Title and artist come from the RIFF INFO tags. |
| **File checks** | Frames are only accepted when the next frame header follows exactly one frame later, which rejects junk and false sync words. Non-MP3 files with an `.mp3` name are detected (WAV ones are played as WAV; MP4/M4A, AAC, Ogg, FLAC and WMA are skipped), and the Player screen says why a file can't play. |
| **Tags** | Reads ID3v1, ID3v2.2/2.3/2.4 (Latin-1, UTF-16 and UTF-8 text). Gets duration from the Xing/Info header or the CBR estimate. |
| **Album art** | Embedded JPEG cover (APIC). It's centre-cropped and scaled to 200×200. Progressive JPEGs and PNG covers are skipped. |
| **Internet radio** | HTTP and HTTPS through the ESP-01 or an ESP32 running ESP-AT. **MP3 and AAC/HE-AAC** Icecast/SHOUTcast streams, and **HLS** (`.m3u8`, e.g. Wowza/streamlock): master playlist → audio variant → live chunk list, AAC or MP3 in MPEG-TS or packed `.aac` segments, song titles from ID3 timed metadata. Supports ICY metadata (it shows the song title), and follows redirects and `.pls`/`.m3u` playlists. A 1 MB stream buffer with a 24 kB pre-buffer handles jitter, and it reconnects automatically. |
| **10-band EQ** | Peaking filters at 31 Hz … 16 kHz (±12 dB), a preamp and 9 presets. |
| **Effects** | Bass/treble shelves, stereo widener, ping-pong echo (50–500 ms) and a Freeverb-style reverb. |
| **Protection** | A peak limiter after the DSP, so EQ boosts never clip. Pause and track changes fade in and out without clicks. |
| **Visuals** | 32-band FFT spectrum analyser (2048-point, Hann window) with peak hold, and L/R VU meters. |
| **Settings** | Volume, EQ, effects and Wi-Fi are saved to `player.cfg` on the SD card. |

Screens: [Library](docs/shot_library.png) · [Radio](docs/shot_radio.png) · [EQ](docs/shot_eq.png) ·
[Effects](docs/shot_effects.png) · [Setup](docs/shot_setup.png)

## Hardware

* **STM32F769I-DISCO**: audio comes out of the **green headphone jack** (CN10). It plays at 32/44.1/48 kHz natively; 12/24 kHz streams are upsampled.
* **ESP-01 (ESP8266)** with the standard Espressif **AT firmware** (v1.6+ / AT 1.7 recommended). Plug it into the ESP-01 socket on the back of the board, the same socket ST's `Esp8266_IAP_Client` example uses:

| Signal | MCU pin | ESP-01 |
|---|---|---|
| UART5 TX | PC12 | RX |
| UART5 RX | PD2  | TX |
| Reset    | PJ14 | RST |

The driver auto-detects the module's baud rate (115200 / 9600 / 57600 / 74880) and then switches it to 921600 for the session (`AT+UART_CUR`, which isn't saved in the module). If your module or wiring can't handle 921600, set `esp_baud=460800` or `230400` in `player.cfg`. A 128 kbps stream needs about 16 kB/s.

* **ESP32 instead of the ESP-01 (recommended, needed for most HTTPS and HLS stations).** Use an ESP32-WROOM-32 board running Espressif's **ESP-AT** firmware: flash the module's `factory_*.bin` at address 0. Its AT port is UART1, on GPIO17 (TX) and GPIO16 (RX). Power the ESP32 from its own USB or 5 V and share GND. The firmware is the same for both modules.

| ESP-01 socket position | STM32 pin | ESP32 pin |
|---|---|---|
| TXD | PD2 (UART5 RX) | GPIO17 |
| RXD | PC12 (UART5 TX) | GPIO16 |
| RST | PJ14 | EN |
| GND | GND | GND |

* **microSD card** formatted FAT32 or exFAT.

## Build (Windows)

Requirements: **git**, **CMake ≥ 3.20**, **Ninja** (or MinGW make), the **Arm GNU Toolchain** (`arm-none-eabi-gcc`, 12 or newer) on PATH, and **STM32CubeProgrammer** for flashing.

```powershell
.\fetch_deps.ps1                              # STM32CubeF7 (HAL/BSP/FreeRTOS/FatFs), LVGL 9.2.2, Helix MP3 + AAC
cmake -S . -B build -G Ninja
cmake --build build
STM32_Programmer_CLI -c port=SWD -w build\f769_player.bin 0x08000000 -v -rst
```

On Linux or WSL (Ubuntu): `sudo apt install git cmake ninja-build gcc-arm-none-eabi binutils-arm-none-eabi libnewlib-arm-none-eabi`,
keep the project in your Linux home folder (not under `/mnt/c`), then `sh fetch_deps.sh` and the same two `cmake` commands.
`explorer.exe build` opens the output folder in Windows for flashing. A prebuilt `f769_player.bin` is attached to each release on the GitHub **Releases** page.
Flash it with the command above, or drag `f769_player.bin` onto the board's `DIS_F769NI` USB drive.

Debug messages go to the ST-LINK virtual COM port at 115200 baud: SD scan results, ESP-01 detection and errors.

## SD card

Copy the files from `sdcard/` to the root of the card, edit `player.cfg` with your Wi-Fi name and password, then
add your music anywhere on the card. You can also enter or change the Wi-Fi details on the **Setup** tab using the on-screen keyboard.

`stations.txt` has one station per line as `Name|URL`, with up to 32 stations. **Only MP3 streams play.** AAC, Ogg and Opus streams are
rejected with a message on the Radio tab. Most stations offer an MP3 URL; look for `mp3` in the stream list.

## How it works

```
 SD card ──FatFs──┐                                                       ┌─ SAI1 DMA ─ WM8994 ─ headphones
                  ├─► Helix MP3 ─► PCM ─► preamp ─► 10× EQ ─► tone ─► width ─► echo ─► reverb ─► limiter
 ESP-01 ─UART5 DMA─► AT parser ─► HTTP/ICY ─► 1 MB FIFO ─┘                                    └─► FFT / VU ─► LVGL UI
```

Three FreeRTOS tasks run at different priorities:

* **player** (highest): owns the SD card, the decoder and the DSP. It's woken by the audio DMA half/full interrupts, and each 1024-frame block lasts 23 ms.
* **radio**: Wi-Fi join, the HTTP/ICY client and the stream FIFO. It polls the UART's circular DMA ring, so the UART uses no interrupts.
* **gui**: LVGL rendering and touch input.

Memory layout: every DMA buffer (audio, UART ring, SD bounce buffer) is in DTCM, which is never cached. That means no cache-maintenance bugs.
The SDRAM holds the frame buffer, the LVGL heap, the stream FIFO, the track list and the echo/reverb delay lines. The MPU marks the SDRAM as
normal cacheable memory. The codec uses TDM slots 0+2 (`CODEC_AUDIOFRAME_SLOT_02`), which avoids the WM8994 echo problem.

| File | Purpose |
|---|---|
| `Core/main.c` | Clocks (216 MHz), MPU, caches, SD mount, task start-up |
| `Core/lv_port.c` | LVGL display (DSI/LTDC, RGB565) and touch (FT6x06) drivers |
| `App/player.c` | Decode → DSP → output pipeline, transport, track/station switching |
| `App/dsp.c` | EQ, tone, width, echo, reverb, limiter, FFT spectrum, VU |
| `App/tags.c` | ID3 tags, MP3 probe and duration, JPEG cover thumbnail |
| `App/esp_at.c`, `at_parser.c` | ESP-01 AT driver (DMA ring, `+IPD` framing, TCP/SSL) |
| `App/radio.c`, `icy.c` | Wi-Fi management, HTTP/ICY stream client, redirects and playlists |
| `App/ui.c` | All screens |
| `App/audio_out.c`, `sd_diskio.c` | WM8994/SAI output and the FatFs SD driver |
| `host/` | PC tests and the UI screenshot renderer (`host/build.sh`) |

## Testing status

* The firmware compiles and links with no warnings (arm-none-eabi-gcc 15.2): about 693 kB flash, 362 kB SRAM, 66 kB DTCM.
* **Tested on an STM32F769I-DISCO board:** SD playback of MP3 and WAV ran for 25+ minutes with no underruns, and internet radio now runs without crashing (see the SDRAM note below).
* Host unit tests pass (`host/build.sh`). They cover:
  * DSP: EQ band accuracy at 44.1 and 48 kHz, the bass shelf, the limiter ceiling, spectrum band and level accuracy, VU level, echo delay and level, reverb decay and the stereo widener.
  * Network parsing: AT-parser and ICY-parser framing under every chunk size, plus redirects, playlists and HTTP errors.
  * Text: UTF-8 cleaning of station titles and names.
* HLS tests (`host/hls_tests.c`, run by `host/build.sh` when ffmpeg is installed) use ffmpeg-made Wowza-style streams (master playlist, `chunklist_*.m3u8`, `media_*_N.ts`): AAC 44.1 kHz stereo, AAC 24 kHz mono, and MP3 in TS. They cover a simulated live server with a sliding window (the right start point, no gaps, no duplicates, and audio bytes identical to a direct demux), VOD, chunked HTTP transfer in random pieces, URL resolution, variant choice, and rejection of encrypted and fMP4 playlists. The Helix AAC output matches ffmpeg's decoder to within 0.33 LSB RMS (85 dB).
* MP3 stream tests (`host/mp3_tests.c`) cover junk recovery without sample-rate changes, non-MP3 detection and duration probing. The Helix decoder build matches ffmpeg's decode to within 0.25 LSB RMS.
* The real `ui.c` was run on a PC under AddressSanitizer for 60,000 frames of simulated radio updates, touches, drags and tab switches, with no memory errors.

## HLS and AAC notes

* **Selecting the HLS path.** A station URL ending in `.m3u8` goes straight to the HLS client (`App/hls.c`). An ordinary URL that turns out to serve an `#EXT-X-` playlist is switched to it automatically.
* **Playback.** Live streams start 3 segments behind the newest, so roughly 3 segment lengths of buffer. Segments are downloaded as fast as the link allows, and the client waits while the 1 MB stream buffer is full.
* **HTTPS.** HLS hosts such as `*.streamlock.net` need SNI, so they need an **ESP32 with current ESP-AT firmware**. The ESP-01's old AT firmware can't connect to them.
* **Not supported:** encrypted HLS (`#EXT-X-KEY`), fMP4/CMAF segments (`#EXT-X-MAP`), AAC in LATM, and HE-AAC v2 parametric stereo (those streams play in mono).
* **Decoder.** AAC decoding uses the Helix fixed-point decoder from `arduino-libhelix` (RealNetworks RPSL/RCSL licence, like the Helix MP3 decoder), with SBR (HE-AAC v1). Its ~80 kB working memory lives in SDRAM.

## Stability notes (read these if you change the hardware setup)

* **SDRAM clock.** The SDRAM runs at **72 MHz** (HCLK/3) with a faster refresh than ST's default, in `Core/sdram_f769.c`, which is a patched copy of ST's BSP driver. At ST's default 108 MHz, the board took single-bit errors in SDRAM (always 1→0, in byte lane 3) while the ESP-01 was streaming. They damaged LVGL's pointers and crashed the GUI. 72 MHz is still several times the bandwidth the display needs.
* **ESP-01 power.** The ESP-01 draws current spikes of more than 300 mA when it transmits, from the same 3.3 V supply the SDRAM uses. A **470–1000 µF capacitor plus a 100 nF ceramic** across the module's 3.3 V and GND pins is cheap insurance.
* **Memory protection.** The MPU layout matches ST's F769 examples: SDRAM is write-through cached, and the unused external-memory area is set to no access, so the CPU can't make speculative reads there. The I/O compensation cell is on.
* **Text.** All text shown on screen is cleaned into valid UTF-8 first (`App/textutil.c`), because LVGL's label code overruns memory on invalid UTF-8. The built-in fonts only cover basic Latin characters, so other characters show as gaps.
* **Crash reports.** If the CPU ever faults, the serial log shows `*** CPU FAULT` with the task name, registers and a stack dump. `arm-none-eabi-addr2line -e build/f769_player.elf <PC>` gives the source line. The `health:` line appears once a minute, and only if underruns or SD or decode errors have occurred.

## Tuning notes

* **Dropouts on radio**: lower `esp_baud`, or check the Wi-Fi signal. The Radio tab shows the buffer level.
* **HTTPS stations**: the ESP8266's TLS works with most servers but not all. Prefer the `http://` URL when a station offers one.
* **CPU headroom**: the DSP and decoder use about 25–35 % of the 216 MHz core with every effect on.
