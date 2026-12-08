#include "bink_rdft.h"

/* Thin wrapper: delegates to bink_rdft, which now uses inline-assembly
 * makewt/makect with 80-bit x87 extended precision (matching the original
 * DLL's evaluation order) plus the existing MASM kernels. */
void bink_rdft_orig(int n, int isgn, float* a, int* ip, float* w)
{
    bink_rdft(n, isgn, a, ip, w);
}
