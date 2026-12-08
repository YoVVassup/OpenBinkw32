; rftbsub.asm - transcription of orig rftbsub (0x100287D0)
;
;     void rftbsub_masm(int n, float* a, int nc, float* c)     ; 4 args, cdecl
;
; Same x87 evaluation model as rftfsub (see src/rftfsub.asm): orig rounds only
; yr through the float spill slot [esp+14h] and keeps yi in the FPU at extended
; precision for both of its subtractions (a[j+1] -= yi, a[k+1] -= yi).
; Rounding yi to float first is what produced the 1-ulp mismatches.
;
; Butterfly block (orig):
;     yr = xr*wkr + xi*wki      -> fld st(0); fmul st,st(3); fld st(2);
;                                  fmul st,st(5); faddp st(1),st; fstp float
;     yi = wkr*xi - xr*wki      -> fmulp st(3),st; fmul st,st(1);
;                                  fsubp st(2),st; fstp st(0)   (yi left in ST0)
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

PUBLIC rftbsub_masm
rftbsub_masm:
    mov     eax, dword ptr [esp+0Ch]     ; nc
    add     eax, eax                     ; 2*nc
    push    ebx
    mov     ebx, dword ptr [esp+8]       ; n
    sar     ebx, 1                       ; m = n >> 1
    cdq
    idiv    ebx                          ; eax = ks = 2*nc / m
    cmp     ebx, 2
    jle     L_rftb_done                  ; m <= 2: nothing to do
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

L_rftb_loop:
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
    fld     st(0)                        ; xi
    fmul    st, st(3)                    ; xi*wki
    fld     st(2)                        ; xr
    fmul    st, st(5)                    ; xr*wkr
    faddp   st(1), st                    ; yr = xi*wki + xr*wkr
    fstp    dword ptr [esp+14h]          ; round yr to float
    fmulp   st(3), st                    ; ST3 = wkr*xi, pop
    fmul    st, st(1)                    ; xr*wki
    fsubp   st(2), st                    ; yi = wkr*xi - xr*wki
    fstp    st(0)                        ; drop wki, yi back in ST(0)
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
    jne     L_rftb_loop

    pop     edi
    pop     esi
    pop     ebp
L_rftb_done:
    pop     ebx
    ret

END
