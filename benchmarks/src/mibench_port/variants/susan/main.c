/* main.c -- ROI driver for the SUSAN edges+corners port (see ../../README.md).
 *
 * Reproduces the original susan main() call sequences for "susan in out -e"
 * and then "susan in out -c" with all-default options (brightness threshold
 * bt=20, 37-pixel mask, thinning post-processing on, drawing_mode=0,
 * max_no_edges=2650, max_no_corners=1850) on the embedded 64x64 test image:
 *
 *   -e: susan_edges -> susan_thin -> edge_draw      (principle/-3/-n unused)
 *   -c: susan_corners -> corner_draw                (-q unused)
 *
 * int_to_uchar and enlarge are NOT part of these paths (principle mode and
 * smoothing only).  Each pass works on its own fresh copy of the image plus
 * its own r buffer, exactly as two separate runs of the original binary
 * would.  setup_brightness_lut(&bp,20,6) is identical for both modes, so one
 * shared LUT is set up in init.
 */

#ifdef MB_RISCV
#include "common.h"        /* ROI_BEGIN/ROI_END from the ubench checkout */
#else
#include <stdio.h>
#define ROI_BEGIN() do {} while (0)
#define ROI_END()   do {} while (0)
#endif

#include <stdlib.h>
#include <string.h>
#include "susan.h"

/* FNV-1a over -e output image + corner list; from the first host run. */
#define EXPECTED 0x3d8d627fUL

/* CORNER_LIST is 15000*24B = 360KB -- a local in the original main(), but
 * too big for the bare-metal stack (0x40000), so static here. */
static CORNER_LIST corner_list;

static unsigned int fnv1a_bytes(unsigned int h, const unsigned char *p, int n)
{
    int i;
    for (i = 0; i < n; i++) { h ^= p[i]; h *= 16777619u; }
    return h;
}

static unsigned int fnv1a_u32(unsigned int h, unsigned int v)
{
    h ^= v & 0xffu;         h *= 16777619u;
    h ^= (v >> 8) & 0xffu;  h *= 16777619u;
    h ^= (v >> 16) & 0xffu; h *= 16777619u;
    h ^= (v >> 24) & 0xffu; h *= 16777619u;
    return h;
}

int main(void)
{
    const int x_size = susan_img_x, y_size = susan_img_y;
    const int npix = x_size * y_size;
    const int bt = 20, max_no_edges = 2650, max_no_corners = 1850;
    uchar *bp;
    uchar *in_e = (uchar *)malloc(npix);           /* -e pass image */
    int   *r_e  = (int *)malloc(npix * sizeof(int));
    uchar *mid  = (uchar *)malloc(npix);
    uchar *in_c = (uchar *)malloc(npix);           /* -c pass image */
    int   *r_c  = (int *)malloc(npix * sizeof(int));
    unsigned int csum = 2166136261u;               /* FNV-1a offset basis */
    int n;

    /* init: LUT + unpack embedded image into the per-pass working copies
       (touches every input byte: doubles as cache warmup) */
    setup_brightness_lut(&bp, bt, 6);
    memcpy(in_e, susan_image, npix);
    memcpy(in_c, susan_image, npix);
    memset(mid, 100, npix);          /* note not set to zero (original) */
    memset(r_e, 0, npix * sizeof(int));
    memset(r_c, 0, npix * sizeof(int));

    ROI_BEGIN();
    /* -e: edges */
    susan_edges(in_e, r_e, mid, bp, max_no_edges, x_size, y_size);
    susan_thin(r_e, mid, x_size, y_size);
    edge_draw(in_e, mid, x_size, y_size, 0);
    /* -c: corners */
    susan_corners(in_c, r_c, bp, max_no_corners, corner_list, x_size, y_size);
    corner_draw(in_c, corner_list, x_size, 0);
    ROI_END();

    /* checksum: the -e output image (what put_image would have written) plus
       the corner list.  All of it is integer data -- the floats in these
       paths (sqrt/exp/divides) only steer comparisons and direction picks,
       they never reach the outputs -- so no quantization is needed. */
    csum = fnv1a_bytes(csum, in_e, npix);
    for (n = 0; corner_list[n].info != 7; n++) {
        csum = fnv1a_u32(csum, (unsigned int)corner_list[n].x);
        csum = fnv1a_u32(csum, (unsigned int)corner_list[n].y);
        csum = fnv1a_u32(csum, (unsigned int)corner_list[n].dx);
        csum = fnv1a_u32(csum, (unsigned int)corner_list[n].dy);
        csum = fnv1a_u32(csum, (unsigned int)corner_list[n].I);
    }
    csum = fnv1a_u32(csum, (unsigned int)n);       /* corner count */

    printf("susan: checksum = 0x%08lx\n", (unsigned long)csum);
    return csum == EXPECTED ? 0 : 1;
}
