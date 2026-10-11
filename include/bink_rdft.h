#pragma once
// ============================================================================
// bink_rdft.h — Ooura split-radix real DFT (rdft), float precision
//
// Clean-room C port of the Ooura FFT package rdft module — the exact
// transform kernel compiled into orig binkw32 1.0q (function map:
// bink_rdft = sub_100241E0, makewt = sub_10024320, makect = sub_10024480,
// cftfsub = sub_10024510, cftbsub = sub_10024640, rftfsub = sub_10028710,
// rftbsub = sub_100287D0). Table generation uses orig-exact double trig.
//
// Ooura packed convention (n power of 2, n >= 4):
//   a[2k] = R[k], a[2k+1] = I[k]  (0 <= k < n/2), a[1] = R[n/2]
//   ip[0] = 0 before first call (tables built lazily)
//   ip length >= 2 + sqrt(n/2) + pad (use 48+)
//   w length >= n/2 + 1 (use n/2 + 8)
//   inverse (isgn=-1) output is unscaled (Ooura IRDFT = 1/2 * full IFFT sum)
// ============================================================================

#ifdef __cplusplus
extern "C" {
#endif

void bink_rdft(int n, int isgn, float* a, int* ip, float* w);

#ifdef __cplusplus
}
#endif
