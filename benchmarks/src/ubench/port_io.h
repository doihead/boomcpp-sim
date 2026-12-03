/* port_io.h -- pinned, libc-free stdio/PRNG shim shared by the holdout and
 * validation ports (val_port, cmp_port, mibench_port).  Injected with
 * -include into every benchmark/harness source (never into the post-ROI
 * driver that prints the checksum line).  Redirects stdio and the libc PRNG
 * to the shims in port_io.c so no unpinned libc stdio -- and no write()
 * syscall (HTIF round-trip on the RTL vs UART store on gem5) -- executes
 * inside the ROI:
 *   printf/fprintf/vprintf/puts/putchar/putc/fputc/fputs/fwrite/fflush
 *       -> formatted into the running checksum vp_hash (nothing is emitted)
 *   sprintf/snprintf/vsprintf/vsnprintf -> real formatting into the buffer
 *   rand/srand/random/srandom          -> a fixed LCG
 *   lrand48/mrand48/drand48/srand48/seed48 -> the POSIX 48-bit LCG (glibc-identical)
 * Output mode: until vp_io_flush_passthrough() is called, printed text is
 * folded into vp_hash AND kept in a bounded buffer; the flush (call it right
 * after ROI_END) writes the buffer with the real libc and switches to
 * passthrough, so a harness's post-ROI report (CoreMark-PRO's "-- Done:"
 * lines) still reaches the console/golden.  File I/O (fopen/fread/stat/...)
 * is stubbed to fail, as it did on the bare-metal libc.  %f/%e/%g print as fixed-point text; %p as "(ptr)".
 * malloc/free and the mem-/str- functions stay libc (as in the holdout ports). */
#ifndef VP_PORT_IO_H
#define VP_PORT_IO_H
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <stdint.h>

#include <sys/stat.h>
extern uint64_t vp_hash;
void vp_io_reset(void);
void vp_io_flush_passthrough(void);   /* call right after ROI_END() */
int vp_printf(const char *fmt, ...);
int vp_vprintf(const char *fmt, va_list ap);
int vp_fprintf(FILE *f, const char *fmt, ...);
int vp_vfprintf(FILE *f, const char *fmt, va_list ap);
int vp_sprintf(char *buf, const char *fmt, ...);
int vp_snprintf(char *buf, size_t n, const char *fmt, ...);
int vp_vsprintf(char *buf, const char *fmt, va_list ap);
int vp_vsnprintf(char *buf, size_t n, const char *fmt, va_list ap);
int vp_puts(const char *s);
int vp_putchar(int c);
int vp_fputc(int c, FILE *f);
int vp_fputs(const char *s, FILE *f);
size_t vp_fwrite(const void *p, size_t sz, size_t n, FILE *f);
int vp_fflush(FILE *f);
int vp_rand(void);
void vp_srand(unsigned s);
long vp_random(void);
void vp_srandom(unsigned s);
FILE *vp_fopen(const char *p, const char *m);
int vp_fclose(FILE *f);
size_t vp_fread(void *p, size_t sz, size_t n, FILE *f);
int vp_fseek(FILE *f, long o, int w);
long vp_ftell(FILE *f);
int vp_feof(FILE *f);
int vp_ferror(FILE *f);
void vp_clearerr(FILE *f);
int vp_fileno(FILE *f);
int vp_stat(const char *p, struct stat *s);
int vp_fgetc(FILE *f);
char *vp_fgets(char *s, int n, FILE *f);
int vp_getchar(void);
long vp_lrand48(void);
long vp_mrand48(void);
double vp_drand48(void);
void vp_srand48(long s);
unsigned short *vp_seed48(unsigned short s[3]);

#ifndef VP_NO_IO_MACROS
#undef putc
#undef putchar
#undef getc
#define printf    vp_printf
#define vprintf   vp_vprintf
#define fprintf   vp_fprintf
#define vfprintf  vp_vfprintf
#define sprintf   vp_sprintf
#define snprintf  vp_snprintf
#define vsprintf  vp_vsprintf
#define vsnprintf vp_vsnprintf
#define puts      vp_puts
#define putchar   vp_putchar
#define putc      vp_fputc
#define fputc     vp_fputc
#define fputs     vp_fputs
#define fwrite    vp_fwrite
#define fflush    vp_fflush
#define rand      vp_rand
#define srand     vp_srand
#define random    vp_random
#define srandom   vp_srandom
#define lrand48   vp_lrand48
#define mrand48   vp_mrand48
#define drand48   vp_drand48
#define srand48   vp_srand48
#define seed48    vp_seed48
#define fopen     vp_fopen
#define fclose    vp_fclose
#define fread     vp_fread
#define fseek     vp_fseek
#define ftell     vp_ftell
#define feof      vp_feof
#define ferror    vp_ferror
#define clearerr  vp_clearerr
#define fileno    vp_fileno
#define stat(p,s) vp_stat((p),(s))
#define fgetc     vp_fgetc
#define getc      vp_fgetc
#define fgets     vp_fgets
#define getchar   vp_getchar
#endif
#endif
