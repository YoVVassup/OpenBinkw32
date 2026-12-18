// ============================================================================
// bink_rdft.c — Ooura split-radix real DFT (rdft), float precision
// ============================================================================

#include "bink_rdft.h"
#include <math.h>

#ifndef BINK_NOINLINE
#define BINK_NOINLINE
#endif

static const float half_f = 0.5f;
static const double half_d = 0.5;

static void makewt(int nw, int* ip, float* w);
static void makect(int nc, int* ip, float* c, int cP);
static void rftfsub(int n, float* a, int nc, float* c, int cP);
static void rftbsub(int n, float* a, int nc, float* c, int cP);

extern void rftfsub_masm(int n, float* a, int nc, float* c);
extern void rftbsub_masm(int n, float* a, int nc, float* c);

static void rftfsub(int n, float* a, int nc, float* c, int cP)
{
    rftfsub_masm(n, a, nc, c + cP);
}

static void rftbsub(int n, float* a, int nc, float* c, int cP)
{
    rftbsub_masm(n, a, nc, c + cP);
}

extern void cftfsub_masm(int n, float* a, int* ip, int nw, float* w);
extern void cftbsub_masm(int n, float* a, int* ip, int nw, float* w);

void bink_rdft(int n, int isgn, float* a, int* ip, float* w)
{
    int nw, nc;

    nw = ip[0];
    if (n > (nw << 2)) {
        nw = n >> 2;
        makewt(nw, ip, w);
    }
    nc = ip[1];
    if (n > (nc << 2)) {
        nc = n >> 2;
        makect(nc, ip, w, nw);
    }
    if (isgn >= 0) {
        if (n > 4) {
            cftfsub_masm(n, a, ip + 2, nw, w);
            rftfsub(n, a, nc, w, nw);
        } else if (n == 4) {
            cftfsub_masm(n, a, ip + 2, nw, w);
        }
        {
            float* ap = a;
            // orig 0x1002429B-0x100242A8
            __asm {
                mov   eax, dword ptr [ap]
                fld   dword ptr [eax]       ; a[0]
                fsub  dword ptr [eax + 4]   ; a[0]-a[1]
                fld   dword ptr [eax]       ; a[0]
                fadd  dword ptr [eax + 4]   ; a[0]+a[1]
                fstp  dword ptr [eax]       ; a[0] = sum
                fstp  dword ptr [eax + 4]   ; a[1] = diff
            }
        }
    } else {
        {
            float* ap = a;
            // orig 0x100242B6-0x100242CA
            __asm {
                mov   eax, dword ptr [ap]
                fld   dword ptr [eax]
                fsub  dword ptr [eax + 4]
                fmul  dword ptr [half_f]
                fst   dword ptr [eax + 4]
                fld   dword ptr [eax]
                fsub  st(0), st(1)
                fstp  dword ptr [eax]
                fstp  st(0)
            }
        }
        if (n > 4) {
            rftbsub(n, a, nc, w, nw);
            cftbsub_masm(n, a, ip + 2, nw, w);
        } else if (n == 4) {
            cftbsub_masm(n, a, ip + 2, nw, w);
        }
    }
}

