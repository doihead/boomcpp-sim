/* port_io.c -- pinned, libc-free stdio + PRNG shims (see port_io.h), shared
 * by val_port / cmp_port / mibench_port.  Compiled as a *.bench.o (with
 * -fno-builtin) so it lives in the pinned bench text region; the real libc
 * is only reached in passthrough mode, i.e. after ROI_END. */
#define VP_NO_IO_MACROS
#include "port_io.h"

uint64_t vp_hash = 14695981039346656037ULL;
/* in-ROI output is hashed and kept here; flushed with the real libc after ROI_END */
#define VP_OUTBUF_SIZE 65536
static char vp_outbuf[VP_OUTBUF_SIZE];
static size_t vp_outlen;
static int vp_passthrough;             /* 1 after vp_io_flush_passthrough() */
/* vp_x48 initial value = glibc default (0x1234ABCD330E); set in vp_io_reset */
static unsigned long vp_seed = 1;
static unsigned long long vp_x48;

void vp_io_reset(void) { vp_hash = 14695981039346656037ULL; vp_seed = 1; vp_x48 = 0x1234ABCD330EULL; vp_outlen = 0; vp_passthrough = 0; }

void vp_io_flush_passthrough(void)
{
    if (vp_outlen) fwrite(vp_outbuf, 1, vp_outlen, stdout);
    fflush(stdout);
    vp_outlen = 0;
    vp_passthrough = 1;
}

struct sink { char *buf; size_t cap; size_t len; };   /* buf == 0: hash only */

