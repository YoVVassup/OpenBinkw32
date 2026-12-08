; bitrv2.asm - transcription of orig bitrv2 (Ooura radix-2 bit-reversal)
; Located at 0x10024770 in orig binkw32 1.0q; called only from cftfsub.
;
; TRUE PROTOTYPE (verified against the DLL, see tools/bitrv2_test.c):
;     void bitrv2_masm(int n, int* ip, float* a)      ; 3 args, cdecl
;
;   arg1 n  -> [esp+0Ch] at entry   (loaded into esi via [esp+28h] after 3 pushes)
;   arg2 ip -> [esp+08h] at entry   (loaded into edx at [esp+20h] after sub esp,18h)
;   arg3 a  -> [esp+10h] at entry   (loaded into ecx from [esp+34h] after 4 pushes)
;
; The body first builds a bit-reversal index table in `ip` (ip[0]=0, then
;   while ((m<<3) < l) { l >>= 1; ip[m+j] = ip[j] + l; m <<= 1; })
; and then permutes the float array `a` using those indices. That is Ooura's
; bitrv2 - the old-rdft bit-reversal step - not a twiddle butterfly: it takes an
; `ip` scratch table, not a `w` twiddle array, so it is not a drop-in for any
; cftmdl-style routine.
;
; All addressing is [reg + index*4], i.e. index units are 4-byte elements:
; aP/wP style C offsets in float/int units must be applied as `a + aP` with no
; extra *4 or /4. Calling this with only 2 arguments leaves the 3rd slot read as
; garbage (ecx) and the `fld dword ptr [ecx+eax*4]` in the loop faults.
.586
.model flat, c

.code

PUBLIC bitrv2_masm
bitrv2_masm:
    sub esp, 18h
    ; edx = ip scratch table (2nd param, at [esp+20h] after sub)
    mov edx, dword ptr [esp+20h]
    push ebx
    push ebp
    push esi
    mov esi, dword ptr [esp+28h]
    cmp esi, 8
    mov ebp, 1
    push edi
    mov dword ptr [edx], 0
    mov dword ptr [esp+14h], ebp
    jle L_47C0

L_4793:
    sar esi, 1
L_4795:
    test ebp, ebp
    jle L_47AF
    mov eax, edx
    lea ecx, [edx+ebp*4]
    mov edi, ebp
L_47A0:
    mov ebx, esi
    add ebx, dword ptr [eax]
    add eax, 4
    mov dword ptr [ecx], ebx
    add ecx, 4
    dec edi
    jne L_47A0
L_47AF:
    shl ebp, 1
    lea eax, [ebp*8]
    cmp eax, esi
    jl L_4793
    mov dword ptr [esp+14h], ebp

L_47C0:
    lea ecx, [ebp*8]
    cmp ecx, esi
    lea ebx, [ebp+ebp]
    jne L_495C

    xor eax, eax
    cmp ebp, eax
    mov dword ptr [esp+2Ch], eax
    jle L_4A30

    mov ecx, dword ptr [esp+34h]
    mov edi, edx
    mov dword ptr [esp+18h], eax
    mov dword ptr [esp+24h], edi
    jmp L_47F5

L_47F1:
    mov edx, dword ptr [esp+30h]

L_47F5:
    test eax, eax
    jle L_4902
    mov ebp, dword ptr [edi]
    lea edi, [ebx+ebx]
    lea esi, [ebx+ebp]
    mov dword ptr [esp+1Ch], edi
    add edi, ebp
    mov dword ptr [esp+10h], edx
    lea edx, [ecx+ebp*4]
    lea ebp, [ebp+ebx*2]
    add ebx, ebp
    mov ebp, dword ptr [esp+2Ch]
    lea esi, [ecx+esi*4]
    lea edi, [ecx+edi*4]
    lea ebx, [ecx+ebx*4]
    mov dword ptr [esp+20h], ebp
    jmp L_482F

L_482B:
    mov eax, dword ptr [esp+18h]

