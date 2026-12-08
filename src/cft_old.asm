; ============================================================================
; cft_old.asm - GENERATED, do not edit by hand
;
; Old-Ooura rdft butterfly kernels transcribed from binkw32 1.0q:
; cftfsub/cftbsub and everything they recurse into (cftmdl1, cftf1st,
; cftrec1-4, cftexp1/2, cftfx41, cftf081/082/161/162, small kernel bit-reversals).
; Calls to 0x10024770 (bitrv2) and 0x10025970 (cftb1st) go to the hand
; written src/bitrv2.asm and src/cftb1st.asm.
;
; Regenerate:
;   dumpbin /nologo /disasm binkw32_1.0q.dll > dis.txt
;   python tools/dumpbin_to_masm.py dis.txt src/cft_old.asm \
;          10024510 10028710 10024770-10024A40 10025970-10026280
;
; Labels are fn_<address>; the comment above each entry names the routine
; (FUNC_NAMES in the generator). Only cftfsub_masm / cftbsub_masm are public.
; Check a regeneration with tools/cmp_insns.py (expect 4542 instructions).
; ============================================================================
.586
.model flat, c

EXTERN bitrv2_masm:PROC
EXTERN cftb1st_masm:PROC

.data
ALIGN 4
flt_one DD 3F800000h

.code

; ---- cftfsub (orig 10024510) ----
PUBLIC cftfsub_masm
cftfsub_masm:
fn_10024510:
    push     esi
    push     edi
    mov      edi, dword ptr [esp+0Ch]
    cmp      edi, 20h
    jle      fn_100245C9
    mov      ecx, dword ptr [esp+1Ch]
    push     ebx
    mov      ebx, dword ptr [esp+14h]
    push     ebp
    mov      ebp, dword ptr [esp+20h]
    mov      esi, edi
    sar      esi, 2
    mov      eax, ebp
    sub      eax, esi
    lea      edx, [ecx+eax*4]
    push     edx
    push     ebx
    push     edi
    call     fn_10025070
    add      esp, 0Ch
    cmp      edi, 200h
    jle      fn_10024591
    mov      eax, dword ptr [esp+24h]
    push     eax
    push     ebp
    push     ebx
    push     esi
    call     fn_10026280
    mov      ecx, dword ptr [esp+34h]
    push     ecx
    push     ebp
    lea      edx, [ebx+esi*4]
    push     edx
    push     esi
    call     fn_10026320
    mov      eax, dword ptr [esp+44h]
    push     eax
    push     ebp
    lea      ecx, [ebx+esi*8]
    push     ecx
    push     esi
    call     fn_10026280
    mov      edx, dword ptr [esp+54h]
    push     edx
    lea      eax, [esi+esi*2]
    push     ebp
    lea      ecx, [ebx+eax*4]
    push     ecx
    push     esi
    call     fn_10026280
    add      esp, 40h
    jmp      fn_100245B5
fn_10024591:
    cmp      esi, 20h
    jle      fn_100245A5
    mov      edx, dword ptr [esp+24h]
    push     edx
    push     ebp
    push     ebx
    push     edi
    call     fn_100263C0
    jmp      fn_100245B2
fn_100245A5:
    mov      eax, dword ptr [esp+24h]
    push     eax
    push     ebp
    push     ebx
    push     edi
    call     fn_100272A0
fn_100245B2:
    add      esp, 10h
fn_100245B5:
    mov      ecx, dword ptr [esp+1Ch]
    push     ebx
    push     ecx
    push     edi
    call     bitrv2_masm
    add      esp, 0Ch
    pop      ebp
    pop      ebx
    pop      edi
    pop      esi
    ret     
fn_100245C9:
    cmp      edi, 8
    jle      fn_1002460D
    cmp      edi, 20h
    mov      edx, dword ptr [esp+1Ch]
    jne      fn_100245F6
    mov      eax, dword ptr [esp+18h]
    mov      esi, dword ptr [esp+10h]
    lea      ecx, [edx+eax*4-20h]
    push     ecx
    push     esi
    call     fn_100273E0
    push     esi
    call     fn_10024D50
    add      esp, 0Ch
    pop      edi
    pop      esi
    ret     
fn_100245F6:
    mov      esi, dword ptr [esp+10h]
    push     edx
    push     esi
    call     fn_100280E0
    push     esi
    call     fn_10024F80
    add      esp, 0Ch
    pop      edi
    pop      esi
    ret     
fn_1002460D:
    jne      fn_1002461F
    mov      eax, dword ptr [esp+10h]
    push     eax
    call     fn_10028580
    add      esp, 4
    pop      edi
    pop      esi
    ret     
fn_1002461F:
    cmp      edi, 4
    jne      fn_10024631
    mov      ecx, dword ptr [esp+10h]
    push     ecx
    call     fn_100286E0
    add      esp, 4
fn_10024631:
    pop      edi
    pop      esi
    ret     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     

; ---- cftbsub (orig 10024640) ----
PUBLIC cftbsub_masm
cftbsub_masm:
fn_10024640:
    push     esi
    push     edi
    mov      edi, dword ptr [esp+0Ch]
    cmp      edi, 20h
    jle      fn_100246F9
    mov      ecx, dword ptr [esp+1Ch]
    push     ebx
    mov      ebx, dword ptr [esp+14h]
    push     ebp
    mov      ebp, dword ptr [esp+20h]
    mov      esi, edi
    sar      esi, 2
    mov      eax, ebp
    sub      eax, esi
    lea      edx, [ecx+eax*4]
    push     edx
    push     ebx
    push     edi
    call     cftb1st_masm
    add      esp, 0Ch
    cmp      edi, 200h
    jle      fn_100246C1
    mov      eax, dword ptr [esp+24h]
    push     eax
    push     ebp
    push     ebx
    push     esi
    call     fn_10026280
    mov      ecx, dword ptr [esp+34h]
    push     ecx
    push     ebp
    lea      edx, [ebx+esi*4]
    push     edx
    push     esi
    call     fn_10026320
    mov      eax, dword ptr [esp+44h]
    push     eax
    push     ebp
    lea      ecx, [ebx+esi*8]
    push     ecx
    push     esi
    call     fn_10026280
    mov      edx, dword ptr [esp+54h]
    push     edx
    lea      eax, [esi+esi*2]
    push     ebp
    lea      ecx, [ebx+eax*4]
    push     ecx
    push     esi
    call     fn_10026280
    add      esp, 40h
    jmp      fn_100246E5
fn_100246C1:
    cmp      esi, 20h
    jle      fn_100246D5
    mov      edx, dword ptr [esp+24h]
    push     edx
    push     ebp
    push     ebx
    push     edi
    call     fn_100263C0
    jmp      fn_100246E2
fn_100246D5:
    mov      eax, dword ptr [esp+24h]
    push     eax
    push     ebp
    push     ebx
    push     edi
    call     fn_100272A0
fn_100246E2:
    add      esp, 10h
fn_100246E5:
    mov      ecx, dword ptr [esp+1Ch]
    push     ebx
    push     ecx
    push     edi
    call     fn_10024A40
    add      esp, 0Ch
    pop      ebp
    pop      ebx
    pop      edi
    pop      esi
    ret     
fn_100246F9:
    cmp      edi, 8
    jle      fn_1002473D
    cmp      edi, 20h
    mov      edx, dword ptr [esp+1Ch]
    jne      fn_10024726
    mov      eax, dword ptr [esp+18h]
    mov      esi, dword ptr [esp+10h]
    lea      ecx, [edx+eax*4-20h]
    push     ecx
    push     esi
    call     fn_100273E0
    push     esi
    call     fn_10024E40
    add      esp, 0Ch
    pop      edi
    pop      esi
    ret     
fn_10024726:
    mov      esi, dword ptr [esp+10h]
    push     edx
    push     esi
    call     fn_100280E0
    push     esi
    call     fn_10024FE0
    add      esp, 0Ch
    pop      edi
    pop      esi
    ret     
fn_1002473D:
    jne      fn_1002474F
    mov      eax, dword ptr [esp+10h]
    push     eax
    call     fn_10028630
    add      esp, 4
    pop      edi
    pop      esi
    ret     
fn_1002474F:
    cmp      edi, 4
    jne      fn_10024761
    mov      ecx, dword ptr [esp+10h]
    push     ecx
    call     fn_100286E0
    add      esp, 4
fn_10024761:
    pop      edi
    pop      esi
    ret     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     

; ---- cftmdl1 (orig 10024A40) ----
fn_10024A40:
    sub      esp, 18h
    mov      eax, dword ptr [esp+20h]
    push     ebx
    push     ebp
    push     esi
    mov      esi, dword ptr [esp+28h]
    cmp      esi, 8
    push     edi
    mov      edi, 1
    mov      dword ptr [eax], 0
    mov      dword ptr [esp+18h], edi
    jle      fn_10024A90
fn_10024A63:
    sar      esi, 1
    test     edi, edi
    jle      fn_10024A7F
    mov      ecx, eax
    lea      edx, [eax+edi*4]
    mov      ebx, edi
fn_10024A70:
    mov      ebp, dword ptr [ecx]
    add      ebp, esi
    mov      dword ptr [edx], ebp
    add      ecx, 4
    add      edx, 4
    dec      ebx
    jne      fn_10024A70
fn_10024A7F:
    shl      edi, 1
    lea      ecx, [edi*8+00000000h]
    cmp      ecx, esi
    jl       fn_10024A63
    mov      dword ptr [esp+18h], edi
fn_10024A90:
    lea      ecx, [edi*8+00000000h]
    cmp      ecx, esi
    lea      edx, [edi+edi]
    jne      fn_10024C4B
    xor      ebx, ebx
    cmp      edi, ebx
    mov      dword ptr [esp+2Ch], ebx
    jle      fn_10024D44
    mov      ebp, eax
    mov      eax, dword ptr [esp+34h]
    mov      dword ptr [esp+14h], ebx
    mov      dword ptr [esp+24h], ebp
fn_10024ABE:
    test     ebx, ebx
    jle      fn_10024BDB
    mov      ecx, dword ptr [esp+30h]
    mov      dword ptr [esp+10h], ecx
    mov      ecx, dword ptr [ebp]
    lea      edi, [ecx+edx]
    lea      ebx, [ecx+edx*2]
    lea      esi, [eax+ecx*4]
    lea      ecx, [ecx+edx*2]
    mov      ebp, edx
    add      ebp, ecx
    lea      ecx, [eax+ebp*4]
    mov      dword ptr [esp+1Ch], ecx
    mov      ecx, dword ptr [esp+2Ch]
    lea      edi, [eax+edi*4]
    lea      ebx, [eax+ebx*4]
    mov      dword ptr [esp+20h], ecx
fn_10024AF6:
    fld      dword ptr [esi]
    mov      ebp, dword ptr [esp+10h]
    fld      dword ptr [esi+4]
    mov      ecx, dword ptr [esp+14h]
    fchs    
    add      ecx, dword ptr [ebp]
    fstp     dword ptr [esp+34h]
    lea      ebp, [edx+edx]
    fld      dword ptr [eax+ecx*4+4]
    add      esi, 8
    fchs    
    add      edi, 8
    fld      dword ptr [eax+ecx*4]
    add      ebx, 8
    fstp     dword ptr [esi-8]
    fstp     dword ptr [esi-4]
    fstp     dword ptr [eax+ecx*4]
    fld      dword ptr [esp+34h]
    fstp     dword ptr [eax+ecx*4+4]
    add      ecx, ebp
    fld      dword ptr [edi-8]
    fld      dword ptr [edi-4]
    fchs    
    fstp     dword ptr [esp+34h]
    fld      dword ptr [eax+ecx*4+4]
    fchs    
    fld      dword ptr [eax+ecx*4]
    fstp     dword ptr [edi-8]
    fstp     dword ptr [edi-4]
    fstp     dword ptr [eax+ecx*4]
    fld      dword ptr [esp+34h]
    fstp     dword ptr [eax+ecx*4+4]
    sub      ecx, edx
    fld      dword ptr [ebx-8]
    fld      dword ptr [ebx-4]
    fchs    
    fstp     dword ptr [esp+34h]
    fld      dword ptr [eax+ecx*4+4]
    fchs    
    fld      dword ptr [eax+ecx*4]
    fstp     dword ptr [ebx-8]
    fstp     dword ptr [ebx-4]
    fstp     dword ptr [eax+ecx*4]
    fld      dword ptr [esp+34h]
    fstp     dword ptr [eax+ecx*4+4]
    add      ecx, ebp
    mov      ebp, dword ptr [esp+1Ch]
    fld      dword ptr [ebp]
    add      ebp, 8
    fld      dword ptr [ebp-4]
    mov      dword ptr [esp+1Ch], ebp
    fchs    
    fstp     dword ptr [esp+34h]
    fld      dword ptr [eax+ecx*4+4]
    fchs    
    fld      dword ptr [eax+ecx*4]
    fstp     dword ptr [ebp-8]
    fstp     dword ptr [ebp-4]
    mov      ebp, dword ptr [esp+10h]
    add      ebp, 4
    fstp     dword ptr [eax+ecx*4]
    mov      dword ptr [esp+10h], ebp
    fld      dword ptr [esp+34h]
    fstp     dword ptr [eax+ecx*4+4]
    mov      ecx, dword ptr [esp+20h]
    dec      ecx
    mov      dword ptr [esp+20h], ecx
    jne      fn_10024AF6
    mov      ebp, dword ptr [esp+24h]
    mov      ebx, dword ptr [esp+14h]
    mov      edi, dword ptr [esp+18h]
fn_10024BDB:
    mov      ecx, dword ptr [ebp]
    add      ecx, ebx
    fld      dword ptr [eax+ecx*4+4]
    lea      esi, [ecx+edx]
    fchs    
    add      ebp, 4
    fstp     dword ptr [eax+ecx*4+4]
    lea      ecx, [esi+edx]
    fld      dword ptr [eax+esi*4]
    add      ebx, 2
    fld      dword ptr [eax+esi*4+4]
    mov      dword ptr [esp+24h], ebp
    fchs    
    mov      dword ptr [esp+14h], ebx
    fstp     dword ptr [esp+34h]
    fld      dword ptr [eax+ecx*4+4]
    fchs    
    fld      dword ptr [eax+ecx*4]
    fstp     dword ptr [eax+esi*4]
    fstp     dword ptr [eax+esi*4+4]
    fstp     dword ptr [eax+ecx*4]
    fld      dword ptr [esp+34h]
    fstp     dword ptr [eax+ecx*4+4]
    add      ecx, edx
    fld      dword ptr [eax+ecx*4+4]
    fchs    
    fstp     dword ptr [eax+ecx*4+4]
    mov      ecx, dword ptr [esp+2Ch]
    inc      ecx
    cmp      ecx, edi
    mov      dword ptr [esp+2Ch], ecx
    jl       fn_10024ABE
    pop      edi
    pop      esi
    pop      ebp
    pop      ebx
    add      esp, 18h
    ret     
fn_10024C4B:
    cmp      edi, 1
    mov      ecx, dword ptr [esp+34h]
    fld      dword ptr [ecx+4]
    mov      dword ptr [esp+2Ch], 1
    fchs    
    fstp     dword ptr [ecx+4]
    fld      dword ptr [ecx+edx*4+4]
    fchs    
    fstp     dword ptr [ecx+edx*4+4]
    jle      fn_10024D44
    lea      esi, [eax+4]
    mov      ebp, 2
    mov      dword ptr [esp+20h], esi
    jmp      fn_10024C84
fn_10024C80:
    mov      eax, dword ptr [esp+30h]
fn_10024C84:
    test     ebp, ebp
    jle      fn_10024D0D
    mov      ebx, eax
    mov      eax, dword ptr [esi]
    lea      esi, [ecx+eax*4]
    add      eax, edx
    lea      edi, [ecx+eax*4]
    mov      eax, dword ptr [esp+2Ch]
    mov      dword ptr [esp+24h], eax
fn_10024CA0:
    fld      dword ptr [esi]
    mov      eax, dword ptr [ebx]
    fld      dword ptr [esi+4]
    add      eax, ebp
    fchs    
    add      esi, 8
    fstp     dword ptr [esp+34h]
    add      edi, 8
    fld      dword ptr [ecx+eax*4+4]
    add      ebx, 4
    fchs    
    fld      dword ptr [ecx+eax*4]
    fstp     dword ptr [esi-8]
    fstp     dword ptr [esi-4]
    fstp     dword ptr [ecx+eax*4]
    fld      dword ptr [esp+34h]
    fstp     dword ptr [ecx+eax*4+4]
    add      eax, edx
    fld      dword ptr [edi-8]
    fld      dword ptr [edi-4]
    fchs    
    fstp     dword ptr [esp+34h]
    fld      dword ptr [ecx+eax*4+4]
    fchs    
    fld      dword ptr [ecx+eax*4]
    fstp     dword ptr [edi-8]
    fstp     dword ptr [edi-4]
    fstp     dword ptr [ecx+eax*4]
    fld      dword ptr [esp+34h]
    fstp     dword ptr [ecx+eax*4+4]
    mov      eax, dword ptr [esp+24h]
    dec      eax
    mov      dword ptr [esp+24h], eax
    jne      fn_10024CA0
    mov      esi, dword ptr [esp+20h]
    mov      edi, dword ptr [esp+18h]
fn_10024D0D:
    mov      eax, dword ptr [esi]
    add      eax, ebp
    fld      dword ptr [ecx+eax*4+4]
    add      esi, 4
    fchs    
    add      ebp, 2
    fstp     dword ptr [ecx+eax*4+4]
    lea      eax, [edx+eax+1]
    fld      dword ptr [ecx+eax*4]
    lea      eax, [ecx+eax*4]
    fchs    
    mov      dword ptr [esp+20h], esi
    fstp     dword ptr [eax]
    mov      eax, dword ptr [esp+2Ch]
    inc      eax
    cmp      eax, edi
    mov      dword ptr [esp+2Ch], eax
    jl       fn_10024C80
fn_10024D44:
    pop      edi
    pop      esi
    pop      ebp
    pop      ebx
    add      esp, 18h
    ret     
    nop     
    nop     
    nop     
    nop     

; ---- cftf040 (orig 10024D50) ----
fn_10024D50:
    sub      esp, 24h
    mov      eax, dword ptr [esp+28h]
    fld      dword ptr [eax+8]
    mov      ecx, dword ptr [eax+0Ch]
    fld      dword ptr [eax+10h]
    mov      edx, dword ptr [eax+14h]
    fld      dword ptr [eax+40h]
    mov      dword ptr [esp], ecx
    mov      ecx, dword ptr [eax+18h]
    fstp     dword ptr [eax+8]
    fld      dword ptr [eax+44h]
    mov      dword ptr [esp+28h], edx
    mov      edx, dword ptr [eax+1Ch]
    fstp     dword ptr [eax+0Ch]
    fld      dword ptr [eax+20h]
    mov      dword ptr [esp+0Ch], ecx
    mov      ecx, dword ptr [eax+28h]
    fstp     dword ptr [eax+10h]
    fld      dword ptr [eax+24h]
    mov      dword ptr [esp+10h], edx
    mov      edx, dword ptr [eax+2Ch]
    fstp     dword ptr [eax+14h]
    fld      dword ptr [eax+60h]
    mov      dword ptr [esp+4], ecx
    mov      ecx, dword ptr [eax+38h]
    fstp     dword ptr [eax+18h]
    fld      dword ptr [eax+64h]
    mov      dword ptr [esp+8], edx
    mov      edx, dword ptr [eax+3Ch]
    fstp     dword ptr [eax+1Ch]
    mov      dword ptr [esp+1Ch], ecx
    mov      ecx, dword ptr [eax+58h]
    fstp     dword ptr [eax+20h]
    fld      dword ptr [eax+50h]
    mov      dword ptr [esp+20h], edx
    mov      edx, dword ptr [eax+5Ch]
    fstp     dword ptr [eax+28h]
    fld      dword ptr [eax+54h]
    mov      dword ptr [esp+14h], ecx
    mov      ecx, dword ptr [esp+28h]
    fstp     dword ptr [eax+2Ch]
    fld      dword ptr [eax+70h]
    mov      dword ptr [esp+18h], edx
    mov      edx, dword ptr [esp]
    fstp     dword ptr [eax+38h]
    fld      dword ptr [eax+74h]
    mov      dword ptr [eax+24h], ecx
    mov      ecx, dword ptr [esp+4]
    mov      dword ptr [eax+44h], edx
    mov      edx, dword ptr [esp+8]
    fstp     dword ptr [eax+3Ch]
    mov      dword ptr [eax+50h], ecx
    mov      ecx, dword ptr [esp+0Ch]
    fstp     dword ptr [eax+40h]
    fld      dword ptr [eax+68h]
    mov      dword ptr [eax+54h], edx
    mov      edx, dword ptr [esp+10h]
    mov      dword ptr [eax+60h], ecx
    mov      ecx, dword ptr [esp+14h]
    mov      dword ptr [eax+64h], edx
    mov      edx, dword ptr [esp+18h]
    fstp     dword ptr [eax+58h]
    fld      dword ptr [eax+6Ch]
    mov      dword ptr [eax+68h], ecx
    mov      ecx, dword ptr [esp+1Ch]
    mov      dword ptr [eax+6Ch], edx
    mov      edx, dword ptr [esp+20h]
    fstp     dword ptr [eax+5Ch]
    mov      dword ptr [eax+70h], ecx
    mov      dword ptr [eax+74h], edx
    add      esp, 24h
    ret     
    nop     
    nop     
    nop     
    nop     
    nop     

