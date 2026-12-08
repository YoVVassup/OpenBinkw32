; rftfsub.asm - transcription of orig rftfsub (0x10028710)
;
;     void rftfsub_masm(int n, float* a, int nc, float* c)     ; 4 args, cdecl
;
; Hand-written to reproduce orig's exact x87 evaluation order. The C version
; rounds every local to float before use, but orig keeps several intermediates
; in the FPU:
;
;   * wkr = 0.5f - c[nc - kk]      stays unrounded in ST(3)
;   * yi  = wkr*xi + wki*xr        stays unrounded on the stack and is
;                                  subtracted from a[j+1] and a[k+1] directly
;   * only yr is rounded to float (fstp dword [esp+14h], then reloaded)
;
; That single unrounded `yi` is what produced the 1-ulp mismatches (~1.2e-7),
; so this file must be used for the scalar path instead of the C body.
;
; Stack slots (esp = E at entry): [E+4]=n  [E+8]=a  [E+0Ch]=nc  [E+10h]=c
; Locals after the four pushes (esp = E-10h):
;   [esp+18h] = E+8  -> a slot, reused for the -ks*4 byte step
;   [esp+14h] = E+4  -> n slot, reused for the rounded float yr
.586
.model flat, c

.data
ALIGN 4
flt_half DD 3F000000h       ; 0.5f, orig constant at 0x10037D38

.code

PUBLIC rftfsub_masm
rftfsub_masm:
    mov     eax, dword ptr [esp+0Ch]     ; nc
    add     eax, eax                     ; 2*nc
    push    ebx
    mov     ebx, dword ptr [esp+8]       ; n
    sar     ebx, 1                       ; m = n >> 1
    cdq
    idiv    ebx                          ; eax = ks = 2*nc / m
    cmp     ebx, 2
    jle     L_rftf_done                  ; m <= 2: nothing to do
    mov     edx, dword ptr [esp+0Ch]     ; a
    push    ebp
    lea     ebp, [eax*4]                 ; +ks*4 : wki index step
    neg     eax
    shl     eax, 2                       ; -ks*4 : wkr index step
    mov     dword ptr [esp+10h], eax     ; (a slot) = -ks*4
    mov     eax, dword ptr [esp+0Ch]     ; n
    push    esi
    lea     ecx, [edx+8]                 ; &a[2]
    lea     eax, [edx+eax*4-8]           ; &a[n-2]
    mov     edx, dword ptr [esp+18h]     ; nc
    push    edi
    mov     edi, dword ptr [esp+20h]     ; c
    lea     esi, [edi+edx*4]             ; &c[nc]
    lea     edx, [ebx-1]
    shr     edx, 1                       ; loop count = (m-1) >> 1

L_rftf_loop:
    mov     ebx, dword ptr [esp+18h]     ; -ks*4
    fld     dword ptr flt_half
    fsub    dword ptr [esi+ebx]          ; wkr = 0.5 - c[nc-kk]   (unrounded)
    add     esi, ebx
    fld     dword ptr [edi+ebp]          ; wki = c[kk]             (unrounded)
    add     edi, ebp
    fld     dword ptr [ecx]              ; a[j]
    sub     eax, 8
    fsub    dword ptr [eax+8]            ; xr = a[j] - a[k]
    add     ecx, 8
    dec     edx
    fld     dword ptr [eax+0Ch]          ; a[k+1]
    fadd    dword ptr [ecx-4]            ; xi = a[k+1] + a[j+1]
    fld     st(1)                        ; xr
    fmul    st, st(4)                    ; xr*wkr
    fld     st(1)                        ; xi
    fmul    st, st(4)                    ; xi*wki
    fsubp   st(1), st                    ; yr = xr*wkr - xi*wki
    fstp    dword ptr [esp+14h]          ; round yr to float
    fxch    st(1)
    fmul    st, st(2)                    ; xr*wki
    fxch    st(1)
    fmul    st, st(3)                    ; xi*wkr
    faddp   st(1), st                    ; yi = xr*wki + xi*wkr
    fstp    st(2)                        ; stash yi, pop wki
    fstp    st(0)                        ; pop wki, yi back in ST(0)
    fld     dword ptr [ecx-8]
    fsub    dword ptr [esp+14h]
    fstp    dword ptr [ecx-8]            ; a[j]   -= yr
    fld     dword ptr [ecx-4]
    fsub    st, st(1)                    ; a[j+1] - yi  (yi unrounded)
    fstp    dword ptr [ecx-4]
    fld     dword ptr [esp+14h]
    fadd    dword ptr [eax+8]
    fstp    dword ptr [eax+8]            ; a[k]   += yr
    fld     dword ptr [eax+0Ch]
    fsub    st, st(1)                    ; a[k+1] - yi  (yi unrounded)
    fstp    dword ptr [eax+0Ch]
    fstp    st(0)                        ; pop yi
    jne     L_rftf_loop

    pop     edi
    pop     esi
    pop     ebp
L_rftf_done:
    pop     ebx
    ret

END