L_482F:
    fld dword ptr [edx]
    mov ebp, dword ptr [esp+10h]
    add eax, dword ptr [ebp]
    mov ebp, dword ptr [edx+4]
    fld dword ptr [ecx+eax*4+4]
    mov dword ptr [esp+34h], ebp
    fld dword ptr [ecx+eax*4]
    mov ebp, dword ptr [esp+1Ch]
    fstp dword ptr [edx]
    add edx, 8
    fstp dword ptr [edx-4]
    add esi, 8
    add edi, 8
    fstp dword ptr [ecx+eax*4]
    add ebx, 8
    fld dword ptr [esp+34h]
    fstp dword ptr [ecx+eax*4+4]
    add eax, ebp
    fld dword ptr [esi-8]
    mov ebp, dword ptr [esi-4]
    fld dword ptr [ecx+eax*4+4]
    mov dword ptr [esp+34h], ebp
    fld dword ptr [ecx+eax*4]
    mov ebp, dword ptr [esp+14h]
    fstp dword ptr [esi-8]
    add ebp, ebp
    fstp dword ptr [esi-4]
    fstp dword ptr [ecx+eax*4]
    fld dword ptr [esp+34h]
    fstp dword ptr [ecx+eax*4+4]
    sub eax, ebp
    fld dword ptr [edi-8]
    mov ebp, dword ptr [edi-4]
    fld dword ptr [ecx+eax*4+4]
    mov dword ptr [esp+34h], ebp
    fld dword ptr [ecx+eax*4]
    mov ebp, dword ptr [esp+1Ch]
    fstp dword ptr [edi-8]
    fstp dword ptr [edi-4]
    fstp dword ptr [ecx+eax*4]
    fld dword ptr [esp+34h]
    fstp dword ptr [ecx+eax*4+4]
    add eax, ebp
    fld dword ptr [ebx-8]
    mov ebp, dword ptr [ebx-4]
    fld dword ptr [ecx+eax*4+4]
    mov dword ptr [esp+34h], ebp
    fld dword ptr [ecx+eax*4]
    mov ebp, dword ptr [esp+10h]
    fstp dword ptr [ebx-8]
    add ebp, 4
    fstp dword ptr [ebx-4]
    mov dword ptr [esp+10h], ebp
    fstp dword ptr [ecx+eax*4]
    fld dword ptr [esp+34h]
    fstp dword ptr [ecx+eax*4+4]
    mov eax, dword ptr [esp+20h]
    dec eax
    mov dword ptr [esp+20h], eax
    jne L_482B

    mov edi, dword ptr [esp+24h]
    mov eax, dword ptr [esp+18h]
    mov ebp, dword ptr [esp+14h]

L_4902:
    mov ebx, dword ptr [edi]
    mov edx, eax
    add edx, ebx
    lea ebx, [ebp+ebp]
    add edx, ebx
    fld dword ptr [ecx+edx*4]
    lea esi, [edx+ebx]
    fld dword ptr [ecx+edx*4+4]
    add edi, 4
    fstp dword ptr [esp+34h]
    add eax, 2
    fld dword ptr [ecx+esi*4+4]
    mov dword ptr [esp+24h], edi
    fld dword ptr [ecx+esi*4]
    mov dword ptr [esp+18h], eax
    fstp dword ptr [ecx+edx*4]
    fstp dword ptr [ecx+edx*4+4]
    mov edx, dword ptr [esp+2Ch]
    inc edx
    cmp edx, ebp
    fstp dword ptr [ecx+esi*4]
    fld dword ptr [esp+34h]
    mov dword ptr [esp+2Ch], edx
    fstp dword ptr [ecx+esi*4+4]
    jl L_47F1

    pop edi
    pop esi
    pop ebp
    pop ebx
    add esp, 18h
    ret

; Alternate path
L_495C:
    mov ebx, 1
    cmp ebp, ebx
    mov dword ptr [esp+2Ch], ebx
    jle L_4A30
    mov ecx, dword ptr [esp+34h]
    lea eax, [edx+4]
    mov dword ptr [esp+10h], 2
    mov dword ptr [esp+18h], eax
L_4980:
    mov eax, dword ptr [esp+10h]
    test eax, eax
    jle L_4A0D
    mov edi, edx
    mov edx, dword ptr [esp+18h]
    mov eax, dword ptr [edx]
    lea edx, [ecx+eax*4]
    lea eax, [eax+ebp*2]
    lea esi, [ecx+eax*4]
    mov dword ptr [esp+24h], ebx
L_49A1:
    fld dword ptr [edx]
    mov ebx, dword ptr [edi]
    mov eax, dword ptr [esp+10h]
    add eax, ebx
    fld dword ptr [ecx+eax*4+4]
    mov ebx, dword ptr [edx+4]
    fld dword ptr [ecx+eax*4]
    mov dword ptr [esp+34h], ebx
    fstp dword ptr [edx]
    lea ebx, [ebp+ebp]
    fstp dword ptr [edx+4]
    add edx, 8
    add esi, 8
    fstp dword ptr [ecx+eax*4]
    add edi, 4
    fld dword ptr [esp+34h]
    fstp dword ptr [ecx+eax*4+4]
    add eax, ebx
    fld dword ptr [esi-8]
    mov ebx, dword ptr [esi-4]
    fld dword ptr [ecx+eax*4+4]
    mov dword ptr [esp+34h], ebx
    fld dword ptr [ecx+eax*4]
    fstp dword ptr [esi-8]
    fstp dword ptr [esi-4]
    fstp dword ptr [ecx+eax*4]
    fld dword ptr [esp+34h]
    fstp dword ptr [ecx+eax*4+4]
    mov eax, dword ptr [esp+24h]
    dec eax
    mov dword ptr [esp+24h], eax
    jne L_49A1
    mov ebx, dword ptr [esp+2Ch]
    mov edx, dword ptr [esp+30h]
L_4A0D:
    mov edi, dword ptr [esp+10h]
    mov esi, dword ptr [esp+18h]
    inc ebx
    add edi, 2
    add esi, 4
    cmp ebx, ebp
    mov dword ptr [esp+2Ch], ebx
    mov dword ptr [esp+10h], edi
    mov dword ptr [esp+18h], esi
    jl L_4980
L_4A30:
    pop edi
    pop esi
    pop ebp
    pop ebx
    add esp, 18h
    ret


END
END