; ---- cftmdl2 (orig 10024E40) ----
fn_10024E40:
    sub      esp, 3Ch
    mov      eax, dword ptr [esp+40h]
    fld      dword ptr [eax+8]
    mov      ecx, dword ptr [eax+0Ch]
    fld      dword ptr [eax+18h]
    mov      edx, dword ptr [eax+10h]
    fld      dword ptr [eax+78h]
    mov      dword ptr [esp+8], ecx
    mov      ecx, dword ptr [eax+14h]
    fstp     dword ptr [eax+8]
    fld      dword ptr [eax+7Ch]
    mov      dword ptr [esp+1Ch], edx
    mov      edx, dword ptr [eax+1Ch]
    fstp     dword ptr [eax+0Ch]
    fld      dword ptr [eax+38h]
    mov      dword ptr [esp+20h], ecx
    mov      ecx, dword ptr [eax+20h]
    fstp     dword ptr [eax+10h]
    fld      dword ptr [eax+3Ch]
    mov      dword ptr [esp+40h], edx
    mov      edx, dword ptr [eax+24h]
    fstp     dword ptr [eax+14h]
    fld      dword ptr [eax+58h]
    mov      dword ptr [esp+2Ch], ecx
    mov      ecx, dword ptr [eax+28h]
    fstp     dword ptr [eax+18h]
    fld      dword ptr [eax+5Ch]
    mov      dword ptr [esp+30h], edx
    mov      edx, dword ptr [eax+2Ch]
    fstp     dword ptr [eax+1Ch]
    mov      dword ptr [esp], ecx
    mov      ecx, dword ptr [eax+30h]
    fstp     dword ptr [eax+20h]
    fld      dword ptr [eax+68h]
    mov      dword ptr [esp+4], edx
    mov      edx, dword ptr [eax+34h]
    fstp     dword ptr [eax+28h]
    fld      dword ptr [eax+6Ch]
    mov      dword ptr [esp+0Ch], ecx
    mov      ecx, dword ptr [eax+40h]
    fstp     dword ptr [eax+2Ch]
    fld      dword ptr [eax+48h]
    mov      dword ptr [esp+10h], edx
    mov      edx, dword ptr [eax+44h]
    fstp     dword ptr [eax+38h]
    fld      dword ptr [eax+4Ch]
    mov      dword ptr [esp+34h], ecx
    mov      ecx, dword ptr [eax+50h]
    mov      dword ptr [esp+38h], edx
    mov      edx, dword ptr [eax+54h]
    fstp     dword ptr [eax+3Ch]
    mov      dword ptr [esp+14h], ecx
    mov      ecx, dword ptr [eax+60h]
    fstp     dword ptr [eax+40h]
    fld      dword ptr [eax+70h]
    mov      dword ptr [esp+18h], edx
    mov      edx, dword ptr [eax+64h]
    mov      dword ptr [esp+24h], ecx
    mov      ecx, dword ptr [esp+40h]
    mov      dword ptr [esp+28h], edx
    mov      edx, dword ptr [esp]
    fstp     dword ptr [eax+48h]
    fld      dword ptr [eax+74h]
    mov      dword ptr [eax+24h], ecx
    mov      ecx, dword ptr [esp+4]
    mov      dword ptr [eax+30h], edx
    mov      edx, dword ptr [esp+8]
    fstp     dword ptr [eax+4Ch]
    mov      dword ptr [eax+34h], ecx
    mov      dword ptr [eax+44h], edx
    mov      ecx, dword ptr [esp+0Ch]
    mov      edx, dword ptr [esp+10h]
    mov      dword ptr [eax+50h], ecx
    mov      ecx, dword ptr [esp+14h]
    mov      dword ptr [eax+54h], edx
    mov      edx, dword ptr [esp+18h]
    mov      dword ptr [eax+58h], ecx
    mov      ecx, dword ptr [esp+1Ch]
    mov      dword ptr [eax+5Ch], edx
    mov      edx, dword ptr [esp+20h]
    mov      dword ptr [eax+60h], ecx
    mov      ecx, dword ptr [esp+24h]
    mov      dword ptr [eax+64h], edx
    mov      edx, dword ptr [esp+28h]
    mov      dword ptr [eax+68h], ecx
    mov      ecx, dword ptr [esp+2Ch]
    mov      dword ptr [eax+6Ch], edx
    mov      edx, dword ptr [esp+30h]
    mov      dword ptr [eax+70h], ecx
    mov      ecx, dword ptr [esp+34h]
    mov      dword ptr [eax+74h], edx
    mov      edx, dword ptr [esp+38h]
    mov      dword ptr [eax+78h], ecx
    mov      dword ptr [eax+7Ch], edx
    add      esp, 3Ch
    ret     
    nop     

; ---- cftx020 (orig 10024F80) ----
fn_10024F80:
    sub      esp, 8
    mov      eax, dword ptr [esp+0Ch]
    fld      dword ptr [eax+8]
    mov      ecx, dword ptr [eax+0Ch]
    fld      dword ptr [eax+20h]
    mov      edx, dword ptr [eax+18h]
    fstp     dword ptr [eax+8]
    fld      dword ptr [eax+24h]
    mov      dword ptr [esp+0Ch], ecx
    mov      ecx, dword ptr [eax+1Ch]
    fstp     dword ptr [eax+0Ch]
    fld      dword ptr [eax+30h]
    mov      dword ptr [esp], edx
    mov      edx, dword ptr [esp+0Ch]
    fstp     dword ptr [eax+18h]
    fld      dword ptr [eax+34h]
    mov      dword ptr [esp+4], ecx
    mov      ecx, dword ptr [esp]
    fstp     dword ptr [eax+1Ch]
    mov      dword ptr [eax+24h], edx
    mov      edx, dword ptr [esp+4]
    fstp     dword ptr [eax+20h]
    mov      dword ptr [eax+30h], ecx
    mov      dword ptr [eax+34h], edx
    add      esp, 8
    ret     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     

; ---- bitrv216 (orig 10024FE0) ----
fn_10024FE0:
    sub      esp, 10h
    mov      eax, dword ptr [esp+14h]
    fld      dword ptr [eax+8]
    mov      ecx, dword ptr [eax+0Ch]
    fld      dword ptr [eax+38h]
    mov      edx, dword ptr [eax+10h]
    fstp     dword ptr [eax+8]
    fld      dword ptr [eax+3Ch]
    mov      dword ptr [esp+14h], ecx
    mov      ecx, dword ptr [eax+14h]
    fstp     dword ptr [eax+0Ch]
    fld      dword ptr [eax+18h]
    mov      dword ptr [esp], edx
    mov      edx, dword ptr [eax+20h]
    fstp     dword ptr [eax+10h]
    fld      dword ptr [eax+1Ch]
    mov      dword ptr [esp+4], ecx
    mov      ecx, dword ptr [eax+24h]
    fstp     dword ptr [eax+14h]
    fld      dword ptr [eax+28h]
    mov      dword ptr [esp+8], edx
    mov      edx, dword ptr [esp+14h]
    fstp     dword ptr [eax+18h]
    fld      dword ptr [eax+2Ch]
    mov      dword ptr [esp+0Ch], ecx
    mov      ecx, dword ptr [esp]
    fstp     dword ptr [eax+1Ch]
    mov      dword ptr [eax+24h], edx
    mov      edx, dword ptr [esp+4]
    fstp     dword ptr [eax+20h]
    fld      dword ptr [eax+30h]
    mov      dword ptr [eax+30h], ecx
    mov      ecx, dword ptr [esp+8]
    fstp     dword ptr [eax+28h]
    fld      dword ptr [eax+34h]
    mov      dword ptr [eax+34h], edx
    mov      edx, dword ptr [esp+0Ch]
    fstp     dword ptr [eax+2Ch]
    mov      dword ptr [eax+38h], ecx
    mov      dword ptr [eax+3Ch], edx
    add      esp, 10h
    ret     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     

; ---- cftf1st (orig 10025070) ----
fn_10025070:
    sub      esp, 6Ch
    mov      eax, dword ptr [esp+74h]
    mov      ecx, dword ptr [esp+70h]
    sar      ecx, 3
    push     ebx
    lea      ebx, [ecx+ecx]
    lea      edx, [ebx+ebx]
    fld      dword ptr [eax+edx*4]
    push     esi
    fadd     dword ptr [eax]
    lea      esi, [edx+ebx]
    fld      dword ptr [eax+4]
    push     edi
    fadd     dword ptr [eax+edx*4+4]
    mov      dword ptr [esp+74h], ecx
    mov      dword ptr [esp+2Ch], 0
    mov      dword ptr [esp+30h], 3F800000h
    fstp     dword ptr [esp+7Ch]
    mov      dword ptr [esp+34h], 0
    fld      dword ptr [eax]
    fsub     dword ptr [eax+edx*4]
    fstp     dword ptr [esp+10h]
    fld      dword ptr [eax+4]
    fsub     dword ptr [eax+edx*4+4]
    fstp     dword ptr [esp+14h]
    fld      dword ptr [eax+esi*4]
    fadd     dword ptr [eax+ebx*4]
    fld      dword ptr [eax+esi*4+4]
    fadd     dword ptr [eax+ebx*4+4]
    fstp     dword ptr [esp+00000080h]
    fld      dword ptr [eax+ebx*4]
    fsub     dword ptr [eax+esi*4]
    fstp     dword ptr [esp+18h]
    fld      dword ptr [eax+ebx*4+4]
    fsub     dword ptr [eax+esi*4+4]
    fstp     dword ptr [esp+0Ch]
    fld      st(0)
    fadd     st, st(2)
    fstp     dword ptr [eax]
    fld      dword ptr [esp+00000080h]
    fadd     dword ptr [esp+7Ch]
    fstp     dword ptr [eax+4]
    fxch     st(1)
    fsub     st, st(1)
    fstp     dword ptr [eax+ebx*4]
    fstp     st(0)
    fld      dword ptr [esp+7Ch]
    fsub     dword ptr [esp+00000080h]
    fstp     dword ptr [eax+ebx*4+4]
    fld      dword ptr [esp+10h]
    fsub     dword ptr [esp+0Ch]
    fstp     dword ptr [eax+edx*4]
    fld      dword ptr [esp+18h]
    fadd     dword ptr [esp+14h]
    fstp     dword ptr [eax+edx*4+4]
    fld      dword ptr [esp+0Ch]
    fadd     dword ptr [esp+10h]
    fstp     dword ptr [eax+esi*4]
    fld      dword ptr [esp+14h]
    fsub     dword ptr [esp+18h]
    fstp     dword ptr [eax+esi*4+4]
    mov      esi, dword ptr [esp+00000084h]
    mov      edx, dword ptr [esi+4]
    fld      dword ptr flt_one
    mov      edi, dword ptr [esi+8]
    mov      dword ptr [esp+28h], edx
    lea      edx, [esi+8]
    mov      esi, dword ptr [esi+0Ch]
    mov      dword ptr [esp+6Ch], esi
    lea      esi, [ecx-2]
    cmp      esi, 2
    mov      dword ptr [esp+68h], edi
    mov      dword ptr [esp+7Ch], esi
    jle      fn_10025669
    lea      ecx, [eax+ebx*4-10h]
    mov      dword ptr [esp+00000084h], ecx
    lea      ecx, [eax+ebx*8-10h]
    push     ebp
    mov      dword ptr [esp+68h], ecx
    lea      ecx, [ebx+ebx*2]
    lea      ebp, [eax+ecx*4]
    lea      ecx, [ebp+10h]
    add      ebp, 0FFFFFFF0h
    mov      dword ptr [esp+20h], ebp
    mov      ebp, dword ptr [esp+00000080h]
    mov      dword ptr [esp+5Ch], edx
    lea      esi, [eax+ebx*4+10h]
    lea      edx, [eax+ebx*8+10h]
    shl      ebx, 4
    inc      ebp
    shr      ebp, 2
    lea      edi, [eax+10h]
    lea      ebx, [ebx+eax-10h]
    mov      dword ptr [esp+74h], ebp
fn_100251CD:
    mov      ebp, dword ptr [esp+5Ch]
    fadd     dword ptr [ebp+8]
    add      ebp, 10h
    mov      dword ptr [esp+5Ch], ebp
    fmul     dword ptr [esp+6Ch]
    fstp     dword ptr [esp+64h]
    fld      dword ptr [esp+30h]
    fadd     dword ptr [ebp-4]
    fmul     dword ptr [esp+6Ch]
    fstp     dword ptr [esp+60h]
    fld      dword ptr [esp+34h]
    fadd     dword ptr [ebp]
    fmul     dword ptr [esp+70h]
    fstp     dword ptr [esp+28h]
    fld      dword ptr [esp+38h]
    fsub     dword ptr [ebp+4]
    fmul     dword ptr [esp+70h]
    fstp     dword ptr [esp+24h]
    fld      dword ptr [ebp-8]
    mov      ebp, dword ptr [ebp-4]
    mov      dword ptr [esp+30h], ebp
    mov      ebp, dword ptr [esp+5Ch]
    mov      ebp, dword ptr [ebp]
    mov      dword ptr [esp+34h], ebp
    mov      ebp, dword ptr [esp+5Ch]
    fld      dword ptr [ebp+4]
    fchs    
    fstp     dword ptr [esp+38h]
    fld      dword ptr [edx-8]
    fadd     dword ptr [edi-8]
    fld      dword ptr [edi-4]
    fadd     dword ptr [edx-4]
    fstp     dword ptr [esp+00000080h]
    fld      dword ptr [edi-8]
    fsub     dword ptr [edx-8]
    fstp     dword ptr [esp+14h]
    fld      dword ptr [edi-4]
    fsub     dword ptr [edx-4]
    fstp     dword ptr [esp+18h]
    fld      dword ptr [edx]
    fadd     dword ptr [edi]
    fstp     dword ptr [esp+3Ch]
    fld      dword ptr [edi+4]
    fadd     dword ptr [edx+4]
    fstp     dword ptr [esp+44h]
    fld      dword ptr [edi]
    fsub     dword ptr [edx]
    fstp     dword ptr [esp+50h]
    fld      dword ptr [edi+4]
    fsub     dword ptr [edx+4]
    fstp     dword ptr [esp+54h]
    fld      dword ptr [ecx-8]
    fadd     dword ptr [esi-8]
    fld      dword ptr [ecx-4]
    fadd     dword ptr [esi-4]
    fstp     dword ptr [esp+00000084h]
    fld      dword ptr [esi-8]
    fsub     dword ptr [ecx-8]
    fstp     dword ptr [esp+1Ch]
    fld      dword ptr [esi-4]
    fsub     dword ptr [ecx-4]
    fstp     dword ptr [esp+10h]
    fld      dword ptr [ecx]
    fadd     dword ptr [esi]
    fstp     dword ptr [esp+40h]
    fld      dword ptr [ecx+4]
    fadd     dword ptr [esi+4]
    fstp     dword ptr [esp+48h]
    fld      dword ptr [esi]
    fsub     dword ptr [ecx]
    fstp     dword ptr [esp+58h]
    fld      dword ptr [esi+4]
    fsub     dword ptr [ecx+4]
    fstp     dword ptr [esp+4Ch]
    fld      st(0)
    fadd     st, st(2)
    fstp     dword ptr [edi-8]
    fld      dword ptr [esp+00000084h]
    fadd     dword ptr [esp+00000080h]
    fstp     dword ptr [edi-4]
    fld      dword ptr [esp+40h]
    fadd     dword ptr [esp+3Ch]
    fstp     dword ptr [edi]
    fld      dword ptr [esp+48h]
    fadd     dword ptr [esp+44h]
    fstp     dword ptr [edi+4]
    fxch     st(1)
    fsub     st, st(1)
    fstp     dword ptr [esi-8]
    fstp     st(0)
    fld      dword ptr [esp+00000080h]
    fsub     dword ptr [esp+00000084h]
    fstp     dword ptr [esi-4]
    fld      dword ptr [esp+3Ch]
    fsub     dword ptr [esp+40h]
    fstp     dword ptr [esi]
    fld      dword ptr [esp+44h]
    fsub     dword ptr [esp+48h]
    fstp     dword ptr [esi+4]
    fld      dword ptr [esp+14h]
    fsub     dword ptr [esp+10h]
    fld      dword ptr [esp+1Ch]
    fadd     dword ptr [esp+18h]
    fld      dword ptr [esp+64h]
    fmul     st, st(2)
    fld      dword ptr [esp+60h]
    fmul     st, st(2)
    fsubp    st(1), st
    fstp     dword ptr [edx-8]
    fld      dword ptr [esp+64h]
    fmul     st, st(1)
    fld      dword ptr [esp+60h]
    fmul     st, st(3)
    faddp    st(1), st
    fstp     dword ptr [edx-4]
    fstp     st(0)
    fstp     st(0)
    fld      dword ptr [esp+50h]
    fsub     dword ptr [esp+4Ch]
    fld      dword ptr [esp+58h]
    fadd     dword ptr [esp+54h]
    fld      st(2)
    fmul     st, st(2)
    fld      dword ptr [esp+30h]
    fmul     st, st(2)
    fsubp    st(1), st
    fstp     dword ptr [edx]
    fld      st(2)
    fmul     st, st(1)
    fld      dword ptr [esp+30h]
    fmul     st, st(3)
    faddp    st(1), st
    fstp     dword ptr [edx+4]
    fstp     st(0)
    fstp     st(0)
    fld      dword ptr [esp+10h]
    fadd     dword ptr [esp+14h]
    fld      dword ptr [esp+18h]
    fsub     dword ptr [esp+1Ch]
    fld      dword ptr [esp+24h]
    fmul     st, st(1)
    fld      dword ptr [esp+28h]
    fmul     st, st(3)
    faddp    st(1), st
    fstp     dword ptr [ecx-8]
    fld      dword ptr [esp+28h]
    fmul     st, st(1)
    fld      dword ptr [esp+24h]
    fmul     st, st(3)
    fsubp    st(1), st
    fstp     dword ptr [ecx-4]
    fstp     st(0)
    fstp     st(0)
    fld      dword ptr [esp+4Ch]
    fadd     dword ptr [esp+50h]
    fld      dword ptr [esp+54h]
    fsub     dword ptr [esp+58h]
    fld      dword ptr [esp+38h]
    fmul     st, st(1)
    mov      ebp, dword ptr [esp+00000088h]
    fld      dword ptr [esp+34h]
    fmul     st, st(3)
    faddp    st(1), st
    fstp     dword ptr [ecx]
    fld      dword ptr [esp+34h]
    fmul     st, st(1)
    fld      dword ptr [esp+38h]
    fmul     st, st(3)
    fsubp    st(1), st
    fstp     dword ptr [ecx+4]
    fstp     st(0)
    fstp     st(0)
    fld      dword ptr [ebp+8]
    mov      ebp, dword ptr [esp+20h]
    fadd     dword ptr [ebp+8]
    mov      ebp, dword ptr [esp+00000088h]
    fld      dword ptr [ebp+0Ch]
    mov      ebp, dword ptr [esp+20h]
    fadd     dword ptr [ebp+0Ch]
    mov      ebp, dword ptr [esp+00000088h]
    fstp     dword ptr [esp+00000080h]
    fld      dword ptr [ebp+8]
    mov      ebp, dword ptr [esp+20h]
    fsub     dword ptr [ebp+8]
    mov      ebp, dword ptr [esp+00000088h]
    fstp     dword ptr [esp+14h]
    fld      dword ptr [ebp+0Ch]
    mov      ebp, dword ptr [esp+20h]
    fsub     dword ptr [ebp+0Ch]
    fstp     dword ptr [esp+18h]
    fld      dword ptr [ebp]
    mov      ebp, dword ptr [esp+00000088h]
    fadd     dword ptr [ebp]
    fstp     dword ptr [esp+3Ch]
    fld      dword ptr [ebp+4]
    mov      ebp, dword ptr [esp+20h]
    fadd     dword ptr [ebp+4]
    mov      ebp, dword ptr [esp+00000088h]
    fstp     dword ptr [esp+44h]
    fld      dword ptr [ebp]
    mov      ebp, dword ptr [esp+20h]
    fsub     dword ptr [ebp]
    mov      ebp, dword ptr [esp+00000088h]
    fstp     dword ptr [esp+50h]
    fld      dword ptr [ebp+4]
    mov      ebp, dword ptr [esp+20h]
    fsub     dword ptr [ebp+4]
    mov      ebp, dword ptr [esp+68h]
    fstp     dword ptr [esp+54h]
    fld      dword ptr [ebp+8]
    fadd     dword ptr [ebx+8]
    fld      dword ptr [ebp+0Ch]
    fadd     dword ptr [ebx+0Ch]
    fstp     dword ptr [esp+00000084h]
    fld      dword ptr [ebp+8]
    fsub     dword ptr [ebx+8]
    fstp     dword ptr [esp+1Ch]
    fld      dword ptr [ebp+0Ch]
    fsub     dword ptr [ebx+0Ch]
    fstp     dword ptr [esp+10h]
    fld      dword ptr [ebp]
    fadd     dword ptr [ebx]
    fstp     dword ptr [esp+40h]
    fld      dword ptr [ebp+4]
    fadd     dword ptr [ebx+4]
    fstp     dword ptr [esp+48h]
    fld      dword ptr [ebp]
    fsub     dword ptr [ebx]
    fstp     dword ptr [esp+58h]
    fld      dword ptr [ebp+4]
    mov      ebp, dword ptr [esp+00000088h]
    fsub     dword ptr [ebx+4]
    fstp     dword ptr [esp+4Ch]
    fld      st(0)
    fadd     st, st(2)
    fstp     dword ptr [ebp+8]
    fld      dword ptr [esp+00000084h]
    fadd     dword ptr [esp+00000080h]
    fstp     dword ptr [ebp+0Ch]
    fld      dword ptr [esp+40h]
    fadd     dword ptr [esp+3Ch]
    fstp     dword ptr [ebp]
    fld      dword ptr [esp+48h]
    fadd     dword ptr [esp+44h]
    fstp     dword ptr [ebp+4]
    mov      ebp, dword ptr [esp+68h]
    fxch     st(1)
    fsub     st, st(1)
    fstp     dword ptr [ebp+8]
    fstp     st(0)
    fld      dword ptr [esp+00000080h]
    fsub     dword ptr [esp+00000084h]
    fstp     dword ptr [ebp+0Ch]
    fld      dword ptr [esp+3Ch]
    fsub     dword ptr [esp+40h]
    fstp     dword ptr [ebp]
    fld      dword ptr [esp+44h]
    fsub     dword ptr [esp+48h]
    fstp     dword ptr [ebp+4]
    mov      ebp, dword ptr [esp+20h]
    fld      dword ptr [esp+14h]
    fsub     dword ptr [esp+10h]
    fld      dword ptr [esp+1Ch]
    fadd     dword ptr [esp+18h]
    fld      dword ptr [esp+60h]
    fmul     st, st(2)
    fld      dword ptr [esp+64h]
    fmul     st, st(2)
    fsubp    st(1), st
    fstp     dword ptr [ebp+8]
    fld      dword ptr [esp+60h]
    fmul     st, st(1)
    fld      dword ptr [esp+64h]
    fmul     st, st(3)
    faddp    st(1), st
    fstp     dword ptr [ebp+0Ch]
    fstp     st(0)
    fstp     st(0)
    fld      dword ptr [esp+50h]
    fsub     dword ptr [esp+4Ch]
    fld      dword ptr [esp+58h]
    fadd     dword ptr [esp+54h]
    fld      dword ptr [esp+30h]
    fmul     st, st(2)
    fld      st(3)
    fmul     st, st(2)
    fsubp    st(1), st
    fstp     dword ptr [ebp]
    fld      dword ptr [esp+30h]
    fmul     st, st(1)
    fld      st(3)
    fmul     st, st(3)
    faddp    st(1), st
    fstp     dword ptr [ebp+4]
    fstp     st(0)
    fstp     st(0)
    fld      dword ptr [esp+10h]
    fadd     dword ptr [esp+14h]
    fld      dword ptr [esp+18h]
    fsub     dword ptr [esp+1Ch]
    fld      dword ptr [esp+28h]
    fmul     st, st(1)
    fld      dword ptr [esp+24h]
    fmul     st, st(3)
    faddp    st(1), st
    fstp     dword ptr [ebx+8]
    fld      dword ptr [esp+24h]
    fmul     st, st(1)
    fld      dword ptr [esp+28h]
    fmul     st, st(3)
    fsubp    st(1), st
    fstp     dword ptr [ebx+0Ch]
    fstp     st(0)
    fstp     st(0)
    fld      dword ptr [esp+4Ch]
    fadd     dword ptr [esp+50h]
    fld      dword ptr [esp+54h]
    fsub     dword ptr [esp+58h]
    fld      dword ptr [esp+34h]
    fmul     st, st(1)
    fld      dword ptr [esp+38h]
    sub      ebp, 10h
    fmul     st, st(3)
    mov      dword ptr [esp+20h], ebp
    mov      ebp, dword ptr [esp+68h]
    sub      ebp, 10h
    faddp    st(1), st
    mov      dword ptr [esp+68h], ebp
    mov      ebp, dword ptr [esp+00000088h]
    sub      ebp, 10h
    fstp     dword ptr [ebx]
    mov      dword ptr [esp+00000088h], ebp
    fld      dword ptr [esp+38h]
    mov      ebp, dword ptr [esp+74h]
    fmul     st, st(1)
    add      ecx, 10h
    fld      dword ptr [esp+34h]
    add      edx, 10h
    fmul     st, st(3)
    add      esi, 10h
    add      edi, 10h
    sub      ebx, 10h
    fsubp    st(1), st
    dec      ebp
    mov      dword ptr [esp+74h], ebp
    fstp     dword ptr [ebx+14h]
    fstp     st(0)
    fstp     st(0)
    jne      fn_100251CD
    mov      ecx, dword ptr [esp+78h]
    pop      ebp