static void emit(struct sink *s, char c)
{
    if (s->buf) { if (s->len + 1 < s->cap) s->buf[s->len] = c; }
    else {
        vp_hash ^= (unsigned char)c; vp_hash *= 1099511628211ULL;
        if (vp_outlen < VP_OUTBUF_SIZE) vp_outbuf[vp_outlen++] = c;
    }
    s->len++;
}
static void emit_str(struct sink *s, const char *p, int prec)
{
    for (int i = 0; p[i] && (prec < 0 || i < prec); i++) emit(s, p[i]);
}
static void emit_padded(struct sink *s, const char *digits, int n, int neg, int width, int left, int zero, const char *prefix)
{
    int plen = 0; if (prefix) while (prefix[plen]) plen++;
    int total = n + neg + plen;
    if (!left && !zero) for (int i = total; i < width; i++) emit(s, ' ');
    if (neg) emit(s, '-');
    for (int i = 0; i < plen; i++) emit(s, prefix[i]);
    if (!left && zero) for (int i = total; i < width; i++) emit(s, '0');
    for (int i = n - 1; i >= 0; i--) emit(s, digits[i]);
    if (left) for (int i = total; i < width; i++) emit(s, ' ');
}
static int utoa_rev(unsigned long long v, unsigned base, int upper, char *d)
{
    const char *dig = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    int n = 0;
    do { d[n++] = dig[v % base]; v /= base; } while (v);
    return n;
}
static void emit_double(struct sink *s, double v, int prec, int width, int left, int zero)
{
    char d[40]; int n = 0, neg = 0;
    if (prec < 0) prec = 6;
    if (v != v) { emit_padded(s, "nan", 3, 0, width, left, 0, 0); return; }
    if (v < 0) { neg = 1; v = -v; }
    if (v > 1.8e19) { emit_padded(s, "fni", 3, neg, width, left, 0, 0); return; }  /* out of fixed range: "inf" */
    double scale = 1.0; for (int i = 0; i < prec; i++) scale *= 10.0;
    double r = v * scale + 0.5; unsigned long long ip = (unsigned long long)(r / scale); unsigned long long fp = (unsigned long long)(r - (double)ip * scale);
    if (fp >= (unsigned long long)scale) { fp -= (unsigned long long)scale; ip++; }
    for (int i = 0; i < prec; i++) { d[n++] = '0' + (int)(fp % 10); fp /= 10; }
    if (prec) d[n++] = '.';
    n += utoa_rev(ip, 10, 0, d + n);
    emit_padded(s, d, n, neg, width, left, zero, 0);
}
static int vformat(struct sink *s, const char *fmt, va_list ap)
{
    for (const char *p = fmt; *p; p++) {
        if (*p != '%') { emit(s, *p); continue; }
        p++;
        int left = 0, zero = 0, plus = 0, alt = 0, width = -1, prec = -1, lng = 0;
        for (;; p++) { if (*p == '-') left = 1; else if (*p == '0') zero = 1; else if (*p == '+') plus = 1; else if (*p == '#') alt = 1; else if (*p == ' ') ; else break; }
        if (*p == '*') { width = va_arg(ap, int); p++; } else while (*p >= '0' && *p <= '9') { width = (width < 0 ? 0 : width) * 10 + (*p++ - '0'); }
        if (*p == '.') { p++; prec = 0; if (*p == '*') { prec = va_arg(ap, int); p++; } else while (*p >= '0' && *p <= '9') prec = prec * 10 + (*p++ - '0'); }
        for (;; p++) { if (*p == 'l') lng++; else if (*p == 'h') lng = -1; else if (*p == 'z' || *p == 'j' || *p == 't') lng = 1; else if (*p == 'L') lng = 3; else break; }
        char d[40]; int n; long long sv; unsigned long long uv;
        switch (*p) {
        case 'd': case 'i':
            sv = lng >= 2 ? va_arg(ap, long long) : lng == 1 ? va_arg(ap, long) : va_arg(ap, int);
            if (lng == -1) sv = (short)sv;
            uv = sv < 0 ? (unsigned long long)(-sv) : (unsigned long long)sv;
            n = utoa_rev(uv, 10, 0, d);
            if (prec > n) { while (n < prec) d[n++] = '0'; }
            if (sv >= 0 && plus) { d[n++] = '+'; emit_padded(s, d, n, 0, width, left, zero, 0); }
            else emit_padded(s, d, n, sv < 0, width, left, zero, 0);
            break;
        case 'u': case 'x': case 'X': case 'o':
            uv = lng >= 2 ? va_arg(ap, unsigned long long) : lng == 1 ? va_arg(ap, unsigned long) : va_arg(ap, unsigned);
            if (lng == -1) uv = (unsigned short)uv;
            n = utoa_rev(uv, *p == 'u' ? 10 : *p == 'o' ? 8 : 16, *p == 'X', d);
            if (prec > n) { while (n < prec) d[n++] = '0'; }
            emit_padded(s, d, n, 0, width, left, zero, alt && uv ? (*p == 'x' ? "0x" : *p == 'X' ? "0X" : *p == 'o' ? "0" : 0) : 0);
            break;
        case 'c': { char c = (char)va_arg(ap, int); emit_padded(s, &c, 1, 0, width, left, 0, 0); break; }
        case 's': { const char *str = va_arg(ap, const char *); if (!str) str = "(null)";
            int len = 0; while (str[len] && (prec < 0 || len < prec)) len++;
            if (!left) for (int i = len; i < width; i++) emit(s, ' ');
            emit_str(s, str, len);
            if (left) for (int i = len; i < width; i++) emit(s, ' ');
            break; }
        case 'p': (void)va_arg(ap, void *); emit_str(s, "(ptr)", -1); break;
        case 'f': case 'F': case 'e': case 'E': case 'g': case 'G': case 'a': case 'A': {
            if (lng == 3) { (void)va_arg(ap, long double); emit_str(s, "(ld)", -1); break; }  /* no libgcc fp128 conversion in the ROI */
            emit_double(s, va_arg(ap, double), prec, width, left, zero); break; }
        case 'n': (void)va_arg(ap, int *); break;
        case '%': emit(s, '%'); break;
        case 0: return (int)s->len;
        default: emit(s, '%'); emit(s, *p); break;
        }
    }
    return (int)s->len;
}