static void makewt(int nw, int* ip, float* w)
{
    int j, nwh, nw0, nw1;
    float delta, wn4r;
    static const float three_f = 3.0f;
    static const float six_f = 6.0f;

    ip[0] = nw;
    ip[1] = 1;
    if (nw <= 2) return;

    nwh = nw >> 1;
    delta = (float)(atan2(1.0, 1.0) / (double)nwh);

    // orig 0x10024361-0x1002436B
    __asm {
        fild  dword ptr [nwh]
        fmul  dword ptr [delta]
        fcos
        fstp  dword ptr [wn4r]
    }

    w[0] = 1.0f;
    w[1] = wn4r;  // NOLINT(clang-analyzer-core.uninitialized.Assign) -- wn4r is written by the preceding fcos/fstp inline asm

    if (nwh >= 4) {
        // orig 0x10024378-0x10024386, 0x10024389-0x1002439B
        __asm {
            mov   eax, dword ptr [w]
            add   eax, 8
            fld   dword ptr [delta]
            fadd  st(0), st(0)
            fcos
            fdivr qword ptr [half_d]
            fstp  dword ptr [eax]

            mov   eax, dword ptr [w]
            add   eax, 12
            fld   dword ptr [delta]
            fmul  dword ptr [six_f]
            fcos
            fdivr qword ptr [half_d]
            fstp  dword ptr [eax]
        }
    }

    for (j = 4; j < nwh; j += 4) {
        float t0, t1, t2, t3;
        // orig 0x100243AE-0x100243DF
        __asm {
            fild  dword ptr [j]
            fmul  dword ptr [delta]
            fld   st(0)
            fcos
            fstp  dword ptr [t0]
            fld   st(0)
            fsin
            fstp  dword ptr [t1]
            fmul  dword ptr [three_f]
            fld   st(0)
            fcos
            fstp  dword ptr [t2]
            fsin
            fstp  dword ptr [t3]
        }
        w[j]     = t0;
        w[j + 1] = t1;
        w[j + 2] = t2;
        w[j + 3] = t3;
    }

    nw0 = 0;
    while (nwh > 2) {
        nw1 = nw0 + nwh;
        nwh >>= 1;
        w[nw1]     = 1.0f;
        w[nw1 + 1] = wn4r;
        if (nwh >= 4) {
            float wk1r = w[nw0 + 4];
            float wk3r = w[nw0 + 6];
            float* dp2 = w + nw1 + 2;
            float* dp3 = w + nw1 + 3;
            // orig 0x1002440B-0x10024419
            __asm {
                mov   eax, dword ptr [dp2]
                fld   dword ptr [half_f]
                fld   dword ptr [wk1r]
                fdivp st(1), st(0)
                fstp  dword ptr [eax]
            }
            // orig 0x1002441D-0x10024429
            __asm {
                mov   eax, dword ptr [dp3]
                fld   dword ptr [half_f]
                fld   dword ptr [wk3r]
                fdivp st(1), st(0)
                fstp  dword ptr [eax]
            }
        }
        for (j = 4; j < nwh; j += 4) {
            float wk1r = w[nw0 + 2 * j];
            float wk1i = w[nw0 + 2 * j + 1];
            float wk3r = w[nw0 + 2 * j + 2];
            float wk3i = w[nw0 + 2 * j + 3];
            w[nw1 + j]     = wk1r;
            w[nw1 + j + 1] = wk1i;
            w[nw1 + j + 2] = wk3r;
            w[nw1 + j + 3] = wk3i;
        }
        nw0 = nw1;
    }
}

static BINK_NOINLINE void makect(int nc, int* ip, float* c, int cP)
{
    int j, nch;
    float delta, v6, v6half;
    float* cp = c + cP;

    ip[1] = nc;
    if (nc <= 1) return;

    nch = nc >> 1;
    delta = (float)(atan2(1.0, 1.0) / (double)nch);

    // orig 0x100244B7-0x100244C7
    __asm {
        fild  dword ptr [nch]
        fmul  dword ptr [delta]
        fcos
        fstp  dword ptr [v6]
    }
    cp[0] = v6;  // NOLINT(clang-analyzer-core.uninitialized.Assign) -- v6 is written by the preceding fcos/fstp inline asm

    // orig 0x100244C5-0x100244CF
    __asm {
        fld   dword ptr [v6]
        fmul  dword ptr [half_f]
        fstp  dword ptr [v6half]
    }
    cp[nch] = v6half;

    if (nch > 1) {
        for (j = 1; j < nch; j++) {
            float cos_val, sin_val;
            // orig 0x100244DB-0x10024505
            __asm {
                fild  dword ptr [j]
                fmul  dword ptr [delta]
                fld   st(0)
                fcos
                fmul  qword ptr [half_d]
                fstp  dword ptr [cos_val]
                fsin
                fmul  qword ptr [half_d]
                fstp  dword ptr [sin_val]
            }
            cp[j] = cos_val;
            cp[nc - j] = sin_val;
        }
    }
}