fn_10025669:
    fadd     dword ptr [esp+28h]
    lea      edx, [ecx+ecx*2]
    lea      esi, [edx+ecx*2]
    lea      ebx, [ecx-2]
    fmul     dword ptr [esp+68h]
    fld      dword ptr [esp+2Ch]
    lea      edi, [esi+ecx*2]
    fadd     dword ptr [esp+28h]
    fmul     dword ptr [esp+68h]
    fld      dword ptr [esp+30h]
    fsub     dword ptr [esp+28h]
    fmul     dword ptr [esp+6Ch]
    fstp     dword ptr [esp+24h]
    fld      dword ptr [esp+34h]
    fsub     dword ptr [esp+28h]
    fmul     dword ptr [esp+6Ch]
    fstp     dword ptr [esp+20h]
    fld      dword ptr [eax+esi*4-8]
    fadd     dword ptr [eax+ebx*4]
    fld      dword ptr [eax+esi*4-4]
    fadd     dword ptr [eax+ecx*4-4]
    fstp     dword ptr [esp+7Ch]
    fld      dword ptr [eax+ebx*4]
    fsub     dword ptr [eax+esi*4-8]
    fstp     dword ptr [esp+10h]
    fld      dword ptr [eax+ecx*4-4]
    fsub     dword ptr [eax+esi*4-4]
    fstp     dword ptr [esp+14h]
    fld      dword ptr [eax+edi*4-8]
    fadd     dword ptr [eax+edx*4-8]
    fld      dword ptr [eax+edx*4-4]
    fadd     dword ptr [eax+edi*4-4]
    fstp     dword ptr [esp+00000080h]
    fld      dword ptr [eax+edx*4-8]
    fsub     dword ptr [eax+edi*4-8]
    fstp     dword ptr [esp+18h]
    fld      dword ptr [eax+edx*4-4]
    fsub     dword ptr [eax+edi*4-4]
    fstp     dword ptr [esp+0Ch]
    fld      st(0)
    fadd     st, st(2)
    fstp     dword ptr [eax+ebx*4]
    fld      dword ptr [esp+00000080h]
    fadd     dword ptr [esp+7Ch]
    fstp     dword ptr [eax+ecx*4-4]
    fxch     st(1)
    fsub     st, st(1)
    fstp     dword ptr [eax+edx*4-8]
    fstp     st(0)
    fld      dword ptr [esp+7Ch]
    fsub     dword ptr [esp+00000080h]
    fstp     dword ptr [eax+edx*4-4]
    fld      dword ptr [esp+10h]
    fsub     dword ptr [esp+0Ch]
    fld      dword ptr [esp+18h]
    fadd     dword ptr [esp+14h]
    fld      st(3)
    fmul     st, st(2)
    fld      st(3)
    fmul     st, st(2)
    fsubp    st(1), st
    fstp     dword ptr [eax+esi*4-8]
    fld      st(3)
    fmul     st, st(1)
    fld      st(3)
    fmul     st, st(3)
    faddp    st(1), st
    fstp     dword ptr [eax+esi*4-4]
    fstp     st(0)
    fstp     st(0)
    fld      dword ptr [esp+0Ch]
    fadd     dword ptr [esp+10h]
    fld      dword ptr [esp+14h]
    fsub     dword ptr [esp+18h]
    fld      dword ptr [esp+20h]
    fmul     st, st(1)
    fld      dword ptr [esp+24h]
    fmul     st, st(3)
    faddp    st(1), st
    fstp     dword ptr [eax+edi*4-8]
    fld      dword ptr [esp+24h]
    fmul     st, st(1)
    fld      dword ptr [esp+20h]
    fmul     st, st(3)
    fsubp    st(1), st
    fstp     dword ptr [eax+edi*4-4]
    fstp     st(0)
    fstp     st(0)
    fld      dword ptr [eax+ecx*4]
    fadd     dword ptr [eax+esi*4]
    fld      dword ptr [eax+ecx*4+4]
    fadd     dword ptr [eax+esi*4+4]
    fstp     dword ptr [esp+7Ch]
    fld      dword ptr [eax+ecx*4]
    fsub     dword ptr [eax+esi*4]
    fstp     dword ptr [esp+10h]
    fld      dword ptr [eax+ecx*4+4]
    fsub     dword ptr [eax+esi*4+4]
    fstp     dword ptr [esp+14h]
    fld      dword ptr [eax+edi*4]
    fadd     dword ptr [eax+edx*4]
    fld      dword ptr [eax+edi*4+4]
    fadd     dword ptr [eax+edx*4+4]
    fstp     dword ptr [esp+00000080h]
    fld      dword ptr [eax+edx*4]
    fsub     dword ptr [eax+edi*4]
    fstp     dword ptr [esp+18h]
    fld      dword ptr [eax+edx*4+4]
    fsub     dword ptr [eax+edi*4+4]
    fstp     dword ptr [esp+0Ch]
    fld      st(0)
    fadd     st, st(2)
    fstp     dword ptr [eax+ecx*4]
    fld      dword ptr [esp+00000080h]
    fadd     dword ptr [esp+7Ch]
    fstp     dword ptr [eax+ecx*4+4]
    fxch     st(1)
    fsub     st, st(1)
    fstp     dword ptr [eax+edx*4]
    fstp     st(0)
    fld      dword ptr [esp+7Ch]
    fsub     dword ptr [esp+00000080h]
    fstp     dword ptr [eax+edx*4+4]
    fld      dword ptr [esp+10h]
    fsub     dword ptr [esp+0Ch]
    fld      dword ptr [esp+18h]
    fadd     dword ptr [esp+14h]
    fld      st(1)
    fsub     st, st(1)
    fmul     dword ptr [esp+28h]
    fstp     dword ptr [eax+esi*4]
    fadd     st, st(1)
    fmul     dword ptr [esp+28h]
    fstp     dword ptr [eax+esi*4+4]
    fstp     st(0)
    fld      dword ptr [esp+0Ch]
    fadd     dword ptr [esp+10h]
    fld      dword ptr [esp+14h]
    fsub     dword ptr [esp+18h]
    fld      st(0)
    fadd     st, st(2)
    fmul     dword ptr [esp+28h]
    fchs    
    fstp     dword ptr [eax+edi*4]
    fsub     st, st(1)
    fmul     dword ptr [esp+28h]
    fchs    
    fstp     dword ptr [eax+edi*4+4]
    fstp     st(0)
    fld      dword ptr [eax+esi*4+8]
    fadd     dword ptr [eax+ecx*4+8]
    fld      dword ptr [eax+ecx*4+0Ch]
    fadd     dword ptr [eax+esi*4+0Ch]
    fstp     dword ptr [esp+7Ch]
    fld      dword ptr [eax+ecx*4+8]
    fsub     dword ptr [eax+esi*4+8]
    fstp     dword ptr [esp+10h]
    fld      dword ptr [eax+ecx*4+0Ch]
    fsub     dword ptr [eax+esi*4+0Ch]
    fstp     dword ptr [esp+14h]
    fld      dword ptr [eax+edx*4+8]
    fadd     dword ptr [eax+edi*4+8]
    fld      dword ptr [eax+edi*4+0Ch]
    fadd     dword ptr [eax+edx*4+0Ch]
    fstp     dword ptr [esp+00000080h]
    fld      dword ptr [eax+edx*4+8]
    fsub     dword ptr [eax+edi*4+8]
    fstp     dword ptr [esp+18h]
    fld      dword ptr [eax+edx*4+0Ch]
    fsub     dword ptr [eax+edi*4+0Ch]
    fstp     dword ptr [esp+0Ch]
    fld      st(0)
    fadd     st, st(2)
    fstp     dword ptr [eax+ecx*4+8]
    fld      dword ptr [esp+00000080h]
    fadd     dword ptr [esp+7Ch]
    fstp     dword ptr [eax+ecx*4+0Ch]
    fxch     st(1)
    fsub     st, st(1)
    fstp     dword ptr [eax+edx*4+8]
    fstp     st(0)
    fld      dword ptr [esp+7Ch]
    fsub     dword ptr [esp+00000080h]
    fstp     dword ptr [eax+edx*4+0Ch]
    fld      dword ptr [esp+10h]
    fsub     dword ptr [esp+0Ch]
    fld      dword ptr [esp+18h]
    fadd     dword ptr [esp+14h]
    fld      st(2)
    fmul     st, st(2)
    fld      st(4)
    fmul     st, st(2)
    fsubp    st(1), st
    fstp     dword ptr [eax+esi*4+8]
    fxch     st(2)
    fmul     st, st(2)
    fxch     st(3)
    fmul     st, st(1)
    faddp    st(3), st
    fxch     st(2)
    fstp     dword ptr [eax+esi*4+0Ch]
    fstp     st(0)
    fstp     st(0)
    fld      dword ptr [esp+0Ch]
    fadd     dword ptr [esp+10h]
    fld      dword ptr [esp+14h]
    fsub     dword ptr [esp+18h]
    fld      dword ptr [esp+24h]
    fmul     st, st(1)
    fld      dword ptr [esp+20h]
    fmul     st, st(3)
    faddp    st(1), st
    fstp     dword ptr [eax+edi*4+8]
    fld      dword ptr [esp+20h]
    fmul     st, st(1)
    fld      dword ptr [esp+24h]
    fmul     st, st(3)
    fsubp    st(1), st
    fstp     dword ptr [eax+edi*4+0Ch]
    pop      edi
    pop      esi
    fstp     st(0)
    pop      ebx
    fstp     st(0)
    add      esp, 6Ch
    ret     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     

; ---- cftexp1 (orig 10026280) ----
fn_10026280:
    mov      edx, dword ptr [esp+10h]
    push     ebx
    mov      ebx, dword ptr [esp+8]
    push     ebp
    mov      ebp, dword ptr [esp+14h]
    push     esi
    mov      esi, ebx
    sar      esi, 2
    lea      eax, [esi+esi]
    mov      ecx, ebp
    push     edi
    mov      edi, dword ptr [esp+18h]
    sub      ecx, eax
    lea      eax, [edx+ecx*4]
    push     eax
    push     edi
    push     ebx
    call     fn_10026900
    add      esp, 0Ch
    cmp      ebx, 200h
    jle      fn_10026307
fn_100262B6:
    mov      ebx, dword ptr [esp+20h]
    push     ebx
    push     ebp
    push     edi
    push     esi
    call     fn_10026280
    push     ebx
    push     ebp
    lea      ecx, [edi+esi*4]
    push     ecx
    push     esi
    call     fn_10026320
    push     ebx
    push     ebp
    lea      edx, [edi+esi*8]
    push     edx
    push     esi
    call     fn_10026280
    lea      eax, [esi+esi*2]
    mov      ebx, esi
    sar      esi, 2
    lea      edi, [edi+eax*4]
    mov      eax, dword ptr [esp+50h]
    lea      ecx, [esi+esi]
    mov      edx, ebp
    sub      edx, ecx
    lea      ecx, [eax+edx*4]
    push     ecx
    push     edi
    push     ebx
    call     fn_10026900
    add      esp, 3Ch
    cmp      ebx, 200h
    jg       fn_100262B6
fn_10026307:
    mov      edx, dword ptr [esp+20h]
    push     edx
    push     ebp
    push     edi
    push     ebx
    call     fn_100263C0
    add      esp, 10h
    pop      edi
    pop      esi
    pop      ebp
    pop      ebx
    ret     
    nop     
    nop     
    nop     
    nop     

; ---- cftexp2 (orig 10026320) ----
fn_10026320:
    mov      ecx, dword ptr [esp+10h]
    push     ebx
    mov      ebx, dword ptr [esp+8]
    push     ebp
    mov      ebp, dword ptr [esp+14h]
    push     esi
    mov      eax, ebp
    push     edi
    mov      edi, dword ptr [esp+18h]
    sub      eax, ebx
    lea      edx, [ecx+eax*4]
    push     edx
    push     edi
    mov      esi, ebx
    push     ebx
    sar      esi, 2
    call     fn_10026D10
    add      esp, 0Ch
    cmp      ebx, 200h
    jle      fn_100263A1
fn_10026353:
    mov      ebx, dword ptr [esp+20h]
    push     ebx
    push     ebp
    push     edi
    push     esi
    call     fn_10026280
    push     ebx
    push     ebp
    lea      eax, [edi+esi*4]
    push     eax
    push     esi
    call     fn_10026320
    push     ebx
    push     ebp
    lea      ecx, [edi+esi*8]
    push     ecx
    push     esi
    call     fn_10026280
    mov      ecx, dword ptr [esp+50h]
    mov      ebx, esi
    lea      edx, [esi+esi*2]
    mov      eax, ebp
    lea      edi, [edi+edx*4]
    sub      eax, ebx
    lea      edx, [ecx+eax*4]
    push     edx
    push     edi
    push     ebx
    sar      esi, 2
    call     fn_10026D10
    add      esp, 3Ch
    cmp      ebx, 200h
    jg       fn_10026353
fn_100263A1:
    mov      eax, dword ptr [esp+20h]
    push     eax
    push     ebp
    push     edi
    push     ebx
    call     fn_10026630
    add      esp, 10h
    pop      edi
    pop      esi
    pop      ebp
    pop      ebx
    ret     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     

; ---- cftrec1 (orig 100263C0) ----
fn_100263C0:
    sub      esp, 14h
    push     ebx
    mov      ebx, dword ptr [esp+1Ch]
    push     ebp
    mov      ebp, dword ptr [esp+2Ch]
    push     esi
    mov      esi, ebx
    sar      esi, 2
    cmp      esi, 80h
    push     edi
    jle      fn_100264EB
fn_100263E0:
    cmp      esi, ebx
    mov      eax, esi
    mov      dword ptr [esp+34h], eax
    jge      fn_100264B8
fn_100263EE:
    mov      ecx, dword ptr [esp+28h]
    mov      ebx, eax
    sub      ebx, esi
    cmp      ebx, ecx
    jge      fn_100264A3
    mov      ecx, dword ptr [esp+30h]
    mov      edx, ecx
    sub      edx, esi
    lea      edx, [ebp+edx*4]
    mov      dword ptr [esp+20h], edx
    mov      edx, esi
    sar      edx, 1
    sub      ecx, edx
    lea      ecx, [ebp+ecx*4]
    mov      dword ptr [esp+10h], ecx
    mov      ecx, dword ptr [esp+2Ch]
    lea      edx, [ecx+ebx*4]
    mov      edi, eax
    mov      dword ptr [esp+1Ch], edx
    lea      edx, [ebx+eax*2]
    shl      edi, 4
    lea      edx, [ecx+edx*4]
    add      eax, ebx
    lea      ecx, [ecx+eax*4]
    mov      dword ptr [esp+14h], edx
    mov      dword ptr [esp+18h], ecx
fn_1002643F:
    mov      edx, dword ptr [esp+10h]
    mov      eax, dword ptr [esp+1Ch]
    push     edx
    push     eax
    push     esi
    call     fn_10026900
    mov      ecx, dword ptr [esp+2Ch]
    mov      edx, dword ptr [esp+24h]
    push     ecx
    push     edx
    push     esi
    call     fn_10026D10
    mov      eax, dword ptr [esp+28h]
    mov      ecx, dword ptr [esp+2Ch]
    push     eax
    push     ecx
    push     esi
    call     fn_10026900
    mov      edx, dword ptr [esp+58h]
    mov      ecx, dword ptr [esp+38h]
    lea      eax, [edx*4+00000000h]
    mov      edx, dword ptr [esp+3Ch]
    add      ebx, eax
    add      dword ptr [esp+40h], edi
    mov      eax, dword ptr [esp+4Ch]
    add      edx, edi
    add      ecx, edi
    add      esp, 24h
    cmp      ebx, eax
    mov      dword ptr [esp+18h], edx
    mov      dword ptr [esp+14h], ecx
    jl       fn_1002643F
    mov      eax, dword ptr [esp+34h]
