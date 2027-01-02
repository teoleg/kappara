/*
 * uts/virt/linker.ld -- QEMU `virt` machine kernel image layout
 *
 * Memory layout differs from Pi 3:
 *
 *   0x00000000   flash / boot ROM (read-only, ignored)
 *   0x08000000   peripherals (GIC, PL011, virtio-mmio)
 *   0x40000000   start of usable RAM
 *
 * QEMU `-kernel` loads the image at RAM_BASE + text_offset, which the header
 * in boot.S gives as 2 MB.  The device tree of QEMU needs 1 MB, and for an ELF
 * file QEMU puts it at the start of memory if it fits there (uts/virt/fdt.c).
 *
 * Same kallsyms-after-BSS shape as the Pi 3 linker so the two-pass
 * link works identically.
 */

ENTRY(_start)

SECTIONS
{
	. = 0x40200000;
	__kernel_start = .;

	.text : {
		KEEP(*(.text.boot))
		*(.text*)
	}

	.rodata : ALIGN(8) {
		*(.rodata*)
	}

	/* Two lists for ftrace (uts/os/core/ftrace.c).  The compiler's: where the three
	 * empty instructions of each function begin.  And that of ftrace.h: where the one of
	 * each event is, and where its jump goes. */
	.ftrace : ALIGN(8) {
		ftrace_places = .;
		KEEP(*(__patchable_function_entries))
		ftrace_places_end = .;
		event_places = .;
		KEEP(*(.ftrace_events))
		event_places_end = .;
	}

	/* From a page of its own: the PE header in boot.S gives what is
	 * written, from here to the end, a section of its own. */
	.data : ALIGN(4096) {
		__data_start = .;
		*(.data*)
	}

	. = ALIGN(8);
	__bss_start = .;
	.bss : {
		*(.bss*)
		*(COMMON)
	}
	. = ALIGN(8);
	__bss_end = .;

	.kallsyms : ALIGN(8) {
		*(.kallsyms)
	}

	. = ALIGN(4096);
	__kernel_end = .;

	/DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) }
}

/* AWS.md stage A: split image_size into 32-bit halves for the
 * little-endian quad field in boot.S's Linux Image header.  The
 * assembler can't compute __kernel_end - __kernel_start, but ABSOLUTE
 * here turns the expression into a symbol whose VALUE is the result --
 * boot.S then emits two .long entries that the linker resolves into
 * the right 64-bit value. */
_kernel_image_size_lo32 = ABSOLUTE((__kernel_end - __kernel_start) & 0xffffffff);
_kernel_image_size_hi32 = ABSOLUTE(((__kernel_end - __kernel_start) >> 32) & 0xffffffff);

/* AWS.md stage B: PE32+ EFI Application header constants.
 *
 *   _text_rva            where .text starts in the PE file image.
 *                        UEFI requires the section to start at
 *                        VirtualAddress >= SizeOfHeaders and aligned
 *                        to SectionAlignment, so we pad boot.S out
 *                        to 0x1000 and the section begins there.
 *   _text_section_size_lo32 size of the .text section: the code and
 *                        .rodata, up to __data_start.
 *   _data_rva, _data_section_size_lo32
 *                        the .data section: .data, .bss and .kallsyms,
 *                        up to the end of the image.
 *   _pe_size_of_headers  SizeOfHeaders field, page-aligned per PE
 *                        spec.  4 KB matches the .balign 0x1000 in
 *                        boot.S that splits header bytes from
 *                        section bytes. */
_text_rva               = ABSOLUTE(0x1000);
_pe_size_of_headers     = ABSOLUTE(0x1000);
_text_section_size_lo32 = ABSOLUTE((__data_start - __kernel_start - 0x1000) & 0xffffffff);
_data_rva               = ABSOLUTE((__data_start - __kernel_start) & 0xffffffff);
_data_section_size_lo32 = ABSOLUTE((__kernel_end - __data_start) & 0xffffffff);
