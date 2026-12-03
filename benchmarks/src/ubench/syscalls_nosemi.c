#include <gem5/m5ops.h>
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/stat.h>
#include <sys/types.h>

extern char _heap_start;
extern char _heap_end;

static char *heap_ptr = &_heap_start;

static inline void uart_putc(char c)
{
    volatile uint8_t *uart = (volatile uint8_t *)0x10000000;
    *uart = (uint8_t)c;
}

int _write(int fd, const void *buf, size_t count)
{
    (void)fd;
    const char *p = (const char *)buf;
    for (size_t i = 0; i < count; i++) {
        if (p[i] == '\n') {
            uart_putc('\r');
        }
        uart_putc(p[i]);
    }
    return (int)count;
}

/* pinned address slot shared with libgloss_htif's _sbrk (see link_gem5.ld) */
__attribute__((section(".pinned.sbrk"))) void *_sbrk(ptrdiff_t incr)
{
    char *prev = heap_ptr;
    if (heap_ptr + incr > &_heap_end) {
        errno = ENOMEM;
        return (void *)-1;
    }
    heap_ptr += incr;
    return prev;
}

int _close(int fd)
{
    (void)fd;
    return -1;
}

int _fstat(int fd, struct stat *st)
{
    (void)fd;
    st->st_mode = S_IFCHR;
    return 0;
}

int _isatty(int fd)
{
    (void)fd;
    return 1;
}

off_t _lseek(int fd, off_t offset, int whence)
{
    (void)fd;
    (void)offset;
    (void)whence;
    return 0;
}

int _read(int fd, void *buf, size_t count)
{
    (void)fd;
    (void)buf;
    (void)count;
    errno = ENOSYS;
    return -1;
}

void _exit(int code)
{
    /* 2026-09-15: end the gem5 run here (roi_end() no longer m5_exit()s) so the
     * program's post-ROI output is emitted first.  The exit status is printed
     * on the UART (config-independent: run_compare parses it from the gem5
     * terminal) and forwarded as the m5_exit code. */
    static const char hex[] = "0123456789abcdef";
    char line[] = "EXIT CODE = 0x00000000\n";
    unsigned v = (unsigned)code;
    for (int i = 0; i < 8; i++) {
        line[21 - i] = hex[v & 0xf];
        v >>= 4;
    }
    _write(1, line, sizeof(line) - 1);
    m5_exit((unsigned)code);
    /* Prevent timer/external interrupts from vectoring to mtvec=0. */
    __asm__ volatile("csrwi mie, 0");
    __asm__ volatile("csrci mstatus, 0x8");
    for (;;) {
        __asm__ volatile("j .");
    }
}