fn_100264A3:
    mov      ecx, dword ptr [esp+28h]
    shl      eax, 2
    cmp      eax, ecx
    mov      dword ptr [esp+34h], eax
    jl       fn_100263EE
    mov      ebx, ecx
fn_100264B8:
    mov      ecx, dword ptr [esp+30h]
    mov      eax, esi
    sar      eax, 1
    sub      ecx, eax
    lea      edx, [ebp+ecx*4]
    mov      ecx, dword ptr [esp+2Ch]
    push     edx
    mov      eax, ebx
    sub      eax, esi
    lea      edx, [ecx+eax*4]
    push     edx
    push     esi
    call     fn_10026900
    sar      esi, 2
    add      esp, 0Ch
    cmp      esi, 80h
    jg       fn_100263E0
fn_100264EB:
    cmp      esi, ebx
    mov      ecx, esi
    mov      dword ptr [esp+34h], ecx
    jge      fn_100265F1
fn_100264F9:
    mov      edi, ecx
    sub      edi, esi
    cmp      edi, ebx
    jge      fn_100265E2
    mov      eax, dword ptr [esp+30h]
    mov      edx, eax
    sub      edx, esi
    lea      edx, [ebp+edx*4]
    mov      dword ptr [esp+20h], edx
    mov      edx, esi
    sar      edx, 1
    sub      eax, edx
    lea      eax, [ebp+eax*4]
    mov      dword ptr [esp+10h], eax
    mov      eax, dword ptr [esp+2Ch]
    lea      edx, [eax+edi*4]
    mov      dword ptr [esp+14h], edx
    mov      ebx, ecx
    lea      edx, [edi+ecx*2]
    lea      edx, [eax+edx*4]
    shl      ebx, 4
    add      ecx, edi
    mov      dword ptr [esp+1Ch], edx
    lea      edx, [eax+ecx*4]
    mov      dword ptr [esp+18h], edx
fn_10026546:
    mov      eax, dword ptr [esp+10h]
    mov      ecx, dword ptr [esp+14h]
    push     eax
    push     ecx
    push     esi
    call     fn_10026900
    mov      edx, dword ptr [esp+3Ch]
    mov      eax, dword ptr [esp+20h]
    push     ebp
    push     edx
    push     eax
    push     esi
    call     fn_100272A0
    mov      ecx, dword ptr [esp+3Ch]
    mov      edx, dword ptr [esp+34h]
    push     ecx
    push     edx
    push     esi
    call     fn_10026D10
    mov      eax, dword ptr [esp+58h]
    mov      ecx, dword ptr [esp+40h]
    push     ebp
    push     eax
    push     ecx
    push     esi
    call     fn_10027340
    mov      edx, dword ptr [esp+48h]
    mov      eax, dword ptr [esp+54h]
    push     edx
    push     eax
    push     esi
    call     fn_10026900
    mov      ecx, dword ptr [esp+74h]
    mov      edx, dword ptr [esp+60h]
    add      esp, 44h
    push     ebp
    push     ecx
    push     edx
    push     esi
    call     fn_100272A0
    mov      eax, dword ptr [esp+44h]
    mov      edx, dword ptr [esp+28h]
    mov      ecx, dword ptr [esp+2Ch]
    shl      eax, 2
    add      edi, eax
    add      dword ptr [esp+24h], ebx
    mov      eax, dword ptr [esp+38h]
    add      edx, ebx
    add      ecx, ebx
    add      esp, 10h
    cmp      edi, eax
    mov      dword ptr [esp+18h], edx
    mov      dword ptr [esp+1Ch], ecx
    jl       fn_10026546
    mov      ecx, dword ptr [esp+34h]
    mov      ebx, eax
fn_100265E2:
    shl      ecx, 2
    cmp      ecx, ebx
    mov      dword ptr [esp+34h], ecx
    jl       fn_100264F9
fn_100265F1:
    mov      ecx, dword ptr [esp+2Ch]
    sub      ebx, esi
    lea      edi, [ecx+ebx*4]
    mov      ebx, dword ptr [esp+30h]
    mov      edx, esi
    sar      edx, 1
    mov      eax, ebx
    sub      eax, edx
    lea      ecx, [ebp+eax*4]
    push     ecx
    push     edi
    push     esi
    call     fn_10026900
    push     ebp
    push     ebx
    push     edi
    push     esi
    call     fn_100272A0
    add      esp, 1Ch
    pop      edi
    pop      esi
    pop      ebp
    pop      ebx
    add      esp, 14h
    ret     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     

; ---- cftrec2 (orig 10026630) ----
fn_10026630:
    sub      esp, 14h
    push     ebx
    push     ebp
    push     esi
    mov      esi, dword ptr [esp+24h]
    push     edi
    mov      edi, esi
    sar      esi, 2
    sar      edi, 1
    cmp      esi, 80h
    jle      fn_10026777
fn_1002664E:
    cmp      esi, edi
    mov      eax, esi
    mov      dword ptr [esp+28h], eax
    jge      fn_10026768
fn_1002665C:
    mov      ebx, eax
    sub      ebx, esi
    cmp      ebx, edi
    jge      fn_100266D9
    mov      edx, dword ptr [esp+30h]
    mov      ecx, esi
    sar      ecx, 1
    sub      edx, ecx
    mov      ecx, dword ptr [esp+34h]
    lea      edx, [ecx+edx*4]
    lea      ecx, [eax+eax]
    mov      dword ptr [esp+10h], edx
    lea      edx, [eax*8+00000000h]
    mov      eax, dword ptr [esp+2Ch]
    mov      dword ptr [esp+18h], ecx
    lea      ecx, [ebx+edi]
    mov      dword ptr [esp+14h], edx
    lea      edx, [eax+ecx*4]
    lea      ebp, [eax+ebx*4]
    mov      dword ptr [esp+1Ch], edx
fn_1002669C:
    mov      eax, dword ptr [esp+10h]
    push     eax
    push     ebp
    push     esi
    call     fn_10026900
    mov      ecx, dword ptr [esp+1Ch]
    mov      edx, dword ptr [esp+28h]
    push     ecx
    push     edx
    push     esi
    call     fn_10026900
    mov      eax, dword ptr [esp+30h]
    mov      ecx, dword ptr [esp+34h]
    add      ebx, eax
    mov      eax, dword ptr [esp+2Ch]
    add      ecx, eax
    add      esp, 18h
    add      ebp, eax
    cmp      ebx, edi
    mov      dword ptr [esp+1Ch], ecx
    jl       fn_1002669C
    mov      eax, dword ptr [esp+28h]
fn_100266D9:
    lea      ebx, [eax+eax]
    sub      ebx, esi
    cmp      ebx, edi
    jge      fn_10026759
    mov      ecx, dword ptr [esp+30h]
    mov      edx, dword ptr [esp+34h]
    sub      ecx, esi
    lea      ecx, [edx+ecx*4]
    mov      ebp, eax
    mov      eax, dword ptr [esp+2Ch]
    lea      edx, [eax+ebx*4]
    mov      dword ptr [esp+10h], ecx
    lea      ecx, [ebx+edi]
    mov      dword ptr [esp+1Ch], edx
    lea      edx, [eax+ecx*4]
    shl      ebp, 4
    mov      dword ptr [esp+18h], edx
fn_1002670D:
    mov      eax, dword ptr [esp+10h]
    mov      ecx, dword ptr [esp+1Ch]
    push     eax
    push     ecx
    push     esi
    call     fn_10026D10
    mov      edx, dword ptr [esp+1Ch]
    mov      eax, dword ptr [esp+24h]
    push     edx
    push     eax
    push     esi
    call     fn_10026D10
    mov      ecx, dword ptr [esp+40h]
    mov      edx, dword ptr [esp+34h]
    lea      eax, [ecx*4+00000000h]
    mov      ecx, dword ptr [esp+30h]
    add      ebx, eax
    add      edx, ebp
    add      ecx, ebp
    add      esp, 18h
    cmp      ebx, edi
    mov      dword ptr [esp+1Ch], edx
    mov      dword ptr [esp+18h], ecx
    jl       fn_1002670D
    mov      eax, dword ptr [esp+28h]
fn_10026759:
    shl      eax, 2
    cmp      eax, edi
    mov      dword ptr [esp+28h], eax
    jl       fn_1002665C
fn_10026768:
    sar      esi, 2
    cmp      esi, 80h
    jg       fn_1002664E
fn_10026777:
    cmp      esi, edi
    mov      ecx, esi
    mov      dword ptr [esp+28h], ecx
    jge      fn_100268E1
fn_10026785:
    mov      eax, ecx
    sub      eax, esi
    cmp      eax, edi
    mov      dword ptr [esp+14h], eax
    jge      fn_100268E9
    mov      ebp, dword ptr [esp+30h]
    mov      ebx, dword ptr [esp+34h]
    mov      edx, esi
    sar      edx, 1
    mov      ecx, ebp
    sub      ecx, edx
    lea      edx, [ebx+ecx*4]
    mov      ecx, dword ptr [esp+2Ch]
    mov      dword ptr [esp+10h], edx
    lea      edx, [ecx+eax*4]
    add      eax, edi
    lea      eax, [ecx+eax*4]
    mov      dword ptr [esp+18h], edx
    mov      dword ptr [esp+1Ch], eax
fn_100267C0:
    mov      ecx, dword ptr [esp+10h]
    mov      edx, dword ptr [esp+18h]
    push     ecx
    push     edx
    push     esi
    call     fn_10026900
    mov      eax, dword ptr [esp+24h]
    push     ebx
    push     ebp
    push     eax
    push     esi
    call     fn_100272A0
    mov      ecx, dword ptr [esp+2Ch]
    mov      edx, dword ptr [esp+38h]
    push     ecx
    push     edx
    push     esi
    call     fn_10026900
    mov      eax, dword ptr [esp+44h]
    push     ebx
    push     ebp
    push     eax
    push     esi
    call     fn_100272A0
    mov      eax, dword ptr [esp+60h]
    mov      ecx, dword ptr [esp+4Ch]
    lea      edx, [eax+eax]
    add      ecx, edx
    mov      edx, dword ptr [esp+50h]
    shl      eax, 3
    add      edx, eax
    mov      dword ptr [esp+50h], edx
    mov      edx, dword ptr [esp+54h]
    add      edx, eax
    add      esp, 38h
    cmp      ecx, edi
    mov      dword ptr [esp+14h], ecx
    mov      dword ptr [esp+1Ch], edx
    jl       fn_100267C0
    mov      ecx, dword ptr [esp+28h]
fn_1002682D:
    lea      eax, [ecx+ecx]
    sub      eax, esi
    cmp      eax, edi
    mov      dword ptr [esp+14h], eax
    jge      fn_100268D2
    mov      edx, ebp
    sub      edx, esi
    shl      ecx, 4
    lea      edx, [ebx+edx*4]
    mov      dword ptr [esp+20h], ecx
    mov      ecx, dword ptr [esp+2Ch]
    mov      dword ptr [esp+10h], edx
    lea      edx, [ecx+eax*4]
    add      eax, edi
    lea      eax, [ecx+eax*4]
    mov      dword ptr [esp+1Ch], edx
    mov      dword ptr [esp+18h], eax
fn_10026864:
    mov      ecx, dword ptr [esp+10h]
    mov      edx, dword ptr [esp+1Ch]
    push     ecx
    push     edx
    push     esi
    call     fn_10026D10
    mov      eax, dword ptr [esp+28h]
    push     ebx
    push     ebp
    push     eax
    push     esi
    call     fn_10027340
    mov      ecx, dword ptr [esp+2Ch]
    mov      edx, dword ptr [esp+34h]
    push     ecx
    push     edx
    push     esi
    call     fn_10026D10
    mov      eax, dword ptr [esp+40h]
    push     ebx
    push     ebp
    push     eax
    push     esi
    call     fn_10027340
    mov      ecx, dword ptr [esp+60h]
    mov      eax, dword ptr [esp+4Ch]
    mov      edx, dword ptr [esp+54h]
    shl      ecx, 2
    add      eax, ecx
    mov      ecx, dword ptr [esp+58h]
    add      edx, ecx
    mov      dword ptr [esp+54h], edx
    mov      edx, dword ptr [esp+50h]
    add      edx, ecx
    add      esp, 38h
    cmp      eax, edi
    mov      dword ptr [esp+14h], eax
    mov      dword ptr [esp+18h], edx
    jl       fn_10026864
    mov      ecx, dword ptr [esp+28h]
fn_100268D2:
    shl      ecx, 2
    cmp      ecx, edi
    mov      dword ptr [esp+28h], ecx
    jl       fn_10026785
fn_100268E1:
    pop      edi
    pop      esi
    pop      ebp
    pop      ebx
    add      esp, 14h
    ret     
fn_100268E9:
    mov      ebx, dword ptr [esp+34h]
    mov      ebp, dword ptr [esp+30h]
    jmp      fn_1002682D
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     

; ---- cftrec3 (orig 10026900) ----
fn_10026900:
    sub      esp, 2Ch
    mov      eax, dword ptr [esp+34h]
    mov      ecx, dword ptr [esp+30h]
    sar      ecx, 3
    cmp      ecx, 2
    push     ebx
    lea      ebx, [ecx+ecx]
    lea      edx, [ebx+ebx]
    fld      dword ptr [eax+edx*4]
    push     esi
    fadd     dword ptr [eax]
    lea      esi, [edx+ebx]
    fld      dword ptr [eax+4]
    push     edi
    fadd     dword ptr [eax+edx*4+4]
    mov      dword ptr [esp+34h], ecx
    fstp     dword ptr [esp+3Ch]
    fld      dword ptr [eax]
    fsub     dword ptr [eax+edx*4]
    fstp     dword ptr [esp+10h]
    fld      dword ptr [eax+4]
    fsub     dword ptr [eax+edx*4+4]
    fstp     dword ptr [esp+14h]
    fld      dword ptr [eax+esi*4]
    fadd     dword ptr [eax+ebx*4]
    fld      dword ptr [eax+ebx*4+4]
    fadd     dword ptr [eax+esi*4+4]
    fstp     dword ptr [esp+40h]
    fld      dword ptr [eax+ebx*4]
    fsub     dword ptr [eax+esi*4]
    fstp     dword ptr [esp+18h]
    fld      dword ptr [eax+ebx*4+4]
    fsub     dword ptr [eax+esi*4+4]
    fstp     dword ptr [esp+0Ch]
    fld      st(0)
    fadd     st, st(2)
    fstp     dword ptr [eax]
    fld      dword ptr [esp+40h]
    fadd     dword ptr [esp+3Ch]
    fstp     dword ptr [eax+4]
    fxch     st(1)
    fsub     st, st(1)
    fstp     dword ptr [eax+ebx*4]
    fstp     st(0)
    fld      dword ptr [esp+3Ch]
    fsub     dword ptr [esp+40h]
    fstp     dword ptr [eax+ebx*4+4]
    fld      dword ptr [esp+10h]
    fsub     dword ptr [esp+0Ch]
    fstp     dword ptr [eax+edx*4]
    fld      dword ptr [esp+18h]
    fadd     dword ptr [esp+14h]
    fstp     dword ptr [eax+edx*4+4]
    mov      edx, dword ptr [esp+44h]
    fld      dword ptr [esp+0Ch]
    fadd     dword ptr [esp+10h]
    fstp     dword ptr [eax+esi*4]
    fld      dword ptr [esp+14h]
    fsub     dword ptr [esp+18h]
    fstp     dword ptr [eax+esi*4+4]
    fld      dword ptr [edx+4]
    jle      fn_10026C35
    lea      ecx, [eax+ebx*4-8]
    mov      dword ptr [esp+1Ch], ecx
    lea      ecx, [eax+ebx*8-8]
    push     ebp
    mov      dword ptr [esp+2Ch], ecx
    lea      ecx, [ebx+ebx*2]
    lea      ebp, [eax+ecx*4]
    lea      ecx, [ebp+8]
    add      edx, 8
    add      ebp, 0FFFFFFF8h
    mov      dword ptr [esp+48h], ebp
    mov      ebp, dword ptr [esp+38h]
    lea      esi, [eax+ebx*4+8]
    mov      dword ptr [esp+30h], edx
    lea      edx, [eax+ebx*8+8]
    shl      ebx, 4
    dec      ebp
    shr      ebp, 1
    lea      edi, [eax+8]
    lea      ebx, [ebx+eax-8]
    mov      dword ptr [esp+34h], ebp
fn_10026A13:
    mov      ebp, dword ptr [esp+30h]
    fld      dword ptr [ebp+8]
    add      ebp, 10h
    fld      dword ptr [ebp-4]
    mov      dword ptr [esp+30h], ebp
    mov      ebp, dword ptr [ebp]
    mov      dword ptr [esp+28h], ebp
    mov      ebp, dword ptr [esp+30h]
    fld      dword ptr [ebp+4]
    fchs    
    fstp     dword ptr [esp+24h]
    fld      dword ptr [edi]
    fadd     dword ptr [edx]
    fld      dword ptr [edx+4]
    fadd     dword ptr [edi+4]
    fstp     dword ptr [esp+40h]
    fld      dword ptr [edi]
    fsub     dword ptr [edx]
    fstp     dword ptr [esp+14h]
    fld      dword ptr [edi+4]
    fsub     dword ptr [edx+4]
    fstp     dword ptr [esp+18h]
    fld      dword ptr [ecx]
    fadd     dword ptr [esi]
    fld      dword ptr [ecx+4]
    fadd     dword ptr [esi+4]
    fstp     dword ptr [esp+44h]
    fld      dword ptr [esi]
    fsub     dword ptr [ecx]
    fstp     dword ptr [esp+1Ch]
    fld      dword ptr [esi+4]
    fsub     dword ptr [ecx+4]
    fstp     dword ptr [esp+10h]
    fld      st(0)
    fadd     st, st(2)
    fstp     dword ptr [edi]
    fld      dword ptr [esp+44h]
    fadd     dword ptr [esp+40h]
    fstp     dword ptr [edi+4]
    fxch     st(1)
    fsub     st, st(1)
    fstp     dword ptr [esi]
    fstp     st(0)
    fld      dword ptr [esp+40h]
    fsub     dword ptr [esp+44h]
    fstp     dword ptr [esi+4]
    fld      dword ptr [esp+14h]
    fsub     dword ptr [esp+10h]
    fld      dword ptr [esp+1Ch]
    fadd     dword ptr [esp+18h]
    fld      st(3)
    fmul     st, st(2)
    fld      st(3)
    fmul     st, st(2)
    fsubp    st(1), st
    fstp     dword ptr [edx]
    fld      st(3)
    fmul     st, st(1)
    fld      st(3)
    fmul     st, st(3)
    faddp    st(1), st
    fstp     dword ptr [edx+4]
    fstp     st(0)
    fstp     st(0)
    fld      dword ptr [esp+10h]
    fadd     dword ptr [esp+14h]
    fld      dword ptr [esp+18h]
    fsub     dword ptr [esp+1Ch]
    fld      dword ptr [esp+24h]
    fmul     st, st(1)
    fld      dword ptr [esp+28h]
    fmul     st, st(3)
    faddp    st(1), st
    fstp     dword ptr [ecx]
    fld      dword ptr [esp+28h]
    fmul     st, st(1)
    fld      dword ptr [esp+24h]
    fmul     st, st(3)
    fsubp    st(1), st
    fstp     dword ptr [ecx+4]
    fstp     st(0)
    fstp     st(0)
    mov      ebp, dword ptr [esp+48h]
    fld      dword ptr [ebp]
    mov      ebp, dword ptr [esp+20h]
    fadd     dword ptr [ebp]
    fld      dword ptr [ebp+4]
    mov      ebp, dword ptr [esp+48h]
    fadd     dword ptr [ebp+4]
    mov      ebp, dword ptr [esp+20h]
    fstp     dword ptr [esp+40h]
    fld      dword ptr [ebp]
    mov      ebp, dword ptr [esp+48h]
    fsub     dword ptr [ebp]
    mov      ebp, dword ptr [esp+20h]
    fstp     dword ptr [esp+14h]
    fld      dword ptr [ebp+4]
    mov      ebp, dword ptr [esp+48h]
    fsub     dword ptr [ebp+4]
    mov      ebp, dword ptr [esp+2Ch]
    fstp     dword ptr [esp+18h]
    fld      dword ptr [ebx]
    fadd     dword ptr [ebp]
    fld      dword ptr [ebx+4]
    fadd     dword ptr [ebp+4]
    fstp     dword ptr [esp+44h]
    fld      dword ptr [ebp]
    fsub     dword ptr [ebx]
    fstp     dword ptr [esp+1Ch]
    fld      dword ptr [ebp+4]
    mov      ebp, dword ptr [esp+20h]
    fsub     dword ptr [ebx+4]
    fstp     dword ptr [esp+10h]
    fld      st(0)
    fadd     st, st(2)
    fstp     dword ptr [ebp]
    fld      dword ptr [esp+44h]
    fadd     dword ptr [esp+40h]
    fstp     dword ptr [ebp+4]
    mov      ebp, dword ptr [esp+2Ch]
    fxch     st(1)
    fsub     st, st(1)
    fstp     dword ptr [ebp]
    fstp     st(0)
    fld      dword ptr [esp+40h]
    fsub     dword ptr [esp+44h]
    fstp     dword ptr [ebp+4]
    mov      ebp, dword ptr [esp+48h]
    fld      dword ptr [esp+14h]
    fsub     dword ptr [esp+10h]
    fld      dword ptr [esp+1Ch]
    fadd     dword ptr [esp+18h]
    fld      st(2)
    fmul     st, st(2)
    fld      st(4)
    fmul     st, st(2)
    fsubp    st(1), st
    fstp     dword ptr [ebp]
    fxch     st(2)
    fmul     st, st(2)
    fxch     st(3)
    fmul     st, st(1)
    faddp    st(3), st
    fxch     st(2)
    fstp     dword ptr [ebp+4]
    fstp     st(0)
    fstp     st(0)
    fld      dword ptr [esp+10h]
    fadd     dword ptr [esp+14h]
    fld      dword ptr [esp+18h]
    fsub     dword ptr [esp+1Ch]
    fld      dword ptr [esp+28h]
    fmul     st, st(1)
    fld      dword ptr [esp+24h]
    fmul     st, st(3)
    faddp    st(1), st
    fstp     dword ptr [ebx]
    fld      dword ptr [esp+24h]
    fmul     st, st(1)
    fld      dword ptr [esp+28h]
    fmul     st, st(3)
    fsubp    st(1), st
    sub      ebp, 8
    fstp     dword ptr [ebx+4]
    mov      dword ptr [esp+48h], ebp
    mov      ebp, dword ptr [esp+2Ch]
    fstp     st(0)
    sub      ebp, 8
    fstp     st(0)
    mov      dword ptr [esp+2Ch], ebp
    sub      dword ptr [esp+20h], 8
    mov      ebp, dword ptr [esp+34h]
    add      ecx, 8
    add      edx, 8
    add      esi, 8
    add      edi, 8
    sub      ebx, 8
    dec      ebp
    mov      dword ptr [esp+34h], ebp
    jne      fn_10026A13
    mov      ecx, dword ptr [esp+38h]
    pop      ebp
