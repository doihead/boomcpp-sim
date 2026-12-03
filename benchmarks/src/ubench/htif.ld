OUTPUT_ARCH ("riscv")
ENTRY (_start)

/* ---- Pinned layout shared by link_gem5.ld and htif.ld ------------------
 * Everything the ROI executes or touches lives in regions whose addresses do
 * not depend on the target runtime (crt / libc / libgloss):
 *   0x80000000  runtime text + data      (crt, libc, libgloss, m5ops, syscalls)  [128 KiB]
 *   0x80020000  BENCH text: *.bench.o, then roi markers (512B slots), then libm  [~4 MiB]
 *   0x80400000  BENCH data: pinned libc data (1 KiB), sdata+sbss (gp = base+0x800),
 *               rodata, data, bss (+libm) [28 MiB]
 *               (roi marker data stays in the runtime region: it is target-specific)
 *   0x82000000  heap base (_end)                    -- both sbrk()s start here   [94 MiB]
 *   0x87E00000  heap limit / stack bottom (TCB)     -- stack = 1 MiB, top 0x87F00000
 * gem5 RAM is >= 128 MiB and the RTL SimDRAM is 256 MiB, so all fits both.
 * Sized for the holdout ports too (CoreMark-PRO asked for a 64 MiB heap and a
 * 1 MiB stack; MiBench 4 MiB / 256 KiB). */
RUNTIME_BASE    = 0x80000000;
BENCH_TEXT_BASE = 0x80020000;
BENCH_DATA_BASE = 0x80400000;
HEAP_BASE       = 0x82000000;
HEAP_LIMIT      = 0x87E00000;
STACK_SHIFT     = 20;                            /* libgloss_htif: sp = tp + (1 << STACK_SHIFT) */
STACK_TOP       = HEAP_LIMIT + (1 << STACK_SHIFT);

