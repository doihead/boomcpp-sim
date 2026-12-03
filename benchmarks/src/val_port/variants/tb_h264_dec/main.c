/* main.c -- ROI driver for TACLeBench sequential/h264_dec (val_port; see ../../README.md).
 * Pristine h264_dec.c/.h, h264_decinput.c unmodified (its main() is renamed
 * vp_main and unused).  TACLe convention: REPEAT x { h264_dec_init();
 * h264_dec_main(); } inside the ROI (no pre-ROI warm-up).  h264_dec_return()
 * is TACLe's own pass/fail (0 = expected pixel values); the golden checksum is
 * FNV-1a over the decoded chroma picture h264_dec_dec_picture_imgUV[2][64][54]
 * and the prediction block h264_dec_img_mpr[7][7], computed after ROI_END. */
#include "port.h"
extern void h264_dec_init(void);
extern void h264_dec_main(void);
extern int h264_dec_return(void);
extern signed char h264_dec_img_mpr[7][7];
extern signed char h264_dec_dec_picture_imgUV[2][64][54];
#define REPEAT   20                  /* native run ~0.13 M: repeat to reach the 1 M floor */
#define EXPECTED 0x287217c719ac7e6dULL
static void hbytes(const void *p, unsigned n)
{
    const unsigned char *b = (const unsigned char *)p;
    unsigned i;
    for (i = 0; i < n; i++) { vp_hash ^= b[i]; vp_hash *= 1099511628211ULL; }
}
int main(void)
{
    int k, r;
    vp_io_reset();
    ROI_BEGIN();
    for (k = 0; k < REPEAT; k++) { h264_dec_init(); h264_dec_main(); }
    ROI_END();
    r = h264_dec_return();
    hbytes(h264_dec_dec_picture_imgUV, sizeof h264_dec_dec_picture_imgUV);
    hbytes(h264_dec_img_mpr, sizeof h264_dec_img_mpr);
    printf("tb_h264_dec: checksum = 0x%016lx tacle_ret=%d\n", (unsigned long)vp_hash, r);
    return vp_hash == EXPECTED ? 0 : 1;
}