fn_10026C35:
    lea      edx, [ecx+ecx*2]
    lea      esi, [edx+ecx*2]
    fld      dword ptr [eax+esi*4]
    lea      edi, [esi+ecx*2]
    fadd     dword ptr [eax+ecx*4]
    fld      dword ptr [eax+esi*4+4]
    fadd     dword ptr [eax+ecx*4+4]
    fstp     dword ptr [esp+3Ch]
    fld      dword ptr [eax+ecx*4]
    fsub     dword ptr [eax+esi*4]
    fstp     dword ptr [esp+10h]
    fld      dword ptr [eax+ecx*4+4]
    fsub     dword ptr [eax+esi*4+4]
    fstp     dword ptr [esp+14h]
    fld      dword ptr [eax+edi*4]
    fadd     dword ptr [eax+edx*4]
    fld      dword ptr [eax+edi*4+4]
    fadd     dword ptr [eax+edx*4+4]
    fstp     dword ptr [esp+40h]
    fld      dword ptr [eax+edx*4]
    fsub     dword ptr [eax+edi*4]
    fstp     dword ptr [esp+18h]
    fld      dword ptr [eax+edx*4+4]
    fsub     dword ptr [eax+edi*4+4]
    fstp     dword ptr [esp+0Ch]
    fld      st(0)
    fadd     st, st(2)
    fstp     dword ptr [eax+ecx*4]
    fld      dword ptr [esp+40h]
    fadd     dword ptr [esp+3Ch]
    fstp     dword ptr [eax+ecx*4+4]
    fxch     st(1)
    fsub     st, st(1)
    fstp     dword ptr [eax+edx*4]
    fstp     st(0)
    fld      dword ptr [esp+3Ch]
    fsub     dword ptr [esp+40h]
    fstp     dword ptr [eax+edx*4+4]
    fld      dword ptr [esp+10h]
    fsub     dword ptr [esp+0Ch]
    fld      dword ptr [esp+18h]
    fadd     dword ptr [esp+14h]
    fld      st(1)
    fsub     st, st(1)
    fmul     st, st(3)
    fstp     dword ptr [eax+esi*4]
    fadd     st, st(1)
    fmul     st, st(2)
    fstp     dword ptr [eax+esi*4+4]
    fstp     st(0)
    fld      dword ptr [esp+0Ch]
    fadd     dword ptr [esp+10h]
    fld      dword ptr [esp+14h]
    fsub     dword ptr [esp+18h]
    fld      st(0)
    fadd     st, st(2)
    fmul     st, st(3)
    fchs    
    fstp     dword ptr [eax+edi*4]
    fsub     st, st(1)
    fmul     st, st(2)
    fchs    
    fstp     dword ptr [eax+edi*4+4]
    pop      edi
    pop      esi
    fstp     st(0)
    pop      ebx
    fstp     st(0)
    add      esp, 2Ch
    ret     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     

; ---- cftrec4 (orig 10026D10) ----
fn_10026D10:
    sub      esp, 4Ch
    mov      eax, dword ptr [esp+54h]
    mov      edx, dword ptr [esp+50h]
    push     ebp
    mov      ebp, dword ptr [esp+5Ch]
    fld      dword ptr [ebp+4]
    sar      edx, 3
    cmp      edx, 2
    fld      dword ptr [eax]
    lea      ecx, [edx+edx]
    push     esi
    lea      esi, [ecx+ecx]
    fsub     dword ptr [eax+esi*4+4]
    push     edi
    fld      dword ptr [eax+4]
    lea      edi, [esi+ecx]
    fadd     dword ptr [eax+esi*4]
    mov      dword ptr [esp+54h], edx
    fstp     dword ptr [esp+4Ch]
    fld      dword ptr [eax+esi*4+4]
    fadd     dword ptr [eax]
    fstp     dword ptr [esp+14h]
    fld      dword ptr [eax+4]
    fsub     dword ptr [eax+esi*4]
    fstp     dword ptr [esp+10h]
    fld      dword ptr [eax+ecx*4]
    fsub     dword ptr [eax+edi*4+4]
    fld      dword ptr [eax+edi*4]
    fadd     dword ptr [eax+ecx*4+4]
    fld      dword ptr [eax+ecx*4]
    fadd     dword ptr [eax+edi*4+4]
    fstp     dword ptr [esp+1Ch]
    fld      dword ptr [eax+ecx*4+4]
    fsub     dword ptr [eax+edi*4]
    fstp     dword ptr [esp+18h]
    fld      st(1)
    fsub     st, st(1)
    fmul     st, st(4)
    fstp     dword ptr [esp+5Ch]
    fadd     st, st(1)
    fmul     st, st(3)
    fstp     dword ptr [esp+60h]
    fstp     st(0)
    fld      dword ptr [esp+5Ch]
    fadd     st, st(1)
    fstp     dword ptr [eax]
    fld      dword ptr [esp+60h]
    fadd     dword ptr [esp+4Ch]
    fstp     dword ptr [eax+4]
    fsub     dword ptr [esp+5Ch]
    fstp     dword ptr [eax+ecx*4]
    fld      dword ptr [esp+4Ch]
    fsub     dword ptr [esp+60h]
    fstp     dword ptr [eax+ecx*4+4]
    fld      dword ptr [esp+1Ch]
    fsub     dword ptr [esp+18h]
    fmul     st, st(1)
    fstp     dword ptr [esp+5Ch]
    fld      dword ptr [esp+18h]
    fadd     dword ptr [esp+1Ch]
    fmulp    st(1), st
    fld      dword ptr [esp+14h]
    fsub     st, st(1)
    fstp     dword ptr [eax+esi*4]
    fld      dword ptr [esp+5Ch]
    fadd     dword ptr [esp+10h]
    fstp     dword ptr [eax+esi*4+4]
    lea      esi, [ecx+ecx]
    fadd     dword ptr [esp+14h]
    fstp     dword ptr [eax+edi*4]
    fld      dword ptr [esp+10h]
    fsub     dword ptr [esp+5Ch]
    fstp     dword ptr [eax+edi*4+4]
    jle      fn_10027161
    lea      edx, [ebp+esi*4+8]
    mov      dword ptr [esp+4Ch], edx
    add      ebp, 8
    lea      edx, [eax+ecx*4-8]
    mov      dword ptr [esp+48h], ebp
    mov      dword ptr [esp+2Ch], edx
    lea      edx, [eax+ecx*8-8]
    mov      dword ptr [esp+28h], edx
    lea      edx, [ecx+ecx*2]
    lea      ebp, [eax+edx*4]
    lea      edx, [ebp+8]
    add      ebp, 0FFFFFFF8h
    mov      dword ptr [esp+24h], ebp
    mov      ebp, ecx
    shl      ebp, 4
    lea      ebp, [eax+ebp-8]
    mov      dword ptr [esp+30h], ebp
    mov      ebp, dword ptr [esp+54h]
    dec      ebp
    shr      ebp, 1
    push     ebx
    lea      ebx, [eax+8]
    lea      edi, [eax+ecx*4+8]
    lea      esi, [eax+ecx*8+8]
    mov      dword ptr [esp+54h], ebp
fn_10026E56:
    mov      ebp, dword ptr [esp+4Ch]
    fld      dword ptr [ebp+8]
    add      ebp, 10h
    fld      dword ptr [ebp-4]
    mov      dword ptr [esp+4Ch], ebp
    mov      ebp, dword ptr [ebp]
    mov      dword ptr [esp+48h], ebp
    mov      ebp, dword ptr [esp+4Ch]
    fld      dword ptr [ebp+4]
    mov      ebp, dword ptr [esp+50h]
    fchs    
    sub      ebp, 10h
    fstp     dword ptr [esp+44h]
    mov      dword ptr [esp+50h], ebp
    fld      dword ptr [ebp-8]
    fld      dword ptr [ebp-4]
    mov      ebp, dword ptr [ebp]
    mov      dword ptr [esp+3Ch], ebp
    mov      ebp, dword ptr [esp+50h]
    fld      dword ptr [ebp+4]
    fchs    
    fstp     dword ptr [esp+40h]
    fld      dword ptr [ebx]
    fsub     dword ptr [esi+4]
    fld      dword ptr [ebx+4]
    fadd     dword ptr [esi]
    fld      dword ptr [ebx]
    fadd     dword ptr [esi+4]
    fstp     dword ptr [esp+18h]
    fld      dword ptr [ebx+4]
    fsub     dword ptr [esi]
    fstp     dword ptr [esp+14h]
    fld      dword ptr [edi]
    fsub     dword ptr [edx+4]
    fstp     dword ptr [esp+24h]
    fld      dword ptr [edi+4]
    fadd     dword ptr [edx]
    fstp     dword ptr [esp+10h]
    fld      dword ptr [edi]
    fadd     dword ptr [edx+4]
    fstp     dword ptr [esp+20h]
    fld      dword ptr [edi+4]
    fsub     dword ptr [edx]
    fstp     dword ptr [esp+1Ch]
    fld      st(5)
    fmul     st, st(2)
    fld      st(5)
    fmul     st, st(2)
    fsubp    st(1), st
    fstp     dword ptr [esp+60h]
    fld      st(5)
    fmul     st, st(1)
    fld      st(5)
    fmul     st, st(3)
    faddp    st(1), st
    fstp     dword ptr [esp+64h]
    fstp     st(0)
    fstp     st(0)
    fld      st(0)
    fmul     dword ptr [esp+24h]
    fld      st(2)
    fmul     dword ptr [esp+10h]
    fsubp    st(1), st
    fld      st(1)
    fmul     dword ptr [esp+10h]
    fld      st(3)
    fmul     dword ptr [esp+24h]
    faddp    st(1), st
    fstp     dword ptr [esp+10h]
    fld      st(0)
    fadd     dword ptr [esp+60h]
    fstp     dword ptr [ebx]
    fld      dword ptr [esp+10h]
    fadd     dword ptr [esp+64h]
    fstp     dword ptr [ebx+4]
    fld      dword ptr [esp+60h]
    fsub     st, st(1)
    fstp     dword ptr [edi]
    fstp     st(0)
    fld      dword ptr [esp+64h]
    fsub     dword ptr [esp+10h]
    fstp     dword ptr [edi+4]
    mov      ebp, dword ptr [esp+30h]
    fld      dword ptr [esp+44h]
    fmul     dword ptr [esp+14h]
    fld      dword ptr [esp+48h]
    fmul     dword ptr [esp+18h]
    faddp    st(1), st
    fld      dword ptr [esp+48h]
    fmul     dword ptr [esp+14h]
    fld      dword ptr [esp+44h]
    fmul     dword ptr [esp+18h]
    fsubp    st(1), st
    fstp     dword ptr [esp+64h]
    fld      dword ptr [esp+3Ch]
    fmul     dword ptr [esp+1Ch]
    fld      dword ptr [esp+40h]
    fmul     dword ptr [esp+20h]
    faddp    st(1), st
    fld      dword ptr [esp+40h]
    fmul     dword ptr [esp+1Ch]
    fld      dword ptr [esp+3Ch]
    fmul     dword ptr [esp+20h]
    fsubp    st(1), st
    fstp     dword ptr [esp+10h]
    fld      st(0)
    fadd     st, st(2)
    fstp     dword ptr [esi]
    fld      dword ptr [esp+10h]
    fadd     dword ptr [esp+64h]
    fstp     dword ptr [esi+4]
    fxch     st(1)
    fsub     st, st(1)
    fstp     dword ptr [edx]
    fstp     st(0)
    fld      dword ptr [esp+64h]
    fsub     dword ptr [esp+10h]
    fstp     dword ptr [edx+4]
    fld      dword ptr [ebp]
    mov      ebp, dword ptr [esp+28h]
    fsub     dword ptr [ebp+4]
    fld      dword ptr [ebp]
    mov      ebp, dword ptr [esp+30h]
    fadd     dword ptr [ebp+4]
    fld      dword ptr [ebp]
    mov      ebp, dword ptr [esp+28h]
    fadd     dword ptr [ebp+4]
    mov      ebp, dword ptr [esp+30h]
    fstp     dword ptr [esp+18h]
    fld      dword ptr [ebp+4]
    mov      ebp, dword ptr [esp+28h]
    fsub     dword ptr [ebp]
    mov      ebp, dword ptr [esp+2Ch]
    fstp     dword ptr [esp+14h]
    fld      dword ptr [ebp]
    mov      ebp, dword ptr [esp+34h]
    fsub     dword ptr [ebp+4]
    mov      ebp, dword ptr [esp+2Ch]
    fstp     dword ptr [esp+24h]
    fld      dword ptr [ebp+4]
    mov      ebp, dword ptr [esp+34h]
    fadd     dword ptr [ebp]
    fstp     dword ptr [esp+10h]
    fld      dword ptr [ebp+4]
    mov      ebp, dword ptr [esp+2Ch]
    fadd     dword ptr [ebp]
    fstp     dword ptr [esp+20h]
    fld      dword ptr [ebp+4]
    mov      ebp, dword ptr [esp+34h]
    fsub     dword ptr [ebp]
    fstp     dword ptr [esp+1Ch]
    fld      st(3)
    fmul     st, st(2)
    fld      st(3)
    fmul     st, st(2)
    fsubp    st(1), st
    fstp     dword ptr [esp+60h]
    fxch     st(3)
    fmul     st, st(3)
    fxch     st(2)
    fmul     st, st(1)
    faddp    st(2), st
    fxch     st(1)
    mov      ebp, dword ptr [esp+30h]
    fstp     dword ptr [esp+64h]
    add      edx, 8
    fxch     st(1)
    add      esi, 8
    fstp     st(0)
    add      edi, 8
    fstp     st(0)
    add      ebx, 8
    fld      st(0)
    fmul     dword ptr [esp+24h]
    fld      st(2)
    fmul     dword ptr [esp+10h]
    fsubp    st(1), st
    fstp     dword ptr [esp+38h]
    fmul     dword ptr [esp+10h]
    fxch     st(1)
    fmul     dword ptr [esp+24h]
    faddp    st(1), st
    fld      dword ptr [esp+38h]
    fadd     dword ptr [esp+60h]
    fstp     dword ptr [ebp]
    fld      st(0)
    fadd     dword ptr [esp+64h]
    fstp     dword ptr [ebp+4]
    mov      ebp, dword ptr [esp+2Ch]
    fld      dword ptr [esp+60h]
    fsub     dword ptr [esp+38h]
    fstp     dword ptr [ebp]
    fld      dword ptr [esp+64h]
    fsub     st, st(1)
    fstp     dword ptr [ebp+4]
    mov      ebp, dword ptr [esp+28h]
    fstp     st(0)
    fld      dword ptr [esp+40h]
    fmul     dword ptr [esp+14h]
    fld      dword ptr [esp+3Ch]
    fmul     dword ptr [esp+18h]
    faddp    st(1), st
    fld      dword ptr [esp+3Ch]
    fmul     dword ptr [esp+14h]
    fld      dword ptr [esp+40h]
    fmul     dword ptr [esp+18h]
    fsubp    st(1), st
    fstp     dword ptr [esp+64h]
    fld      dword ptr [esp+48h]
    fmul     dword ptr [esp+1Ch]
    fld      dword ptr [esp+44h]
    fmul     dword ptr [esp+20h]
    faddp    st(1), st
    fld      dword ptr [esp+44h]
    fmul     dword ptr [esp+1Ch]
    fld      dword ptr [esp+48h]
    fmul     dword ptr [esp+20h]
    fsubp    st(1), st
    fstp     dword ptr [esp+10h]
    fld      st(0)
    fadd     st, st(2)
    fstp     dword ptr [ebp]
    fld      dword ptr [esp+10h]
    fadd     dword ptr [esp+64h]
    fstp     dword ptr [ebp+4]
    mov      ebp, dword ptr [esp+34h]
    fxch     st(1)
    sub      ebp, 8
    fsub     st, st(1)
    mov      dword ptr [esp+34h], ebp
    fstp     dword ptr [ebp+8]
    fstp     st(0)
    fld      dword ptr [esp+64h]
    fsub     dword ptr [esp+10h]
    fstp     dword ptr [ebp+0Ch]
    mov      ebp, dword ptr [esp+28h]
    sub      ebp, 8
    mov      dword ptr [esp+28h], ebp
    sub      dword ptr [esp+2Ch], 8
    sub      dword ptr [esp+30h], 8
    dec      dword ptr [esp+54h]
    jne      fn_10026E56
    mov      edx, dword ptr [esp+58h]
    mov      ebp, dword ptr [esp+68h]
    pop      ebx