int vp_vprintf(const char *fmt, va_list ap) { if (vp_passthrough) return vprintf(fmt, ap); struct sink s = { 0, 0, 0 }; return vformat(&s, fmt, ap); }
int vp_printf(const char *fmt, ...) { va_list ap; va_start(ap, fmt); int r = vp_vprintf(fmt, ap); va_end(ap); return r; }
int vp_vfprintf(FILE *f, const char *fmt, va_list ap) { if (vp_passthrough) return vfprintf(f, fmt, ap); return vp_vprintf(fmt, ap); }
int vp_fprintf(FILE *f, const char *fmt, ...) { va_list ap; va_start(ap, fmt); int r = vp_vfprintf(f, fmt, ap); va_end(ap); return r; }
int vp_vsnprintf(char *buf, size_t n, const char *fmt, va_list ap)
{
    struct sink s = { buf, n, 0 }; int r = vformat(&s, fmt, ap);
    if (n) buf[s.len < n ? s.len : n - 1] = 0;
    return r;
}
int vp_vsprintf(char *buf, const char *fmt, va_list ap) { return vp_vsnprintf(buf, (size_t)1 << 40, fmt, ap); }
int vp_sprintf(char *buf, const char *fmt, ...) { va_list ap; va_start(ap, fmt); int r = vp_vsprintf(buf, fmt, ap); va_end(ap); return r; }
int vp_snprintf(char *buf, size_t n, const char *fmt, ...) { va_list ap; va_start(ap, fmt); int r = vp_vsnprintf(buf, n, fmt, ap); va_end(ap); return r; }
int vp_puts(const char *str) { if (vp_passthrough) return puts(str); struct sink s = { 0, 0, 0 }; emit_str(&s, str, -1); emit(&s, '\n'); return 1; }
int vp_putchar(int c) { if (vp_passthrough) return putchar(c); struct sink s = { 0, 0, 0 }; emit(&s, (char)c); return c; }
int vp_fputc(int c, FILE *f) { if (vp_passthrough) return fputc(c, f); return vp_putchar(c); }
int vp_fputs(const char *str, FILE *f) { if (vp_passthrough) return fputs(str, f); struct sink s = { 0, 0, 0 }; emit_str(&s, str, -1); return 1; }
size_t vp_fwrite(const void *p, size_t sz, size_t n, FILE *f) { if (vp_passthrough) return fwrite(p, sz, n, f); struct sink s = { 0, 0, 0 }; const char *c = p; for (size_t i = 0; i < sz * n; i++) emit(&s, c[i]); return n; }
int vp_fflush(FILE *f) { if (vp_passthrough) return fflush(f); return 0; }

/* file I/O: there are no files on the bare-metal targets (newlib nosys /
 * HTIF opened nothing for these ports); fail the same way, without libc */
FILE *vp_fopen(const char *p, const char *m) { (void)p; (void)m; return 0; }
int vp_fclose(FILE *f) { (void)f; return -1; }
size_t vp_fread(void *p, size_t sz, size_t n, FILE *f) { (void)p; (void)sz; (void)n; (void)f; return 0; }
int vp_fseek(FILE *f, long o, int w) { (void)f; (void)o; (void)w; return -1; }
long vp_ftell(FILE *f) { (void)f; return -1; }
int vp_feof(FILE *f) { (void)f; return 1; }
int vp_ferror(FILE *f) { (void)f; return 0; }
void vp_clearerr(FILE *f) { (void)f; }
int vp_fileno(FILE *f) { (void)f; return -1; }
int vp_stat(const char *p, struct stat *s) { (void)p; (void)s; return -1; }
int vp_fgetc(FILE *f) { (void)f; return -1; }
char *vp_fgets(char *s, int n, FILE *f) { (void)s; (void)n; (void)f; return 0; }
int vp_getchar(void) { return -1; }

/* glibc TYPE_0-style LCG: deterministic and identical on every target */
int vp_rand(void) { vp_seed = (vp_seed * 1103515245UL + 12345UL) & 0x7fffffffUL; return (int)vp_seed; }
void vp_srand(unsigned s) { vp_seed = s; }
long vp_random(void) { return vp_rand(); }
void vp_srandom(unsigned s) { vp_srand(s); }

/* POSIX rand48 family: X = (0x5DEECE66D * X + 0xB) mod 2^48, exactly as glibc */
static unsigned short vp_seed48_prev[3];
static void vp_step48(void) { vp_x48 = (0x5DEECE66DULL * vp_x48 + 0xBULL) & 0xFFFFFFFFFFFFULL; }
long vp_lrand48(void) { vp_step48(); return (long)(vp_x48 >> 17); }
long vp_mrand48(void) { vp_step48(); return (long)(int32_t)(uint32_t)(vp_x48 >> 16); }
double vp_drand48(void) { vp_step48(); return (double)vp_x48 / 281474976710656.0; }
void vp_srand48(long s) { vp_x48 = (((unsigned long long)(uint32_t)s) << 16) | 0x330EULL; }
unsigned short *vp_seed48(unsigned short s[3])
{
    vp_seed48_prev[0] = (unsigned short)vp_x48; vp_seed48_prev[1] = (unsigned short)(vp_x48 >> 16); vp_seed48_prev[2] = (unsigned short)(vp_x48 >> 32);
    vp_x48 = (unsigned long long)s[0] | ((unsigned long long)s[1] << 16) | ((unsigned long long)s[2] << 32);
    return vp_seed48_prev;
}

/* newlib-nano has no posix_memalign (Polybench's allocator wants it); its
 * memalign() result is free()-able, unlike a hand-aligned malloc block. */
extern void *memalign(size_t, size_t);
int posix_memalign(void **out, size_t align, size_t n)
{
    *out = memalign(align, n);
    return *out ? 0 : 12;
}
