/* Link a position-independent helper with no OS-specific imports or writable
   globals. A generated .s must be sufficient to reproduce the executable. */
ENTRY(native_op)
SECTIONS {
    . = 0;
    .text : { *(.text.entry) *(.text .text.*) *(.rodata .rodata.*) }
    .data : { *(.data .data.* .bss .bss.* COMMON) }
    /DISCARD/ : { *(.eh_frame*) *(.comment) *(.note*) }
}
ASSERT(native_op == 0, "native_op must start the runtime")
ASSERT(SIZEOF(.data) == 0, "runtime cannot contain writable globals")