fn_10027161:
    fld      dword ptr [ebp+ecx*4]
    lea      esi, [ecx+edx]
    fld      dword ptr [ebp+ecx*4+4]
    lea      edi, [esi+ecx]
    fld      dword ptr [eax+edx*4]
    add      ecx, edi
    fsub     dword ptr [eax+edi*4+4]
    fld      dword ptr [eax+edx*4+4]
    fadd     dword ptr [eax+edi*4]
    fld      dword ptr [eax+edx*4]
    fadd     dword ptr [eax+edi*4+4]
    fstp     dword ptr [esp+14h]
    fld      dword ptr [eax+edx*4+4]
    fsub     dword ptr [eax+edi*4]
    fstp     dword ptr [esp+10h]
    fld      dword ptr [eax+esi*4]
    fsub     dword ptr [eax+ecx*4+4]
    fstp     dword ptr [esp+20h]
    fld      dword ptr [eax+ecx*4]
    fadd     dword ptr [eax+esi*4+4]
    fstp     dword ptr [esp+0Ch]
    fld      dword ptr [eax+esi*4]
    fadd     dword ptr [eax+ecx*4+4]
    fstp     dword ptr [esp+1Ch]
    fld      dword ptr [eax+esi*4+4]
    fsub     dword ptr [eax+ecx*4]
    fstp     dword ptr [esp+18h]
    fld      st(3)
    fmul     st, st(2)
    fld      st(3)
    fmul     st, st(2)
    fsubp    st(1), st
    fstp     dword ptr [esp+5Ch]
    fld      st(3)
    fmul     st, st(1)
    fld      st(3)
    fmul     st, st(3)
    faddp    st(1), st
    fstp     st(2)
    fstp     st(0)
    fld      st(1)
    fmul     dword ptr [esp+20h]
    fld      st(3)
    fmul     dword ptr [esp+0Ch]
    fsubp    st(1), st
    fld      st(2)
    fmul     dword ptr [esp+0Ch]
    fld      st(4)
    fmul     dword ptr [esp+20h]
    faddp    st(1), st
    fstp     dword ptr [esp+0Ch]
    fld      st(0)
    fadd     dword ptr [esp+5Ch]
    fstp     dword ptr [eax+edx*4]
    fld      dword ptr [esp+0Ch]
    fadd     st, st(2)
    fstp     dword ptr [eax+edx*4+4]
    fld      dword ptr [esp+5Ch]
    fsub     st, st(1)
    fstp     dword ptr [eax+esi*4]
    fstp     st(0)
    fsub     dword ptr [esp+0Ch]
    fstp     dword ptr [eax+esi*4+4]
    fld      st(0)
    fmul     dword ptr [esp+14h]
    fld      st(2)
    fmul     dword ptr [esp+10h]
    fsubp    st(1), st
    fstp     dword ptr [esp+5Ch]
    fld      st(0)
    fmul     dword ptr [esp+10h]
    fld      st(2)
    fmul     dword ptr [esp+14h]
    faddp    st(1), st
    fstp     dword ptr [esp+60h]
    fld      st(1)
    fmul     dword ptr [esp+1Ch]
    fld      st(1)
    fmul     dword ptr [esp+18h]
    fsubp    st(1), st
    fstp     dword ptr [esp+34h]
    fxch     st(1)
    fmul     dword ptr [esp+18h]
    fxch     st(1)
    fmul     dword ptr [esp+1Ch]
    faddp    st(1), st
    fld      dword ptr [esp+5Ch]
    fsub     dword ptr [esp+34h]
    fstp     dword ptr [eax+edi*4]
    fld      dword ptr [esp+60h]
    fsub     st, st(1)
    fstp     dword ptr [eax+edi*4+4]
    pop      edi
    fld      dword ptr [esp+30h]
    pop      esi
    fadd     dword ptr [esp+54h]
    pop      ebp
    fstp     dword ptr [eax+ecx*4]
    fadd     dword ptr [esp+54h]
    fstp     dword ptr [eax+ecx*4+4]
    add      esp, 4Ch
    ret     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     

; ---- cftrec0 (orig 100272A0) ----
fn_100272A0:
    cmp      dword ptr [esp+4], 80h
    push     esi
    push     edi
    jne      fn_100272F8
    mov      edi, dword ptr [esp+10h]
    push     ebx
    mov      ebx, dword ptr [esp+1Ch]
    push     ebp
    mov      ebp, dword ptr [esp+1Ch]
    lea      esi, [ebx+ebp*4-20h]
    push     esi
    push     edi
    call     fn_100273E0
    lea      eax, [ebx+ebp*4-80h]
    push     eax
    lea      ecx, [edi+00000080h]
    push     ecx
    call     fn_100279E0
    lea      edx, [edi+00000100h]
    push     esi
    push     edx
    call     fn_100273E0
    push     esi
    add      edi, 180h
    push     edi
    call     fn_100273E0
    add      esp, 20h
    pop      ebp
    pop      ebx
    pop      edi
    pop      esi
    ret     
fn_100272F8:
    mov      eax, dword ptr [esp+18h]
    mov      ecx, dword ptr [esp+14h]
    mov      edi, dword ptr [esp+10h]
    lea      esi, [eax+ecx*4-40h]
    push     esi
    push     edi
    call     fn_100280E0
    lea      edx, [edi+40h]
    push     esi
    push     edx
    call     fn_10028310
    lea      eax, [edi+00000080h]
    push     esi
    push     eax
    call     fn_100280E0
    push     esi
    add      edi, 0C0h
    push     edi
    call     fn_100280E0
    add      esp, 20h
    pop      edi
    pop      esi
    ret     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     

; ---- cftfx41 (orig 10027340) ----
fn_10027340:
    cmp      dword ptr [esp+4], 80h
    push     esi
    push     edi
    jne      fn_10027398
    mov      esi, dword ptr [esp+10h]
    push     ebx
    mov      ebx, dword ptr [esp+1Ch]
    push     ebp
    mov      ebp, dword ptr [esp+1Ch]
    lea      edi, [ebx+ebp*4-20h]
    push     edi
    push     esi
    call     fn_100273E0
    lea      ebx, [ebx+ebp*4-80h]
    lea      eax, [esi+00000080h]
    push     ebx
    push     eax
    call     fn_100279E0
    lea      ecx, [esi+00000100h]
    push     edi
    push     ecx
    call     fn_100273E0
    push     ebx
    add      esi, 180h
    push     esi
    call     fn_100279E0
    add      esp, 20h
    pop      ebp
    pop      ebx
    pop      edi
    pop      esi
    ret     
fn_10027398:
    mov      edx, dword ptr [esp+18h]
    mov      eax, dword ptr [esp+14h]
    mov      edi, dword ptr [esp+10h]
    lea      esi, [edx+eax*4-40h]
    push     esi
    push     edi
    call     fn_100280E0
    lea      ecx, [edi+40h]
    push     esi
    push     ecx
    call     fn_10028310
    lea      edx, [edi+00000080h]
    push     esi
    push     edx
    call     fn_100280E0
    push     esi
    add      edi, 0C0h
    push     edi
    call     fn_10028310
    add      esp, 20h
    pop      edi
    pop      esi
    ret     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     

; ---- cftf161 (orig 100273E0) ----
fn_100273E0:
    sub      esp, 94h
    mov      eax, dword ptr [esp+0000009Ch]
    fld      dword ptr [eax+4]
    fld      st(0)
    fmul     dword ptr [eax+8]
    fld      st(0)
    fadd     dword ptr [eax+8]
    mov      eax, dword ptr [esp+00000098h]
    fld      dword ptr [eax]
    fadd     dword ptr [eax+40h]
    fld      dword ptr [eax+4]
    fadd     dword ptr [eax+44h]
    fstp     dword ptr [esp+10h]
    fld      dword ptr [eax]
    fsub     dword ptr [eax+40h]
    fstp     dword ptr [esp+4]
    fld      dword ptr [eax+4]
    fsub     dword ptr [eax+44h]
    fstp     dword ptr [esp+8]
    fld      dword ptr [eax+60h]
    fadd     dword ptr [eax+20h]
    fld      dword ptr [eax+24h]
    fadd     dword ptr [eax+64h]
    fstp     dword ptr [esp+0Ch]
    fld      dword ptr [eax+20h]
    fsub     dword ptr [eax+60h]
    fstp     dword ptr [esp]
    fld      dword ptr [eax+24h]
    fsub     dword ptr [eax+64h]
    fstp     dword ptr [esp+14h]
    fld      st(0)
    fadd     st, st(2)
    fstp     dword ptr [esp+58h]
    fld      dword ptr [esp+0Ch]
    fadd     dword ptr [esp+10h]
    fstp     dword ptr [esp+68h]
    fxch     st(1)
    fsub     st, st(1)
    fstp     dword ptr [esp+40h]
    fstp     st(0)
    fld      dword ptr [esp+10h]
    fsub     dword ptr [esp+0Ch]
    fstp     dword ptr [esp+48h]
    fld      dword ptr [esp+4]
    fsub     dword ptr [esp+14h]
    fstp     dword ptr [esp+64h]
    fld      dword ptr [esp]
    fadd     dword ptr [esp+8]
    fstp     dword ptr [esp+7Ch]
    fld      dword ptr [esp+14h]
    fadd     dword ptr [esp+4]
    fstp     dword ptr [esp+74h]
    fld      dword ptr [esp+8]
    fsub     dword ptr [esp]
    fstp     dword ptr [esp+5Ch]
    fld      dword ptr [eax+48h]
    fadd     dword ptr [eax+8]
    fld      dword ptr [eax+0Ch]
    fadd     dword ptr [eax+4Ch]
    fstp     dword ptr [esp+10h]
    fld      dword ptr [eax+8]
    fsub     dword ptr [eax+48h]
    fstp     dword ptr [esp+4]
    fld      dword ptr [eax+0Ch]
    fsub     dword ptr [eax+4Ch]
    fstp     dword ptr [esp+8]
    fld      dword ptr [eax+68h]
    fadd     dword ptr [eax+28h]
    fld      dword ptr [eax+2Ch]
    fadd     dword ptr [eax+6Ch]
    fstp     dword ptr [esp+0Ch]
    fld      dword ptr [eax+28h]
    fsub     dword ptr [eax+68h]
    fstp     dword ptr [esp]
    fld      dword ptr [eax+2Ch]
    fsub     dword ptr [eax+6Ch]
    fstp     dword ptr [esp+14h]
    fld      st(0)
    fadd     st, st(2)
    fstp     dword ptr [esp+78h]
    fld      dword ptr [esp+0Ch]
    fadd     dword ptr [esp+10h]
    fstp     dword ptr [esp+00000088h]
    fxch     st(1)
    fsub     st, st(1)
    fstp     dword ptr [esp+20h]
    fstp     st(0)
    fld      dword ptr [esp+10h]
    fsub     dword ptr [esp+0Ch]
    fstp     dword ptr [esp+28h]
    fld      dword ptr [esp+4]
    fsub     dword ptr [esp+14h]
    fld      dword ptr [esp]
    fadd     dword ptr [esp+8]
    fld      st(1)
    fmul     st, st(3)
    fld      st(1)
    fmul     st, st(5)
    fsubp    st(1), st
    fstp     dword ptr [esp+6Ch]
    fmul     st, st(2)
    fxch     st(1)
    fmul     st, st(3)
    faddp    st(1), st
    fstp     dword ptr [esp+0000008Ch]
    fld      dword ptr [esp+14h]
    fadd     dword ptr [esp+4]
    fld      dword ptr [esp+8]
    fsub     dword ptr [esp]
    fld      st(1)
    fmul     st, st(4)
    fld      st(1)
    fmul     st, st(4)
    fsubp    st(1), st
    fstp     dword ptr [esp+2Ch]
    fxch     st(1)
    fmul     st, st(2)
    fxch     st(1)
    fmul     st, st(3)
    faddp    st(1), st
    fstp     dword ptr [esp+00000084h]
    fld      dword ptr [eax+50h]
    fadd     dword ptr [eax+10h]
    fld      dword ptr [eax+14h]
    fadd     dword ptr [eax+54h]
    fstp     dword ptr [esp+10h]
    fld      dword ptr [eax+10h]
    fsub     dword ptr [eax+50h]
    fstp     dword ptr [esp+4]
    fld      dword ptr [eax+14h]
    fsub     dword ptr [eax+54h]
    fstp     dword ptr [esp+8]
    fld      dword ptr [eax+70h]
    fadd     dword ptr [eax+30h]
    fld      dword ptr [eax+34h]
    fadd     dword ptr [eax+74h]
    fstp     dword ptr [esp+0Ch]
    fld      dword ptr [eax+30h]
    fsub     dword ptr [eax+70h]
    fstp     dword ptr [esp]
    fld      dword ptr [eax+34h]
    fsub     dword ptr [eax+74h]
    fstp     dword ptr [esp+14h]
    fld      st(0)
    fadd     st, st(2)
    fstp     dword ptr [esp+60h]
    fld      dword ptr [esp+0Ch]
    fadd     dword ptr [esp+10h]
    fstp     dword ptr [esp+70h]
    fxch     st(1)
    fsub     st, st(1)
    fstp     dword ptr [esp+50h]
    fstp     st(0)
    fld      dword ptr [esp+10h]
    fsub     dword ptr [esp+0Ch]
    fstp     dword ptr [esp+38h]
    fld      dword ptr [esp+4]
    fsub     dword ptr [esp+14h]
    fld      dword ptr [esp]
    fadd     dword ptr [esp+8]
    fld      st(1)
    fsub     st, st(1)
    fmul     st, st(5)
    fstp     dword ptr [esp+3Ch]
    fadd     st, st(1)
    fmul     st, st(4)
    fstp     dword ptr [esp+44h]
    fstp     st(0)
    fld      dword ptr [esp+14h]
    fadd     dword ptr [esp+4]
    fld      dword ptr [esp+8]
    fsub     dword ptr [esp]
    fld      st(0)
    fadd     st, st(2)
    fmul     st, st(5)
    fstp     dword ptr [esp+4Ch]
    fsub     st, st(1)
    fmul     st, st(4)
    fstp     dword ptr [esp+24h]
    fstp     st(0)
    fld      dword ptr [eax+18h]
    fadd     dword ptr [eax+58h]
    fld      dword ptr [eax+5Ch]
    fadd     dword ptr [eax+1Ch]
    fstp     dword ptr [esp+10h]
    fld      dword ptr [eax+18h]
    fsub     dword ptr [eax+58h]
    fstp     dword ptr [esp+4]
    fld      dword ptr [eax+1Ch]
    fsub     dword ptr [eax+5Ch]
    fstp     dword ptr [esp+8]
    fld      dword ptr [eax+38h]
    fadd     dword ptr [eax+78h]
    fld      dword ptr [eax+7Ch]
    fadd     dword ptr [eax+3Ch]
    fstp     dword ptr [esp+0Ch]
    fld      dword ptr [eax+38h]
    fsub     dword ptr [eax+78h]
    fstp     dword ptr [esp]
    fld      dword ptr [eax+3Ch]
    fsub     dword ptr [eax+7Ch]
    fstp     dword ptr [esp+14h]
    fld      st(0)
    fadd     st, st(2)
    fstp     dword ptr [esp+00000080h]
    fld      dword ptr [esp+0Ch]
    fadd     dword ptr [esp+10h]
    fstp     dword ptr [esp+00000090h]
    fxch     st(1)
    fsub     st, st(1)
    fstp     dword ptr [esp+30h]
    fstp     st(0)
    fld      dword ptr [esp+10h]
    fsub     dword ptr [esp+0Ch]
    fstp     dword ptr [esp+1Ch]
    fld      dword ptr [esp+4]
    fsub     dword ptr [esp+14h]
    fld      dword ptr [esp]
    fadd     dword ptr [esp+8]
    fld      st(1)
    fmul     st, st(4)
    fld      st(1)
    fmul     st, st(4)
    fsubp    st(1), st
    fstp     dword ptr [esp+18h]
    fxch     st(1)
    fmul     st, st(2)
    fxch     st(1)
    fmul     st, st(3)
    faddp    st(1), st
    fstp     dword ptr [esp+54h]
    fld      dword ptr [esp+14h]
    fadd     dword ptr [esp+4]
    fld      dword ptr [esp+8]
    fsub     dword ptr [esp]
    fld      st(1)
    fmul     st, st(3)
    fld      st(1)
    fmul     st, st(5)
    fsubp    st(1), st
    fstp     dword ptr [esp]
    fmul     st, st(2)
    fxch     st(1)
    fmul     st, st(3)
    faddp    st(1), st
    fstp     st(2)
    fstp     st(0)
    fld      dword ptr [esp+74h]
    fsub     dword ptr [esp+4Ch]
    fstp     dword ptr [esp+34h]
    fld      dword ptr [esp+5Ch]
    fsub     dword ptr [esp+24h]
    fstp     dword ptr [esp+10h]
    fld      dword ptr [esp+4Ch]
    fadd     dword ptr [esp+74h]
    fstp     dword ptr [esp+4]
    fld      dword ptr [esp+24h]
    fadd     dword ptr [esp+5Ch]
    fstp     dword ptr [esp+8]
    fld      dword ptr [esp+2Ch]
    fsub     dword ptr [esp]
    fstp     dword ptr [esp+14h]
    fld      dword ptr [esp+00000084h]
    fsub     st, st(1)
    fstp     dword ptr [esp+0Ch]
    fld      dword ptr [esp]
    fadd     dword ptr [esp+2Ch]
    fstp     dword ptr [esp]
    fadd     dword ptr [esp+00000084h]
    fld      dword ptr [esp+14h]
    fadd     dword ptr [esp+34h]
    fstp     dword ptr [eax+60h]
    fld      dword ptr [esp+0Ch]
    fadd     dword ptr [esp+10h]
    fstp     dword ptr [eax+64h]
    fld      dword ptr [esp+34h]
    fsub     dword ptr [esp+14h]
    fstp     dword ptr [eax+68h]
    fld      dword ptr [esp+10h]
    fsub     dword ptr [esp+0Ch]
    fstp     dword ptr [eax+6Ch]
    fld      dword ptr [esp+4]
    fsub     st, st(1)
    fstp     dword ptr [eax+70h]
    fld      dword ptr [esp]
    fadd     dword ptr [esp+8]
    fstp     dword ptr [eax+74h]
    fadd     dword ptr [esp+4]
    fstp     dword ptr [eax+78h]
    fld      dword ptr [esp+8]
    fsub     dword ptr [esp]
    fstp     dword ptr [eax+7Ch]
    fld      dword ptr [esp+3Ch]
    fadd     dword ptr [esp+64h]
    fld      dword ptr [esp+44h]
    fadd     dword ptr [esp+7Ch]
    fstp     dword ptr [esp+10h]
    fld      dword ptr [esp+64h]
    fsub     dword ptr [esp+3Ch]
    fstp     dword ptr [esp+4]
    fld      dword ptr [esp+7Ch]
    fsub     dword ptr [esp+44h]
    fstp     dword ptr [esp+8]
    fld      dword ptr [esp+18h]
    fadd     dword ptr [esp+6Ch]
    fld      dword ptr [esp+54h]
    fadd     dword ptr [esp+0000008Ch]
    fstp     dword ptr [esp+0Ch]
    fld      dword ptr [esp+6Ch]
    fsub     dword ptr [esp+18h]
    fstp     dword ptr [esp]
    fld      dword ptr [esp+0000008Ch]
    fsub     dword ptr [esp+54h]
    fstp     dword ptr [esp+14h]
    fld      st(0)
    fadd     st, st(2)
    fstp     dword ptr [eax+40h]
    fld      dword ptr [esp+0Ch]
    fadd     dword ptr [esp+10h]
    fstp     dword ptr [eax+44h]
    fxch     st(1)
    fsub     st, st(1)
    fstp     dword ptr [eax+48h]
    fstp     st(0)
    fld      dword ptr [esp+10h]
    fsub     dword ptr [esp+0Ch]
    fstp     dword ptr [eax+4Ch]
    fld      dword ptr [esp+4]
    fsub     dword ptr [esp+14h]
    fstp     dword ptr [eax+50h]
    fld      dword ptr [esp]
    fadd     dword ptr [esp+8]
    fstp     dword ptr [eax+54h]
    fld      dword ptr [esp+14h]
    fadd     dword ptr [esp+4]
    fstp     dword ptr [eax+58h]
    fld      dword ptr [esp+8]
    fsub     dword ptr [esp]
    fstp     dword ptr [eax+5Ch]
    fld      dword ptr [esp+20h]
    fsub     dword ptr [esp+1Ch]
    fld      dword ptr [esp+30h]
    fadd     dword ptr [esp+28h]
    fld      st(1)
    fsub     st, st(1)
    fmul     st, st(3)
    fstp     dword ptr [esp+14h]
    fadd     st, st(1)
    fmul     st, st(2)
    fstp     dword ptr [esp+0Ch]
    fstp     st(0)
    fld      dword ptr [esp+1Ch]
    fadd     dword ptr [esp+20h]
    fld      dword ptr [esp+28h]
    fsub     dword ptr [esp+30h]
    fld      st(1)
    fsub     st, st(1)
    fmul     st, st(3)
    fstp     dword ptr [esp]
    fadd     st, st(1)
    fmulp    st(2), st
    fstp     st(0)
    fld      dword ptr [esp+40h]
    fsub     dword ptr [esp+38h]
    fld      dword ptr [esp+50h]
    fadd     dword ptr [esp+48h]
    fstp     dword ptr [esp+10h]
    fld      dword ptr [esp+38h]
    fadd     dword ptr [esp+40h]
    fstp     dword ptr [esp+4]
    fld      dword ptr [esp+48h]
    fsub     dword ptr [esp+50h]
    fstp     dword ptr [esp+8]
    fld      dword ptr [esp+14h]
    fadd     st, st(1)
    fstp     dword ptr [eax+20h]
    fld      dword ptr [esp+0Ch]
    fadd     dword ptr [esp+10h]
    fstp     dword ptr [eax+24h]
    fsub     dword ptr [esp+14h]
    fstp     dword ptr [eax+28h]
    fld      dword ptr [esp+10h]
    fsub     dword ptr [esp+0Ch]
    fstp     dword ptr [eax+2Ch]
    fld      dword ptr [esp+4]
    fsub     st, st(1)
    fstp     dword ptr [eax+30h]
    fld      dword ptr [esp]
    fadd     dword ptr [esp+8]
    fstp     dword ptr [eax+34h]
    fadd     dword ptr [esp+4]
    fstp     dword ptr [eax+38h]
    fld      dword ptr [esp+8]
    fsub     dword ptr [esp]
    fstp     dword ptr [eax+3Ch]
    fld      dword ptr [esp+60h]
    fadd     dword ptr [esp+58h]
    fld      dword ptr [esp+70h]
    fadd     dword ptr [esp+68h]
    fstp     dword ptr [esp+10h]
    fld      dword ptr [esp+58h]
    fsub     dword ptr [esp+60h]
    fstp     dword ptr [esp+4]
    fld      dword ptr [esp+68h]
    fsub     dword ptr [esp+70h]
    fstp     dword ptr [esp+8]
    fld      dword ptr [esp+00000080h]
    fadd     dword ptr [esp+78h]
    fld      dword ptr [esp+00000090h]
    fadd     dword ptr [esp+00000088h]
    fstp     dword ptr [esp+0Ch]
    fld      dword ptr [esp+78h]
    fsub     dword ptr [esp+00000080h]
    fstp     dword ptr [esp]
    fld      dword ptr [esp+00000088h]
    fsub     dword ptr [esp+00000090h]
    fstp     dword ptr [esp+14h]
    fld      st(0)
    fadd     st, st(2)
    fstp     dword ptr [eax]
    fld      dword ptr [esp+0Ch]
    fadd     dword ptr [esp+10h]
    fstp     dword ptr [eax+4]
    fxch     st(1)
    fsub     st, st(1)
    fstp     dword ptr [eax+8]
    fstp     st(0)
    fld      dword ptr [esp+10h]
    fsub     dword ptr [esp+0Ch]
    fstp     dword ptr [eax+0Ch]
    fld      dword ptr [esp+4]
    fsub     dword ptr [esp+14h]
    fstp     dword ptr [eax+10h]
    fld      dword ptr [esp]
    fadd     dword ptr [esp+8]
    fstp     dword ptr [eax+14h]
    fld      dword ptr [esp+14h]
    fadd     dword ptr [esp+4]
    fstp     dword ptr [eax+18h]
    fld      dword ptr [esp+8]
    fsub     dword ptr [esp]
    fstp     dword ptr [eax+1Ch]
    add      esp, 94h
    ret     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     

