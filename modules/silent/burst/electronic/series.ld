/* Bound the per-series state and preserve the 32-byte reset span alignment. */
SECTIONS
{
  .text : { *(.text .text.* .glue_7 .glue_7t) }
  .rodata : { *(.rodata .rodata.*) }
  .keep : { *(.keep) }
  .data : { take_data0 = .; *(.data .data.*) . = ALIGN(4); take_data1 = .; }
  .bss : { . = ALIGN(64); take_bss0 = .; *(.bss .bss.*) *(COMMON) . = ALIGN(32); take_bss1 = .; }
}