SECTIONS
{
    . = RUNTIME_BASE;

    /* Keep under a power of 2 to reserve space for TCB */
    PROVIDE (__stack_size_min = 24K);

    .text : {
        KEEP(*(EXCLUDE_FILE (*.bench.o *.roi.o *libm*.a:* *libc_nano.a:libc_a-memset.o *libc_nano.a:libc_a-memcpy-asm.o *libc_nano.a:libc_a-memmove.o *libc_nano.a:libc_a-memcmp.o *libc_nano.a:libc_a-strlen.o *libc_nano.a:libc_a-strcmp.o *libc_nano.a:libc_a-strncmp.o *libc_nano.a:libc_a-strcpy.o *libc_nano.a:libc_a-strncpy.o *libc_nano.a:libc_a-strcat.o *libc_nano.a:libc_a-strchr.o *libc_nano.a:libc_a-strstr.o *libc_nano.a:libc_a-strspn.o *libc_nano.a:libc_a-strcspn.o *libc_nano.a:libc_a-strdup.o *libc_nano.a:libc_a-index.o *libc_nano.a:libc_a-malloc.o *libc_nano.a:libc_a-mallocr.o *libc_nano.a:libc_a-freer.o *libc_nano.a:libc_a-calloc.o *libc_nano.a:libc_a-callocr.o *libc_nano.a:libc_a-realloc.o *libc_nano.a:libc_a-reallocr.o *libc_nano.a:libc_a-malign.o *libc_nano.a:libc_a-malignr.o *libc_nano.a:libc_a-mlock.o *libc_nano.a:libc_a-sbrkr.o *libc_nano.a:libc_a-errno.o *libc_nano.a:libc_a-atoi.o *libc_nano.a:libc_a-strtol.o *libc_nano.a:libc_a-qsort.o *libc_nano.a:libc_a-assert.o *libc_nano.a:libc_a-abort.o *libc_nano.a:libc_a-getenv.o *libc_nano.a:libc_a-getenv_r.o *libgloss_htif.a:sbrk.o) .text.init))
        EXCLUDE_FILE (*.bench.o *.roi.o *libm*.a:* *libc_nano.a:libc_a-memset.o *libc_nano.a:libc_a-memcpy-asm.o *libc_nano.a:libc_a-memmove.o *libc_nano.a:libc_a-memcmp.o *libc_nano.a:libc_a-strlen.o *libc_nano.a:libc_a-strcmp.o *libc_nano.a:libc_a-strncmp.o *libc_nano.a:libc_a-strcpy.o *libc_nano.a:libc_a-strncpy.o *libc_nano.a:libc_a-strcat.o *libc_nano.a:libc_a-strchr.o *libc_nano.a:libc_a-strstr.o *libc_nano.a:libc_a-strspn.o *libc_nano.a:libc_a-strcspn.o *libc_nano.a:libc_a-strdup.o *libc_nano.a:libc_a-index.o *libc_nano.a:libc_a-malloc.o *libc_nano.a:libc_a-mallocr.o *libc_nano.a:libc_a-freer.o *libc_nano.a:libc_a-calloc.o *libc_nano.a:libc_a-callocr.o *libc_nano.a:libc_a-realloc.o *libc_nano.a:libc_a-reallocr.o *libc_nano.a:libc_a-malign.o *libc_nano.a:libc_a-malignr.o *libc_nano.a:libc_a-mlock.o *libc_nano.a:libc_a-sbrkr.o *libc_nano.a:libc_a-errno.o *libc_nano.a:libc_a-atoi.o *libc_nano.a:libc_a-strtol.o *libc_nano.a:libc_a-qsort.o *libc_nano.a:libc_a-assert.o *libc_nano.a:libc_a-abort.o *libc_nano.a:libc_a-getenv.o *libc_nano.a:libc_a-getenv_r.o *libgloss_htif.a:sbrk.o) *(.text.unlikely .text.unlikely.*)
        EXCLUDE_FILE (*.bench.o *.roi.o *libm*.a:* *libc_nano.a:libc_a-memset.o *libc_nano.a:libc_a-memcpy-asm.o *libc_nano.a:libc_a-memmove.o *libc_nano.a:libc_a-memcmp.o *libc_nano.a:libc_a-strlen.o *libc_nano.a:libc_a-strcmp.o *libc_nano.a:libc_a-strncmp.o *libc_nano.a:libc_a-strcpy.o *libc_nano.a:libc_a-strncpy.o *libc_nano.a:libc_a-strcat.o *libc_nano.a:libc_a-strchr.o *libc_nano.a:libc_a-strstr.o *libc_nano.a:libc_a-strspn.o *libc_nano.a:libc_a-strcspn.o *libc_nano.a:libc_a-strdup.o *libc_nano.a:libc_a-index.o *libc_nano.a:libc_a-malloc.o *libc_nano.a:libc_a-mallocr.o *libc_nano.a:libc_a-freer.o *libc_nano.a:libc_a-calloc.o *libc_nano.a:libc_a-callocr.o *libc_nano.a:libc_a-realloc.o *libc_nano.a:libc_a-reallocr.o *libc_nano.a:libc_a-malign.o *libc_nano.a:libc_a-malignr.o *libc_nano.a:libc_a-mlock.o *libc_nano.a:libc_a-sbrkr.o *libc_nano.a:libc_a-errno.o *libc_nano.a:libc_a-atoi.o *libc_nano.a:libc_a-strtol.o *libc_nano.a:libc_a-qsort.o *libc_nano.a:libc_a-assert.o *libc_nano.a:libc_a-abort.o *libc_nano.a:libc_a-getenv.o *libc_nano.a:libc_a-getenv_r.o *libgloss_htif.a:sbrk.o) *(.text.startup .text.startup.*)
        EXCLUDE_FILE (*.bench.o *.roi.o *libm*.a:* *libc_nano.a:libc_a-memset.o *libc_nano.a:libc_a-memcpy-asm.o *libc_nano.a:libc_a-memmove.o *libc_nano.a:libc_a-memcmp.o *libc_nano.a:libc_a-strlen.o *libc_nano.a:libc_a-strcmp.o *libc_nano.a:libc_a-strncmp.o *libc_nano.a:libc_a-strcpy.o *libc_nano.a:libc_a-strncpy.o *libc_nano.a:libc_a-strcat.o *libc_nano.a:libc_a-strchr.o *libc_nano.a:libc_a-strstr.o *libc_nano.a:libc_a-strspn.o *libc_nano.a:libc_a-strcspn.o *libc_nano.a:libc_a-strdup.o *libc_nano.a:libc_a-index.o *libc_nano.a:libc_a-malloc.o *libc_nano.a:libc_a-mallocr.o *libc_nano.a:libc_a-freer.o *libc_nano.a:libc_a-calloc.o *libc_nano.a:libc_a-callocr.o *libc_nano.a:libc_a-realloc.o *libc_nano.a:libc_a-reallocr.o *libc_nano.a:libc_a-malign.o *libc_nano.a:libc_a-malignr.o *libc_nano.a:libc_a-mlock.o *libc_nano.a:libc_a-sbrkr.o *libc_nano.a:libc_a-errno.o *libc_nano.a:libc_a-atoi.o *libc_nano.a:libc_a-strtol.o *libc_nano.a:libc_a-qsort.o *libc_nano.a:libc_a-assert.o *libc_nano.a:libc_a-abort.o *libc_nano.a:libc_a-getenv.o *libc_nano.a:libc_a-getenv_r.o *libgloss_htif.a:sbrk.o) *(.text .text.*)
        *(.gnu.linkonce.t.*)
    }
    PROVIDE (_etext = .);
    /* Static Thread Local Storage template */
    .tdata : {
        PROVIDE_HIDDEN (__tdata_start = .);
        *(.tdata .tdata.*)
        *(.gnu.linkonce.td.*)
        PROVIDE_HIDDEN (__tdata_end = .);
    }
    PROVIDE (__tdata_size = SIZEOF (.tdata));

    .tbss (NOLOAD) : {
        PROVIDE_HIDDEN (__tbss_start = .);
        PROVIDE_HIDDEN (__tbss_offset = ABSOLUTE (__tbss_start - __tdata_start));
        *(.tbss .tbss.*)
        *(.gnu.linkonce.tb.*)
        *(.tcommon)
        PROVIDE_HIDDEN (__tbss_end = .);
    }
    PROVIDE (__tbss_size = SIZEOF (.tbss));

    .rodata : {
        EXCLUDE_FILE (*.bench.o *libm*.a:* *libc_nano.a:libc_a-ctype_.o *libc_nano.a:libc_a-impure.o  *libc_nano.a:libc_a-mallocr.o *libc_nano.a:libc_a-assert.o) *(.rodata .rodata.*)
        *(.gnu.linkonce.r.*)
    }

    .preinit_array : {
        PROVIDE_HIDDEN (__preinit_array_start = .);
        KEEP (*(.preinit_array))
        PROVIDE_HIDDEN (__preinit_array_end = .);
    }

    .init_array : {
        PROVIDE_HIDDEN (__init_array_start = .);
        KEEP (*(SORT_BY_INIT_PRIORITY(.init_array.*) SORT_BY_INIT_PRIORITY(.ctors.*)))
        KEEP (*(.init_array EXCLUDE_FILE (*crtbegin.o *crtbegin?.o *crtend.o *crtend?.o   *libc_nano.a:libc_a-mallocr.o *libc_nano.a:libc_a-assert.o) .ctors))
        PROVIDE_HIDDEN (__init_array_end = .);
    }

    .fini_array : {
        PROVIDE_HIDDEN (__fini_array_start = .);
        KEEP (*(SORT_BY_INIT_PRIORITY(.fini_array.*) SORT_BY_INIT_PRIORITY(.dtors.*)))
        KEEP (*(.fini_array EXCLUDE_FILE (*crtbegin.o *crtbegin?.o *crtend.o *crtend?.o   *libc_nano.a:libc_a-mallocr.o *libc_nano.a:libc_a-assert.o) .dtors))
        PROVIDE_HIDDEN (__fini_array_end = .);
    }

    .ctors : {
        KEEP (*crtbegin.o(.ctors))
        KEEP (*crtbegin?.o(.ctors))
        KEEP (EXCLUDE_FILE (*crtend.o *crtend?.o  *libc_nano.a:libc_a-mallocr.o *libc_nano.a:libc_a-assert.o) *(.ctors))
        KEEP (*(SORT(.ctors.*)))
        KEEP (*(.ctors))
    }

    .dtors : {
        KEEP (*crtbegin.o(.dtors))
        KEEP (*crtbegin?.o(.dtors))
        KEEP (EXCLUDE_FILE (*crtend.o *crtend?.o  *libc_nano.a:libc_a-mallocr.o *libc_nano.a:libc_a-assert.o) *(.dtors))
        KEEP (*(SORT(.dtors.*)))
        KEEP (*(.dtors))
    }

    /* Host-Target Interface */
    .htif ALIGN(0x40) : {
        *(.htif)
    }

    .data : ALIGN (8) {
        EXCLUDE_FILE (*.bench.o *libm*.a:* *libc_nano.a:libc_a-ctype_.o *libc_nano.a:libc_a-impure.o  *libc_nano.a:libc_a-mallocr.o *libc_nano.a:libc_a-assert.o) *(.data .data.*)
        *(.gnu.linkonce.d.*)
    }

    .sdata : {
        EXCLUDE_FILE (*.bench.o *libm*.a:* *libc_nano.a:libc_a-ctype_.o *libc_nano.a:libc_a-impure.o  *libc_nano.a:libc_a-mallocr.o *libc_nano.a:libc_a-assert.o) *(.sdata .sdata.*)
        *(.gnu.linkonce.s.*)
        EXCLUDE_FILE (*.bench.o *libm*.a:* *libc_nano.a:libc_a-ctype_.o *libc_nano.a:libc_a-impure.o  *libc_nano.a:libc_a-mallocr.o *libc_nano.a:libc_a-assert.o) *(.srodata.cst16)
        EXCLUDE_FILE (*.bench.o *libm*.a:* *libc_nano.a:libc_a-ctype_.o *libc_nano.a:libc_a-impure.o  *libc_nano.a:libc_a-mallocr.o *libc_nano.a:libc_a-assert.o) *(.srodata.cst8)
        EXCLUDE_FILE (*.bench.o *libm*.a:* *libc_nano.a:libc_a-ctype_.o *libc_nano.a:libc_a-impure.o  *libc_nano.a:libc_a-mallocr.o *libc_nano.a:libc_a-assert.o) *(.srodata.cst4)
        EXCLUDE_FILE (*.bench.o *libm*.a:* *libc_nano.a:libc_a-ctype_.o *libc_nano.a:libc_a-impure.o  *libc_nano.a:libc_a-mallocr.o *libc_nano.a:libc_a-assert.o) *(.srodata.cst2)
        EXCLUDE_FILE (*.bench.o *libm*.a:* *libc_nano.a:libc_a-ctype_.o *libc_nano.a:libc_a-impure.o  *libc_nano.a:libc_a-mallocr.o *libc_nano.a:libc_a-assert.o) *(.srodata .srodata.*)
    }

    PROVIDE (_edata = .);

    .bss : ALIGN (8) {
        EXCLUDE_FILE (*.bench.o *libm*.a:* *libc_nano.a:libc_a-ctype_.o *libc_nano.a:libc_a-impure.o  *libc_nano.a:libc_a-mallocr.o *libc_nano.a:libc_a-assert.o) *(.sbss .sbss.*)
        *(.gnu.linkonce.sb.*)
        EXCLUDE_FILE (*.bench.o *libm*.a:* *libc_nano.a:libc_a-ctype_.o *libc_nano.a:libc_a-impure.o  *libc_nano.a:libc_a-mallocr.o *libc_nano.a:libc_a-assert.o) *(.bss .bss.*)
        *(.gnu.linkonce.b.*)
        EXCLUDE_FILE (*.bench.o *libm*.a:* *libc_nano.a:libc_a-ctype_.o *libc_nano.a:libc_a-impure.o  *libc_nano.a:libc_a-mallocr.o *libc_nano.a:libc_a-assert.o) *(COMMON)
    }
    /* libgloss_htif's crt clears [__bss_start, _end): empty range (see heap note). */
    PROVIDE_HIDDEN (__bss_start = _end);
    PROVIDE_HIDDEN (__bss_end = _end);

    ASSERT (. <= BENCH_TEXT_BASE, "runtime text+data overflow into BENCH_TEXT region")
    . = BENCH_TEXT_BASE;
    .text.bench : {
        __bench_text_start = .;
        *.bench.o(.text.startup .text.startup.*)
        *.bench.o(.text .text.*)
        __bench_text_end = .;
        . = ALIGN (512);
        __roi_text_start = .;
        *.roi.o(.text.roi_begin)
        *.roi.o(.roi_tma)               /* roi_end's TMA strings (2026-09-17): in roi_begin's slot (which has the
                                           headroom), not the runtime region, so runtime data addresses do not move */
        . = __roi_text_start + 512;     /* ld errors out ("cannot move location counter backwards") if roi_begin > 512 B */
        *.roi.o(.text.roi_end)
        . = __roi_text_start + 1024;    /* likewise for roi_end */
        __roi_text_end = .;
        *libm*.a:*(.text .text.*)
        __libm_text_end = .;
        /* ---- pinned libc (2026-09-15): the libc_nano members benchmark code
         * calls INSIDE the ROI (mem-, str-, malloc-family, errno, exit, atoi, strtol,
         * qsort, assert; NOT exit, whose body differs with the runtime's atexit
         * machinery and which only runs on failure paths) each get a fixed 2 KiB slot so gem5 and Verilator execute
         * them at identical addresses (member sets differ between the images, so
         * a bulk region would not line up).  ld refuses if a member outgrows its
         * slot ("cannot move location counter backwards").  _sbrk is runtime-
         * provided (bodies differ) and gets an address-only slot after them. */
        . = ALIGN (4096);
        __libc_pin_start = .;
        *libc_nano.a:libc_a-memset.o(.text .text.*)
        . = __libc_pin_start + 2048;
        *libc_nano.a:libc_a-memcpy-asm.o(.text .text.*)
        . = __libc_pin_start + 4096;
        *libc_nano.a:libc_a-memmove.o(.text .text.*)
        . = __libc_pin_start + 6144;
        *libc_nano.a:libc_a-memcmp.o(.text .text.*)
        . = __libc_pin_start + 8192;
        *libc_nano.a:libc_a-strlen.o(.text .text.*)
        . = __libc_pin_start + 10240;
        *libc_nano.a:libc_a-strcmp.o(.text .text.*)
        . = __libc_pin_start + 12288;
        *libc_nano.a:libc_a-strncmp.o(.text .text.*)
        . = __libc_pin_start + 14336;
        *libc_nano.a:libc_a-strcpy.o(.text .text.*)
        . = __libc_pin_start + 16384;
        *libc_nano.a:libc_a-strncpy.o(.text .text.*)
        . = __libc_pin_start + 18432;
        *libc_nano.a:libc_a-strcat.o(.text .text.*)
        . = __libc_pin_start + 20480;
        *libc_nano.a:libc_a-strchr.o(.text .text.*)
        . = __libc_pin_start + 22528;
        *libc_nano.a:libc_a-strstr.o(.text .text.*)
        . = __libc_pin_start + 24576;
        *libc_nano.a:libc_a-strspn.o(.text .text.*)
        . = __libc_pin_start + 26624;
        *libc_nano.a:libc_a-strcspn.o(.text .text.*)
        . = __libc_pin_start + 28672;
        *libc_nano.a:libc_a-strdup.o(.text .text.*)
        . = __libc_pin_start + 30720;
        *libc_nano.a:libc_a-index.o(.text .text.*)
        . = __libc_pin_start + 32768;
        *libc_nano.a:libc_a-malloc.o(.text .text.*)
        . = __libc_pin_start + 34816;
        *libc_nano.a:libc_a-mallocr.o(.text .text.*)
        . = __libc_pin_start + 36864;
        *libc_nano.a:libc_a-freer.o(.text .text.*)
        . = __libc_pin_start + 38912;
        *libc_nano.a:libc_a-calloc.o(.text .text.*)
        . = __libc_pin_start + 40960;
        *libc_nano.a:libc_a-callocr.o(.text .text.*)
        . = __libc_pin_start + 43008;
        *libc_nano.a:libc_a-realloc.o(.text .text.*)
        . = __libc_pin_start + 45056;
        *libc_nano.a:libc_a-reallocr.o(.text .text.*)
        . = __libc_pin_start + 47104;
        *libc_nano.a:libc_a-malign.o(.text .text.*)
        . = __libc_pin_start + 49152;
        *libc_nano.a:libc_a-malignr.o(.text .text.*)
        . = __libc_pin_start + 51200;
        *libc_nano.a:libc_a-mlock.o(.text .text.*)
        . = __libc_pin_start + 53248;
        *libc_nano.a:libc_a-sbrkr.o(.text .text.*)
        . = __libc_pin_start + 55296;
        *libc_nano.a:libc_a-errno.o(.text .text.*)
        . = __libc_pin_start + 57344;
        *libc_nano.a:libc_a-atoi.o(.text .text.*)
        . = __libc_pin_start + 59392;
        *libc_nano.a:libc_a-strtol.o(.text .text.*)
        . = __libc_pin_start + 61440;
        *libc_nano.a:libc_a-qsort.o(.text .text.*)
        . = __libc_pin_start + 63488;
        *libc_nano.a:libc_a-assert.o(.text .text.*)
        . = __libc_pin_start + 65536;
        *libc_nano.a:libc_a-abort.o(.text .text.*)
        . = __libc_pin_start + 67584;
        *libc_nano.a:libc_a-getenv.o(.text .text.*)
        . = __libc_pin_start + 69632;
        *libc_nano.a:libc_a-getenv_r.o(.text .text.*)
        . = __libc_pin_start + 71680;
        __libc_pin_end = .;
        __sbrk_slot_start = .;
        *libgloss_htif.a:sbrk.o(.text .text.*)
        . = __sbrk_slot_start + 512;
        __sbrk_slot_end = .;
    }
    ASSERT (__roi_text_end - __roi_text_start == 1024, "roi_begin/roi_end must occupy exactly two 512-byte slots")
    ASSERT (. <= BENCH_DATA_BASE, "BENCH text overflow into BENCH_DATA region")


    . = BENCH_DATA_BASE;
    PROVIDE (__global_pointer$ = BENCH_DATA_BASE + 0x800);
    /* libc DATA that benchmark code addresses directly -- the ctype table
     * (isalpha & co.) and newlib's reent pointer/struct (errno, stdio) -- is
     * pinned here in a fixed 1 KiB slot so ROI reads of it hit the same
     * addresses in both images (the runtime region excludes these members). */
    .libc.pinned : {
        *libc_nano.a:libc_a-ctype_.o(.rodata .rodata.* .srodata .srodata.*)
        . = ALIGN (64);
        *libc_nano.a:libc_a-impure.o(.data .data.* .sdata .sdata.*)
        . = ALIGN (16);
        *libc_nano.a:libc_a-mallocr.o(.data .data.* .sdata .sdata.* .sbss .sbss.* .bss .bss.*)
    }
    ASSERT (SIZEOF (.libc.pinned) <= 0x400, "pinned libc data exceeds its 1 KiB slot")
    . = BENCH_DATA_BASE + 0x400;
    .sdata.bench : {
        *.bench.o(.sdata .sdata.* .srodata .srodata.*)
    }
    .sbss.bench : {
        *.bench.o(.sbss .sbss.*)
    }
    ASSERT (. <= BENCH_DATA_BASE + 0x1000, "bench small data must stay within gp +/- 2KiB")
    .rodata.bench : ALIGN (64) {
        *.bench.o(.rodata .rodata.*)
        . = ALIGN (64);
        *libm*.a:*(.rodata .rodata.* .srodata .srodata.*)
        . = ALIGN (64);
        *libc_nano.a:libc_a-assert.o(.rodata .rodata.*)
    }
    .data.bench : ALIGN (64) {
        *.bench.o(.data .data.*)
        . = ALIGN (64);
        *libm*.a:*(.data .data.* .sdata .sdata.*)
    }
    .bss.bench (NOLOAD) : ALIGN (64) {
        *.bench.o(.bss .bss.* COMMON)
        . = ALIGN (64);
        *libm*.a:*(.bss .bss.* .sbss .sbss.* COMMON)
    }
    ASSERT (. <= HEAP_BASE, "BENCH data overflow into heap")

    /* Heap and stack pinned; memory is zero-initialised by both simulators
     * (gem5 physmem and the SimDRAM mmap), and the crt bss-clearing loops are
     * disabled by making their ranges empty, so no runtime-dependent clearing
     * pass runs before the ROI. */
    . = HEAP_BASE;
    _heap_start = .;
    _end = .;
    PROVIDE (end = _end);
    __heap_end = HEAP_LIMIT;
    _heap_end = HEAP_LIMIT;
    _stack_top = STACK_TOP;

    /* libgloss_htif crt: tp = __heap_end + (hartid << __stack_shift); sp = tp + __stack_size */
    PROVIDE (__heap_size = HEAP_LIMIT - HEAP_BASE);
    PROVIDE (__tcb_size = __tbss_end - __tdata_start);
    PROVIDE (__stack_align = MAX (ALIGNOF (.tdata), 0x10));
    PROVIDE (__stack_start = HEAP_LIMIT);
    PROVIDE (__stack_shift = STACK_SHIFT);
    PROVIDE (__stack_size = 1 << __stack_shift);
    ASSERT (__tcb_size + __stack_size_min <= __stack_size, "TCB + minimum stack exceed the pinned stack slot")

    /* Default boot hart */
    PROVIDE (__boot_hart = 0);
}