; ---- cftf162 (orig 100279E0) ----
fn_100279E0:
    sub      esp, 8Ch
    mov      eax, dword ptr [esp+00000094h]
    fld      dword ptr [eax+4]
    mov      ecx, dword ptr [eax+18h]
    fld      dword ptr [eax+10h]
    mov      edx, dword ptr [eax+1Ch]
    fld      dword ptr [eax+14h]
    mov      dword ptr [esp+14h], ecx
    fld      dword ptr [eax+20h]
    mov      dword ptr [esp+10h], edx
    fld      dword ptr [eax+24h]
    mov      eax, dword ptr [esp+00000090h]
    fld      dword ptr [eax]
    fsub     dword ptr [eax+44h]
    fld      dword ptr [eax+40h]
    fadd     dword ptr [eax+4]
    fstp     dword ptr [esp+8]
    fld      dword ptr [eax+20h]
    fsub     dword ptr [eax+64h]
    fld      dword ptr [eax+24h]
    fadd     dword ptr [eax+60h]
    fstp     dword ptr [esp]
    fld      st(0)
    fsub     dword ptr [esp]
    fmul     st, st(7)
    fstp     dword ptr [esp+4]
    fld      dword ptr [esp]
    fadd     st, st(1)
    fmul     st, st(7)
    fstp     dword ptr [esp]
    fstp     st(0)
    fld      dword ptr [esp+4]
    fadd     st, st(1)
    fstp     dword ptr [esp+00000084h]
    fld      dword ptr [esp]
    fadd     dword ptr [esp+8]
    fstp     dword ptr [esp+24h]
    fsub     dword ptr [esp+4]
    fstp     dword ptr [esp+64h]
    fld      dword ptr [esp+8]
    fsub     dword ptr [esp]
    fstp     dword ptr [esp+44h]
    fld      dword ptr [eax+44h]
    fadd     dword ptr [eax]
    fld      dword ptr [eax+4]
    fsub     dword ptr [eax+40h]
    fstp     dword ptr [esp+8]
    fld      dword ptr [eax+64h]
    fadd     dword ptr [eax+20h]
    fld      dword ptr [eax+24h]
    fsub     dword ptr [eax+60h]
    fstp     dword ptr [esp]
    fld      st(0)
    fsub     dword ptr [esp]
    fmul     st, st(7)
    fstp     dword ptr [esp+4]
    fld      dword ptr [esp]
    fadd     st, st(1)
    fmul     st, st(7)
    fstp     dword ptr [esp]
    fstp     st(0)
    fld      st(0)
    fsub     dword ptr [esp]
    fstp     dword ptr [esp+28h]
    fld      dword ptr [esp+4]
    fadd     dword ptr [esp+8]
    fstp     dword ptr [esp+38h]
    fld      dword ptr [esp]
    fadd     st, st(1)
    fstp     dword ptr [esp+60h]
    fstp     st(0)
    fld      dword ptr [esp+8]
    fsub     dword ptr [esp+4]
    fstp     dword ptr [esp+68h]
    fld      dword ptr [eax+8]
    fsub     dword ptr [eax+4Ch]
    fld      dword ptr [eax+0Ch]
    fadd     dword ptr [eax+48h]
    fstp     dword ptr [esp]
    fld      st(0)
    fmul     st, st(5)
    fld      dword ptr [esp]
    fmul     st, st(5)
    fsubp    st(1), st
    fstp     dword ptr [esp+0Ch]
    fmul     st, st(3)
    fld      dword ptr [esp]
    fmul     st, st(5)
    faddp    st(1), st
    fstp     dword ptr [esp+8]
    fld      dword ptr [eax+28h]
    fsub     dword ptr [eax+6Ch]
    fld      dword ptr [eax+2Ch]
    fadd     dword ptr [eax+68h]
    fstp     dword ptr [esp]
    fld      st(0)
    fmul     dword ptr [esp+10h]
    fld      dword ptr [esp]
    fmul     dword ptr [esp+14h]
    fsubp    st(1), st
    fstp     dword ptr [esp+4]
    fld      dword ptr [esp]
    fmul     dword ptr [esp+10h]
    fxch     st(1)
    fmul     dword ptr [esp+14h]
    faddp    st(1), st
    fstp     dword ptr [esp]
    fld      dword ptr [esp+4]
    fadd     dword ptr [esp+0Ch]
    fstp     dword ptr [esp+2Ch]
    fld      dword ptr [esp]
    fadd     dword ptr [esp+8]
    fstp     dword ptr [esp+34h]
    fld      dword ptr [esp+0Ch]
    fsub     dword ptr [esp+4]
    fstp     dword ptr [esp+6Ch]
    fld      dword ptr [esp+8]
    fsub     dword ptr [esp]
    fstp     dword ptr [esp+1Ch]
    fld      dword ptr [eax+4Ch]
    fadd     dword ptr [eax+8]
    fld      dword ptr [eax+0Ch]
    fsub     dword ptr [eax+48h]
    fstp     dword ptr [esp]
    fld      st(0)
    fmul     dword ptr [esp+14h]
    fld      dword ptr [esp]
    fmul     dword ptr [esp+10h]
    fsubp    st(1), st
    fstp     dword ptr [esp+0Ch]
    fmul     dword ptr [esp+10h]
    fld      dword ptr [esp]
    fmul     dword ptr [esp+14h]
    faddp    st(1), st
    fstp     dword ptr [esp+8]
    fld      dword ptr [eax+6Ch]
    fadd     dword ptr [eax+28h]
    fld      dword ptr [eax+2Ch]
    fsub     dword ptr [eax+68h]
    fst      dword ptr [esp]
    fmul     st, st(4)
    fld      st(1)
    fmul     st, st(6)
    faddp    st(1), st
    fstp     dword ptr [esp+4]
    fld      dword ptr [esp]
    fmul     st, st(5)
    fxch     st(1)
    fmul     st, st(4)
    fsubp    st(1), st
    fstp     dword ptr [esp]
    fld      dword ptr [esp+0Ch]
    fsub     dword ptr [esp+4]
    fstp     dword ptr [esp+48h]
    fld      dword ptr [esp+8]
    fsub     dword ptr [esp]
    fstp     dword ptr [esp+50h]
    fld      dword ptr [esp+4]
    fadd     dword ptr [esp+0Ch]
    fstp     dword ptr [esp+78h]
    fld      dword ptr [esp]
    fadd     dword ptr [esp+8]
    fstp     dword ptr [esp+00000088h]
    fld      dword ptr [eax+10h]
    fsub     dword ptr [eax+54h]
    fld      dword ptr [eax+14h]
    fadd     dword ptr [eax+50h]
    fstp     dword ptr [esp]
    fld      st(0)
    fmul     st, st(3)
    fld      dword ptr [esp]
    fmul     st, st(3)
    fsubp    st(1), st
    fstp     dword ptr [esp+0Ch]
    fmul     st, st(1)
    fld      dword ptr [esp]
    fmul     st, st(3)
    faddp    st(1), st
    fstp     dword ptr [esp+8]
    fld      dword ptr [eax+30h]
    fsub     dword ptr [eax+74h]
    fld      dword ptr [eax+34h]
    fadd     dword ptr [eax+70h]
    fstp     dword ptr [esp]
    fld      st(0)
    fmul     st, st(2)
    fld      dword ptr [esp]
    fmul     st, st(4)
    fsubp    st(1), st
    fstp     dword ptr [esp+4]
    fld      dword ptr [esp]
    fmul     st, st(2)
    fxch     st(1)
    fmul     st, st(3)
    faddp    st(1), st
    fstp     dword ptr [esp]
    fld      dword ptr [esp+4]
    fadd     dword ptr [esp+0Ch]
    fstp     dword ptr [esp+54h]
    fld      dword ptr [esp]
    fadd     dword ptr [esp+8]
    fstp     dword ptr [esp+7Ch]
    fld      dword ptr [esp+0Ch]
    fsub     dword ptr [esp+4]
    fstp     dword ptr [esp+18h]
    fld      dword ptr [esp+8]
    fsub     dword ptr [esp]
    fstp     dword ptr [esp+3Ch]
    fld      dword ptr [eax+54h]
    fadd     dword ptr [eax+10h]
    fld      dword ptr [eax+14h]
    fsub     dword ptr [eax+50h]
    fstp     dword ptr [esp]
    fld      st(0)
    fmul     st, st(2)
    fld      dword ptr [esp]
    fmul     st, st(4)
    fsubp    st(1), st
    fstp     dword ptr [esp+0Ch]
    fld      dword ptr [esp]
    fmul     st, st(2)
    fxch     st(1)
    fmul     st, st(3)
    faddp    st(1), st
    fstp     dword ptr [esp+8]
    fld      dword ptr [eax+74h]
    fadd     dword ptr [eax+30h]
    fld      dword ptr [eax+34h]
    fsub     dword ptr [eax+70h]
    fstp     dword ptr [esp]
    fld      st(0)
    fmul     st, st(3)
    fld      dword ptr [esp]
    fmul     st, st(3)
    fsubp    st(1), st
    fstp     dword ptr [esp+4]
    fmul     st, st(1)
    fld      dword ptr [esp]
    fmul     st, st(3)
    faddp    st(1), st
    fstp     dword ptr [esp]
    fstp     st(0)
    fstp     st(0)
    fld      dword ptr [esp+0Ch]
    fsub     dword ptr [esp+4]
    fstp     dword ptr [esp+30h]
    fld      dword ptr [esp+8]
    fsub     dword ptr [esp]
    fstp     dword ptr [esp+40h]
    fld      dword ptr [esp+4]
    fadd     dword ptr [esp+0Ch]
    fstp     dword ptr [esp+70h]
    fld      dword ptr [esp]
    fadd     dword ptr [esp+8]
    fstp     dword ptr [esp+58h]
    fld      dword ptr [eax+18h]
    fsub     dword ptr [eax+5Ch]
    fld      dword ptr [eax+1Ch]
    fadd     dword ptr [eax+58h]
    fld      st(1)
    fmul     dword ptr [esp+14h]
    fld      st(1)
    fmul     dword ptr [esp+10h]
    fsubp    st(1), st
    fstp     dword ptr [esp+0Ch]
    fxch     st(1)
    fmul     dword ptr [esp+10h]
    fxch     st(1)
    fmul     dword ptr [esp+14h]
    faddp    st(1), st
    fld      dword ptr [eax+38h]
    fsub     dword ptr [eax+7Ch]
    fld      dword ptr [eax+78h]
    fadd     dword ptr [eax+3Ch]
    fld      st(1)
    fmul     st, st(4)
    fld      st(1)
    fmul     st, st(6)
    fsubp    st(1), st
    fstp     dword ptr [esp+4]
    fmul     st, st(3)
    fxch     st(1)
    fmul     st, st(4)
    faddp    st(1), st
    fstp     dword ptr [esp]
    fld      dword ptr [esp+4]
    fadd     dword ptr [esp+0Ch]
    fstp     dword ptr [esp+5Ch]
    fld      dword ptr [esp]
    fadd     st, st(1)
    fstp     dword ptr [esp+74h]
    fld      dword ptr [esp+0Ch]
    fsub     dword ptr [esp+4]
    fstp     dword ptr [esp+20h]
    fsub     dword ptr [esp]
    fstp     dword ptr [esp+4Ch]
    fld      dword ptr [eax+5Ch]
    fadd     dword ptr [eax+18h]
    fld      dword ptr [eax+1Ch]
    fsub     dword ptr [eax+58h]
    fld      st(1)
    fmul     st, st(3)
    fld      st(1)
    fmul     st, st(5)
    faddp    st(1), st
    fstp     dword ptr [esp+0Ch]
    fmul     st, st(2)
    fxch     st(1)
    fmul     st, st(3)
    fsubp    st(1), st
    fstp     st(2)
    fstp     st(0)
    fld      dword ptr [eax+7Ch]
    fadd     dword ptr [eax+38h]
    fld      dword ptr [eax+3Ch]
    fsub     dword ptr [eax+78h]
    fld      st(1)
    fmul     dword ptr [esp+10h]
    fld      st(1)
    fmul     dword ptr [esp+14h]
    fsubp    st(1), st
    fstp     dword ptr [esp+4]
    fmul     dword ptr [esp+10h]
    fxch     st(1)
    fmul     dword ptr [esp+14h]
    faddp    st(1), st
    fld      dword ptr [esp+4]
    fadd     dword ptr [esp+0Ch]
    fstp     dword ptr [esp+14h]
    fld      st(0)
    fadd     st, st(2)
    fstp     dword ptr [esp+10h]
    fld      dword ptr [esp+0Ch]
    fsub     dword ptr [esp+4]
    fstp     dword ptr [esp+00000080h]
    fxch     st(1)
    fsub     st, st(1)
    fxch     st(1)
    fstp     st(0)
    fld      dword ptr [esp+54h]
    fadd     dword ptr [esp+00000084h]
    fld      dword ptr [esp+7Ch]
    fadd     dword ptr [esp+24h]
    fstp     dword ptr [esp+8]
    fld      dword ptr [esp+5Ch]
    fadd     dword ptr [esp+2Ch]
    fld      dword ptr [esp+74h]
    fadd     dword ptr [esp+34h]
    fstp     dword ptr [esp]
    fld      st(0)
    fadd     st, st(2)
    fstp     dword ptr [eax]
    fld      dword ptr [esp]
    fadd     dword ptr [esp+8]
    fstp     dword ptr [eax+4]
    fxch     st(1)
    fsub     st, st(1)
    fstp     dword ptr [eax+8]
    fstp     st(0)
    fld      dword ptr [esp+8]
    fsub     dword ptr [esp]
    fstp     dword ptr [eax+0Ch]
    fld      dword ptr [esp+00000084h]
    fsub     dword ptr [esp+54h]
    fld      dword ptr [esp+24h]
    fsub     dword ptr [esp+7Ch]
    fstp     dword ptr [esp+8]
    fld      dword ptr [esp+2Ch]
    fsub     dword ptr [esp+5Ch]
    fstp     dword ptr [esp+4]
    fld      dword ptr [esp+34h]
    fsub     dword ptr [esp+74h]
    fld      st(1)
    fsub     st, st(1)
    fstp     dword ptr [eax+10h]
    fld      dword ptr [esp+4]
    fadd     dword ptr [esp+8]
    fstp     dword ptr [eax+14h]
    fadd     st, st(1)
    fstp     dword ptr [eax+18h]
    fstp     st(0)
    fld      dword ptr [esp+8]
    fsub     dword ptr [esp+4]
    fstp     dword ptr [eax+1Ch]
    fld      dword ptr [esp+64h]
    fsub     dword ptr [esp+3Ch]
    fld      dword ptr [esp+18h]
    fadd     dword ptr [esp+44h]
    fstp     dword ptr [esp+8]
    fld      dword ptr [esp+6Ch]
    fsub     dword ptr [esp+4Ch]
    fld      dword ptr [esp+20h]
    fadd     dword ptr [esp+1Ch]
    fld      st(1)
    fsub     st, st(1)
    fmul     st, st(5)
    fstp     dword ptr [esp+4]
    fadd     st, st(1)
    fmul     st, st(4)
    fstp     dword ptr [esp]
    fstp     st(0)
    fld      dword ptr [esp+4]
    fadd     st, st(1)
    fstp     dword ptr [eax+20h]
    fld      dword ptr [esp]
    fadd     dword ptr [esp+8]
    fstp     dword ptr [eax+24h]
    fsub     dword ptr [esp+4]
    fstp     dword ptr [eax+28h]
    fld      dword ptr [esp+8]
    fsub     dword ptr [esp]
    fstp     dword ptr [eax+2Ch]
    fld      dword ptr [esp+3Ch]
    fadd     dword ptr [esp+64h]
    fld      dword ptr [esp+44h]
    fsub     dword ptr [esp+18h]
    fstp     dword ptr [esp+8]
    fld      dword ptr [esp+4Ch]
    fadd     dword ptr [esp+6Ch]
    fld      dword ptr [esp+1Ch]
    fsub     dword ptr [esp+20h]
    fld      st(1)
    fsub     st, st(1)
    fmul     st, st(5)
    fstp     dword ptr [esp+4]
    faddp    st(1), st
    fmul     st, st(3)
    fld      st(1)
    fsub     st, st(1)
    fstp     dword ptr [eax+30h]
    fld      dword ptr [esp+4]
    fadd     dword ptr [esp+8]
    fstp     dword ptr [eax+34h]
    fadd     st, st(1)
    fstp     dword ptr [eax+38h]
    fstp     st(0)
    fld      dword ptr [esp+8]
    fsub     dword ptr [esp+4]
    fstp     dword ptr [eax+3Ch]
    fld      dword ptr [esp+30h]
    fadd     dword ptr [esp+28h]
    fld      dword ptr [esp+40h]
    fadd     dword ptr [esp+38h]
    fstp     dword ptr [esp+8]
    fld      dword ptr [esp+48h]
    fsub     dword ptr [esp+14h]
    fld      dword ptr [esp+50h]
    fsub     dword ptr [esp+10h]
    fstp     dword ptr [esp]
    fld      st(0)
    fadd     st, st(2)
    fstp     dword ptr [eax+40h]
    fld      dword ptr [esp]
    fadd     dword ptr [esp+8]
    fstp     dword ptr [eax+44h]
    fxch     st(1)
    fsub     st, st(1)
    fstp     dword ptr [eax+48h]
    fstp     st(0)
    fld      dword ptr [esp+8]
    fsub     dword ptr [esp]
    fstp     dword ptr [eax+4Ch]
    fld      dword ptr [esp+28h]
    fsub     dword ptr [esp+30h]
    fld      dword ptr [esp+38h]
    fsub     dword ptr [esp+40h]
    fstp     dword ptr [esp+8]
    fld      dword ptr [esp+14h]
    fadd     dword ptr [esp+48h]
    fstp     dword ptr [esp+4]
    fld      dword ptr [esp+10h]
    fadd     dword ptr [esp+50h]
    fld      st(1)
    fsub     st, st(1)
    fstp     dword ptr [eax+50h]
    fld      dword ptr [esp+4]
    fadd     dword ptr [esp+8]
    fstp     dword ptr [eax+54h]
    fadd     st, st(1)
    fstp     dword ptr [eax+58h]
    fstp     st(0)
    fld      dword ptr [esp+8]
    fsub     dword ptr [esp+4]
    fstp     dword ptr [eax+5Ch]
    fld      dword ptr [esp+60h]
    fsub     dword ptr [esp+58h]
    fld      dword ptr [esp+70h]
    fadd     dword ptr [esp+68h]
    fstp     dword ptr [esp+8]
    fld      st(1)
    fadd     dword ptr [esp+78h]
    fld      dword ptr [esp+00000088h]
    fsub     dword ptr [esp+00000080h]
    fld      st(1)
    fsub     st, st(1)
    fmul     st, st(5)
    fstp     dword ptr [esp+4]
    fadd     st, st(1)
    fmul     st, st(4)
    fstp     dword ptr [esp]
    fstp     st(0)
    fld      dword ptr [esp+4]
    fadd     st, st(1)
    fstp     dword ptr [eax+60h]
    fld      dword ptr [esp]
    fadd     dword ptr [esp+8]
    fstp     dword ptr [eax+64h]
    fsub     dword ptr [esp+4]
    fstp     dword ptr [eax+68h]
    fld      dword ptr [esp+8]
    fsub     dword ptr [esp]
    fstp     dword ptr [eax+6Ch]
    fld      dword ptr [esp+58h]
    fadd     dword ptr [esp+60h]
    fstp     dword ptr [esp+0Ch]
    fld      dword ptr [esp+68h]
    fsub     dword ptr [esp+70h]
    fstp     dword ptr [esp+8]
    fsubr    dword ptr [esp+78h]
    fld      dword ptr [esp+00000080h]
    fadd     dword ptr [esp+00000088h]
    fld      st(1)
    fsub     st, st(1)
    fmul     st, st(3)
    fstp     dword ptr [esp+4]
    fadd     st, st(1)
    fmulp    st(2), st
    fstp     st(0)
    fld      dword ptr [esp+0Ch]
    fsub     st, st(1)
    fstp     dword ptr [eax+70h]
    fld      dword ptr [esp+4]
    fadd     dword ptr [esp+8]
    fstp     dword ptr [eax+74h]
    fadd     dword ptr [esp+0Ch]
    fstp     dword ptr [eax+78h]
    fld      dword ptr [esp+8]
    fsub     dword ptr [esp+4]
    fstp     dword ptr [eax+7Ch]
    add      esp, 8Ch
    ret     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     

