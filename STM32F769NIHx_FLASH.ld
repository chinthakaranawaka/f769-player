/* STM32F769NI: 2 MB flash, 128 kB DTCM, 384 kB SRAM1+SRAM2. */
ENTRY(Reset_Handler)

MEMORY
{
  FLASH (rx)  : ORIGIN = 0x08000000, LENGTH = 2048K
  DTCM  (rw)  : ORIGIN = 0x20000000, LENGTH = 128K
  RAM   (rwx) : ORIGIN = 0x20020000, LENGTH = 384K
}

_estack = ORIGIN(DTCM) + LENGTH(DTCM);     /* main stack at the top of DTCM */
_Min_Stack_Size = 0x2000;
_Min_Heap_Size  = 0x10000;                 /* C heap: Helix decoder state (~25 kB) */

SECTIONS
{
  .isr_vector : { . = ALIGN(4); KEEP(*(.isr_vector)) . = ALIGN(4); } > FLASH

  .text :
  {
    . = ALIGN(4);
    *(.text) *(.text*) *(.glue_7) *(.glue_7t) *(.eh_frame)
    KEEP(*(.init)) KEEP(*(.fini))
    . = ALIGN(4);
    _etext = .;
  } > FLASH

  .rodata : { . = ALIGN(4); *(.rodata) *(.rodata*) . = ALIGN(4); } > FLASH
  .ARM.extab : { *(.ARM.extab* .gnu.linkonce.armextab.*) } > FLASH
  .ARM : { __exidx_start = .; *(.ARM.exidx*) __exidx_end = .; } > FLASH
  .preinit_array : { PROVIDE_HIDDEN(__preinit_array_start = .); KEEP(*(.preinit_array*)) PROVIDE_HIDDEN(__preinit_array_end = .); } > FLASH
  .init_array : { PROVIDE_HIDDEN(__init_array_start = .); KEEP(*(SORT(.init_array.*))) KEEP(*(.init_array*)) PROVIDE_HIDDEN(__init_array_end = .); } > FLASH
  .fini_array : { PROVIDE_HIDDEN(__fini_array_start = .); KEEP(*(SORT(.fini_array.*))) KEEP(*(.fini_array*)) PROVIDE_HIDDEN(__fini_array_end = .); } > FLASH

  _sidata = LOADADDR(.data);
  .data :
  {
    . = ALIGN(4);
    _sdata = .;
    *(.data) *(.data*)
    . = ALIGN(4);
    _edata = .;
  } > RAM AT > FLASH

  .bss :
  {
    . = ALIGN(4);
    _sbss = .; __bss_start__ = _sbss;
    *(.bss) *(.bss*) *(COMMON)
    . = ALIGN(4);
    _ebss = .; __bss_end__ = _ebss;
  } > RAM

  .heap (NOLOAD) :
  {
    . = ALIGN(8);
    PROVIDE(end = .); PROVIDE(_end = .);
    . = . + _Min_Heap_Size;
    _heap_limit = .;
  } > RAM

  /* DMA buffers (audio, UART ring, SD bounce buffer): not cached, not initialised */
  .dtcm (NOLOAD) :
  {
    . = ALIGN(32);
    *(.dtcm) *(.dtcm*)
    . = ALIGN(32);
    _dtcm_end = .;
  } > DTCM
  ASSERT(_dtcm_end + _Min_Stack_Size <= _estack, "DTCM: DMA buffers leave no room for the main stack")

  .ARM.attributes 0 : { *(.ARM.attributes) }
}