; ---- cftf081 (orig 100280E0) ----
fn_100280E0:
    sub      esp, 40h
    mov      eax, dword ptr [esp+48h]
    fld      dword ptr [eax+4]
    mov      eax, dword ptr [esp+44h]
    fld      dword ptr [eax+20h]
    fadd     dword ptr [eax]
    fld      dword ptr [eax+4]
    fadd     dword ptr [eax+24h]
    fstp     dword ptr [esp+44h]
    fld      dword ptr [eax]
    fsub     dword ptr [eax+20h]
    fstp     dword ptr [esp+4]
    fld      dword ptr [eax+4]
    fsub     dword ptr [eax+24h]
    fstp     dword ptr [esp+8]
    fld      dword ptr [eax+10h]
    fadd     dword ptr [eax+30h]
    fld      dword ptr [eax+14h]
    fadd     dword ptr [eax+34h]
    fstp     dword ptr [esp+48h]
    fld      dword ptr [eax+10h]
    fsub     dword ptr [eax+30h]
    fstp     dword ptr [esp+0Ch]
    fld      dword ptr [eax+14h]
    fsub     dword ptr [eax+34h]
    fstp     dword ptr [esp]
    fld      st(0)
    fadd     st, st(2)
    fstp     dword ptr [esp+20h]
    fld      dword ptr [esp+48h]
    fadd     dword ptr [esp+44h]
    fstp     dword ptr [esp+28h]
    fxch     st(1)
    fsub     st, st(1)
    fstp     dword ptr [esp+34h]
    fstp     st(0)
    fld      dword ptr [esp+44h]
    fsub     dword ptr [esp+48h]
    fstp     dword ptr [esp+38h]
    fld      dword ptr [esp+4]
    fsub     dword ptr [esp]
    fstp     dword ptr [esp+10h]
    fld      dword ptr [esp+0Ch]
    fadd     dword ptr [esp+8]
    fstp     dword ptr [esp+14h]
    fld      dword ptr [esp]
    fadd     dword ptr [esp+4]
    fstp     dword ptr [esp+18h]
    fld      dword ptr [esp+8]
    fsub     dword ptr [esp+0Ch]
    fstp     dword ptr [esp+1Ch]
    fld      dword ptr [eax+8]
    fadd     dword ptr [eax+28h]
    fld      dword ptr [eax+0Ch]
    fadd     dword ptr [eax+2Ch]
    fstp     dword ptr [esp+44h]
    fld      dword ptr [eax+8]
    fsub     dword ptr [eax+28h]
    fstp     dword ptr [esp+4]
    fld      dword ptr [eax+0Ch]
    fsub     dword ptr [eax+2Ch]
    fstp     dword ptr [esp+8]
    fld      dword ptr [eax+18h]
    fadd     dword ptr [eax+38h]
    fld      dword ptr [eax+1Ch]
    fadd     dword ptr [eax+3Ch]
    fstp     dword ptr [esp+48h]
    fld      dword ptr [eax+18h]
    fsub     dword ptr [eax+38h]
    fstp     dword ptr [esp+0Ch]
    fld      dword ptr [eax+1Ch]
    fsub     dword ptr [eax+3Ch]
    fstp     dword ptr [esp]
    fld      st(0)
    fadd     st, st(2)
    fstp     dword ptr [esp+24h]
    fld      dword ptr [esp+48h]
    fadd     dword ptr [esp+44h]
    fstp     dword ptr [esp+2Ch]
    fxch     st(1)
    fsub     st, st(1)
    fstp     dword ptr [esp+3Ch]
    fstp     st(0)
    fld      dword ptr [esp+44h]
    fsub     dword ptr [esp+48h]
    fstp     dword ptr [esp+30h]
    fld      dword ptr [esp+4]
    fsub     dword ptr [esp]
    fld      dword ptr [esp+0Ch]
    fadd     dword ptr [esp+8]
    fld      dword ptr [esp]
    fadd     dword ptr [esp+4]
    fstp     dword ptr [esp+44h]
    fld      dword ptr [esp+8]
    fsub     dword ptr [esp+0Ch]
    fstp     dword ptr [esp+48h]
    fld      st(1)
    fsub     st, st(1)
    fmul     st, st(3)
    fstp     dword ptr [esp+0Ch]
    fadd     st, st(1)
    fmul     st, st(2)
    fstp     dword ptr [esp+8]
    fstp     st(0)
    fld      dword ptr [esp+44h]
    fsub     dword ptr [esp+48h]
    fmul     st, st(1)
    fstp     dword ptr [esp+4]
    fld      dword ptr [esp+48h]
    fadd     dword ptr [esp+44h]
    fmulp    st(1), st
    fld      dword ptr [esp+0Ch]
    fadd     dword ptr [esp+10h]
    fstp     dword ptr [eax+20h]
    fld      dword ptr [esp+8]
    fadd     dword ptr [esp+14h]
    fstp     dword ptr [eax+24h]
    fld      dword ptr [esp+10h]
    fsub     dword ptr [esp+0Ch]
    fstp     dword ptr [eax+28h]
    fld      dword ptr [esp+14h]
    fsub     dword ptr [esp+8]
    fstp     dword ptr [eax+2Ch]
    fld      dword ptr [esp+18h]
    fsub     st, st(1)
    fstp     dword ptr [eax+30h]
    fld      dword ptr [esp+4]
    fadd     dword ptr [esp+1Ch]
    fstp     dword ptr [eax+34h]
    fadd     dword ptr [esp+18h]
    fstp     dword ptr [eax+38h]
    fld      dword ptr [esp+1Ch]
    fsub     dword ptr [esp+4]
    fstp     dword ptr [eax+3Ch]
    fld      dword ptr [esp+24h]
    fadd     dword ptr [esp+20h]
    fstp     dword ptr [eax]
    fld      dword ptr [esp+2Ch]
    fadd     dword ptr [esp+28h]
    fstp     dword ptr [eax+4]
    fld      dword ptr [esp+20h]
    fsub     dword ptr [esp+24h]
    fstp     dword ptr [eax+8]
    fld      dword ptr [esp+28h]
    fsub     dword ptr [esp+2Ch]
    fstp     dword ptr [eax+0Ch]
    fld      dword ptr [esp+34h]
    fsub     dword ptr [esp+30h]
    fstp     dword ptr [eax+10h]
    fld      dword ptr [esp+3Ch]
    fadd     dword ptr [esp+38h]
    fstp     dword ptr [eax+14h]
    fld      dword ptr [esp+30h]
    fadd     dword ptr [esp+34h]
    fstp     dword ptr [eax+18h]
    fld      dword ptr [esp+38h]
    fsub     dword ptr [esp+3Ch]
    fstp     dword ptr [eax+1Ch]
    add      esp, 40h
    ret     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     

; ---- cftf082 (orig 10028310) ----
fn_10028310:
    sub      esp, 34h
    mov      eax, dword ptr [esp+3Ch]
    fld      dword ptr [eax+4]
    mov      ecx, dword ptr [eax+10h]
    mov      edx, dword ptr [eax+14h]
    mov      eax, dword ptr [esp+38h]
    fld      dword ptr [eax]
    mov      dword ptr [esp], ecx
    fsub     dword ptr [eax+24h]
    mov      dword ptr [esp+3Ch], edx
    fstp     dword ptr [esp+4]
    fld      dword ptr [eax+20h]
    fadd     dword ptr [eax+4]
    fstp     dword ptr [esp+0Ch]
    fld      dword ptr [eax+24h]
    fadd     dword ptr [eax]
    fstp     dword ptr [esp+1Ch]
    fld      dword ptr [eax+4]
    fsub     dword ptr [eax+20h]
    fstp     dword ptr [esp+20h]
    fld      dword ptr [eax+10h]
    fsub     dword ptr [eax+34h]
    fld      dword ptr [eax+30h]
    fadd     dword ptr [eax+14h]
    fld      st(1)
    fsub     st, st(1)
    fmul     st, st(3)
    fstp     dword ptr [esp+8]
    fadd     st, st(1)
    fmul     st, st(2)
    fstp     dword ptr [esp+10h]
    fstp     st(0)
    fld      dword ptr [eax+34h]
    fadd     dword ptr [eax+10h]
    fld      dword ptr [eax+14h]
    fsub     dword ptr [eax+30h]
    fld      st(1)
    fsub     st, st(1)
    fmul     st, st(3)
    fstp     dword ptr [esp+24h]
    fadd     st, st(1)
    fmulp    st(2), st
    fstp     st(0)
    fld      dword ptr [eax+8]
    fsub     dword ptr [eax+2Ch]
    fld      dword ptr [eax+0Ch]
    fadd     dword ptr [eax+28h]
    fld      st(1)
    fmul     dword ptr [esp]
    fld      st(1)
    fmul     dword ptr [esp+3Ch]
    fsubp    st(1), st
    fstp     dword ptr [esp+14h]
    fxch     st(1)
    fmul     dword ptr [esp+3Ch]
    fxch     st(1)
    fmul     dword ptr [esp]
    faddp    st(1), st
    fld      dword ptr [eax+2Ch]
    fadd     dword ptr [eax+8]
    fld      dword ptr [eax+0Ch]
    fsub     dword ptr [eax+28h]
    fld      st(1)
    fmul     dword ptr [esp+3Ch]
    fld      st(1)
    fmul     dword ptr [esp]
    fsubp    st(1), st
    fstp     dword ptr [esp+2Ch]
    fmul     dword ptr [esp+3Ch]
    fxch     st(1)
    fmul     dword ptr [esp]
    faddp    st(1), st
    fstp     dword ptr [esp+30h]
    fld      dword ptr [eax+18h]
    fsub     dword ptr [eax+3Ch]
    fld      dword ptr [eax+1Ch]
    fadd     dword ptr [eax+38h]
    fld      st(1)
    fmul     dword ptr [esp+3Ch]
    fld      st(1)
    fmul     dword ptr [esp]
    fsubp    st(1), st
    fstp     dword ptr [esp+18h]
    fmul     dword ptr [esp+3Ch]
    fxch     st(1)
    fmul     dword ptr [esp]
    faddp    st(1), st
    fld      dword ptr [eax+3Ch]
    fadd     dword ptr [eax+18h]
    fld      dword ptr [eax+1Ch]
    fsub     dword ptr [eax+38h]
    fld      st(1)
    fmul     dword ptr [esp]
    fld      st(1)
    fmul     dword ptr [esp+3Ch]
    fsubp    st(1), st
    fstp     dword ptr [esp+28h]
    fxch     st(1)
    fmul     dword ptr [esp+3Ch]
    fxch     st(1)
    fmul     dword ptr [esp]
    faddp    st(1), st
    fstp     dword ptr [esp]
    fld      dword ptr [esp+8]
    fadd     dword ptr [esp+4]
    fld      dword ptr [esp+10h]
    fadd     dword ptr [esp+0Ch]
    fstp     dword ptr [esp+3Ch]
    fld      dword ptr [esp+18h]
    fadd     dword ptr [esp+14h]
    fld      st(2)
    fadd     st, st(4)
    fstp     dword ptr [esp+38h]
    fld      st(0)
    fadd     st, st(2)
    fstp     dword ptr [eax]
    fld      dword ptr [esp+38h]
    fadd     dword ptr [esp+3Ch]
    fstp     dword ptr [eax+4]
    fxch     st(1)
    fsub     st, st(1)
    fstp     dword ptr [eax+8]
    fstp     st(0)
    fld      dword ptr [esp+3Ch]
    fsub     dword ptr [esp+38h]
    fstp     dword ptr [eax+0Ch]
    fld      dword ptr [esp+4]
    fsub     dword ptr [esp+8]
    fstp     dword ptr [esp+8]
    fld      dword ptr [esp+0Ch]
    fsub     dword ptr [esp+10h]
    fstp     dword ptr [esp+3Ch]
    fld      dword ptr [esp+14h]
    fsub     dword ptr [esp+18h]
    fstp     dword ptr [esp+38h]
    fxch     st(1)
    fsub     st, st(1)
    fxch     st(1)
    fstp     st(0)
    fld      dword ptr [esp+8]
    fsub     st, st(1)
    fstp     dword ptr [eax+10h]
    fld      dword ptr [esp+38h]
    fadd     dword ptr [esp+3Ch]
    fstp     dword ptr [eax+14h]
    fadd     dword ptr [esp+8]
    fstp     dword ptr [eax+18h]
    fld      dword ptr [esp+3Ch]
    fsub     dword ptr [esp+38h]
    fstp     dword ptr [eax+1Ch]
    fld      dword ptr [esp+1Ch]
    fsub     st, st(1)
    fld      dword ptr [esp+24h]
    fadd     dword ptr [esp+20h]
    fstp     dword ptr [esp+3Ch]
    fld      dword ptr [esp+2Ch]
    fsub     dword ptr [esp+28h]
    fld      dword ptr [esp+30h]
    fsub     dword ptr [esp]
    fstp     dword ptr [esp+38h]
    fld      st(0)
    fadd     st, st(2)
    fstp     dword ptr [eax+20h]
    fld      dword ptr [esp+38h]
    fadd     dword ptr [esp+3Ch]
    fstp     dword ptr [eax+24h]
    fxch     st(1)
    fsub     st, st(1)
    fstp     dword ptr [eax+28h]
    fstp     st(0)
    fld      dword ptr [esp+3Ch]
    fsub     dword ptr [esp+38h]
    fstp     dword ptr [eax+2Ch]
    fadd     dword ptr [esp+1Ch]
    fld      dword ptr [esp+20h]
    fsub     dword ptr [esp+24h]
    fstp     dword ptr [esp+3Ch]
    fld      dword ptr [esp+28h]
    fadd     dword ptr [esp+2Ch]
    fstp     dword ptr [esp+38h]
    fld      dword ptr [esp]
    fadd     dword ptr [esp+30h]
    fld      st(1)
    fsub     st, st(1)
    fstp     dword ptr [eax+30h]
    fld      dword ptr [esp+38h]
    fadd     dword ptr [esp+3Ch]
    fstp     dword ptr [eax+34h]
    fadd     st, st(1)
    fstp     dword ptr [eax+38h]
    fstp     st(0)
    fld      dword ptr [esp+3Ch]
    fsub     dword ptr [esp+38h]
    fstp     dword ptr [eax+3Ch]
    add      esp, 34h
    ret     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     

; ---- cftf040b (orig 10028580) ----
fn_10028580:
    sub      esp, 14h
    mov      eax, dword ptr [esp+18h]
    fld      dword ptr [eax]
    fadd     dword ptr [eax+10h]
    fld      dword ptr [eax+4]
    fadd     dword ptr [eax+14h]
    fstp     dword ptr [esp+18h]
    fld      dword ptr [eax]
    fsub     dword ptr [eax+10h]
    fstp     dword ptr [esp+8]
    fld      dword ptr [eax+4]
    fsub     dword ptr [eax+14h]
    fstp     dword ptr [esp+0Ch]
    fld      dword ptr [eax+18h]
    fadd     dword ptr [eax+8]
    fld      dword ptr [eax+0Ch]
    fadd     dword ptr [eax+1Ch]
    fstp     dword ptr [esp]
    fld      dword ptr [eax+8]
    fsub     dword ptr [eax+18h]
    fstp     dword ptr [esp+10h]
    fld      dword ptr [eax+0Ch]
    fsub     dword ptr [eax+1Ch]
    fstp     dword ptr [esp+4]
    fld      st(0)
    fadd     st, st(2)
    fstp     dword ptr [eax]
    fld      dword ptr [esp]
    fadd     dword ptr [esp+18h]
    fstp     dword ptr [eax+4]
    fxch     st(1)
    fsub     st, st(1)
    fstp     dword ptr [eax+10h]
    fstp     st(0)
    fld      dword ptr [esp+18h]
    fsub     dword ptr [esp]
    fstp     dword ptr [eax+14h]
    fld      dword ptr [esp+8]
    fsub     dword ptr [esp+4]
    fstp     dword ptr [eax+8]
    fld      dword ptr [esp+10h]
    fadd     dword ptr [esp+0Ch]
    fstp     dword ptr [eax+0Ch]
    fld      dword ptr [esp+4]
    fadd     dword ptr [esp+8]
    fstp     dword ptr [eax+18h]
    fld      dword ptr [esp+0Ch]
    fsub     dword ptr [esp+10h]
    fstp     dword ptr [eax+1Ch]
    add      esp, 14h
    ret     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     

; ---- cftx020b (orig 10028630) ----
fn_10028630:
    sub      esp, 14h
    mov      eax, dword ptr [esp+18h]
    fld      dword ptr [eax]
    fadd     dword ptr [eax+10h]
    fld      dword ptr [eax+4]
    fadd     dword ptr [eax+14h]
    fstp     dword ptr [esp+18h]
    fld      dword ptr [eax]
    fsub     dword ptr [eax+10h]
    fstp     dword ptr [esp+4]
    fld      dword ptr [eax+4]
    fsub     dword ptr [eax+14h]
    fstp     dword ptr [esp+10h]
    fld      dword ptr [eax+18h]
    fadd     dword ptr [eax+8]
    fld      dword ptr [eax+0Ch]
    fadd     dword ptr [eax+1Ch]
    fstp     dword ptr [esp]
    fld      dword ptr [eax+8]
    fsub     dword ptr [eax+18h]
    fstp     dword ptr [esp+0Ch]
    fld      dword ptr [eax+0Ch]
    fsub     dword ptr [eax+1Ch]
    fstp     dword ptr [esp+8]
    fld      st(0)
    fadd     st, st(2)
    fstp     dword ptr [eax]
    fld      dword ptr [esp]
    fadd     dword ptr [esp+18h]
    fstp     dword ptr [eax+4]
    fxch     st(1)
    fsub     st, st(1)
    fstp     dword ptr [eax+10h]
    fstp     st(0)
    fld      dword ptr [esp+18h]
    fsub     dword ptr [esp]
    fstp     dword ptr [eax+14h]
    fld      dword ptr [esp+8]
    fadd     dword ptr [esp+4]
    fstp     dword ptr [eax+8]
    fld      dword ptr [esp+10h]
    fsub     dword ptr [esp+0Ch]
    fstp     dword ptr [eax+0Ch]
    fld      dword ptr [esp+4]
    fsub     dword ptr [esp+8]
    fstp     dword ptr [eax+18h]
    fld      dword ptr [esp+0Ch]
    fadd     dword ptr [esp+10h]
    fstp     dword ptr [eax+1Ch]
    add      esp, 14h
    ret     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     
    nop     

; ---- bitrv216b (orig 100286E0) ----
fn_100286E0:
    mov      eax, dword ptr [esp+4]
    fld      dword ptr [eax]
    fsub     dword ptr [eax+8]
    fld      dword ptr [eax+4]
    fsub     dword ptr [eax+0Ch]
    fstp     dword ptr [esp+4]
    fld      dword ptr [eax]
    mov      ecx, dword ptr [esp+4]
    fadd     dword ptr [eax+8]
    fstp     dword ptr [eax]
    fld      dword ptr [eax+0Ch]
    mov      dword ptr [eax+0Ch], ecx
    fadd     dword ptr [eax+4]
    fstp     dword ptr [eax+4]
    fstp     dword ptr [eax+8]
    ret     
    nop     
    nop     

END
