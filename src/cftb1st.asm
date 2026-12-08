; ============================================================================
; cftb1st.asm - transcription of orig cftb1st at 0x10025970
;
;     void cftb1st_masm(int n, float* a, float* w)      ; 3 args, cdecl
;
; Called by cftbsub (0x10024640) as cftb1st(n, a, w + nw - n/4); the caller has
; already applied the offset, so `w` here is the final pointer.
;
; Bytes are identical to the DLL except the relocation of the 1.0 constant.
; flt_one is the literal at orig 0x10037D30 (bytes 00 00 80 3F). Note IDA
; reports that dword as 65746165h because it aliases an import-name string;
; the DLL bytes are authoritative - the IDA value produced 1e22 garbage.
; ============================================================================
.586
.model flat, c

.data
flt_one DWORD 3F800000h
.code
PUBLIC cftb1st_masm
cftb1st_masm:
L_10025970:
    sub     esp, 6Ch
L_10025973:
    mov     eax, [esp+74h]
L_10025977:
    mov     ecx, [esp+70h]
L_1002597B:
    sar     ecx, 3
L_1002597E:
    push    ebx
L_1002597F:
    lea     ebx, [ecx+ecx]
L_10025982:
    lea     edx, [ebx+ebx]
L_10025985:
    fld     dword ptr [eax+edx*4]
L_10025988:
    push    esi
L_10025989:
    fadd    dword ptr [eax]
L_1002598B:
    lea     esi, [edx+ebx]
L_1002598E:
    fld     dword ptr [eax+4]
L_10025991:
    push    edi
L_10025992:
    fchs
L_10025994:
    mov dword ptr [esp+74h], ecx
L_10025998:
    fsub    dword ptr [eax+edx*4+4]
L_1002599C:
    mov dword ptr [esp+2Ch], 0
L_100259A4:
    mov dword ptr [esp+30h], 3F800000h
L_100259AC:
    mov dword ptr [esp+34h], 0
L_100259B4:
    fstp dword ptr [esp+80h]
L_100259BB:
    fld     dword ptr [eax]
L_100259BD:
    fsub    dword ptr [eax+edx*4]
L_100259C0:
    fstp dword ptr [esp+0Ch]
L_100259C4:
    fld     dword ptr [eax+edx*4+4]
L_100259C8:
    fsub    dword ptr [eax+4]
L_100259CB:
    fstp dword ptr [esp+14h]
L_100259CF:
    fld     dword ptr [eax+ebx*4]
L_100259D2:
    fadd    dword ptr [eax+esi*4]
L_100259D5:
    fld     dword ptr [eax+ebx*4+4]
L_100259D9:
    fadd    dword ptr [eax+esi*4+4]
L_100259DD:
    fstp dword ptr [esp+7Ch]
L_100259E1:
    fld     dword ptr [eax+ebx*4]
L_100259E4:
    fsub    dword ptr [eax+esi*4]
L_100259E7:
    fstp dword ptr [esp+18h]
L_100259EB:
    fld     dword ptr [eax+ebx*4+4]
L_100259EF:
    fsub    dword ptr [eax+esi*4+4]
L_100259F3:
    fstp dword ptr [esp+10h]
L_100259F7:
    fld     st
L_100259F9:
    fadd    st, st(2)
L_100259FB:
    fstp    dword ptr [eax]
L_100259FD:
    fld dword ptr [esp+80h]
L_10025A04:
    fsub dword ptr [esp+7Ch]
L_10025A08:
    fstp    dword ptr [eax+4]
L_10025A0B:
    fxch    st(1)
L_10025A0D:
    fsub    st, st(1)
L_10025A0F:
    fstp    dword ptr [eax+ebx*4]
L_10025A12:
    fstp    st(0)
L_10025A14:
    fld dword ptr [esp+7Ch]
L_10025A18:
    fadd dword ptr [esp+80h]
L_10025A1F:
    fstp    dword ptr [eax+ebx*4+4]
L_10025A23:
    fld dword ptr [esp+10h]
L_10025A27:
    fadd dword ptr [esp+0Ch]
L_10025A2B:
    fstp    dword ptr [eax+edx*4]
L_10025A2E:
    fld dword ptr [esp+18h]
L_10025A32:
    fadd dword ptr [esp+14h]
L_10025A36:
    fstp    dword ptr [eax+edx*4+4]
L_10025A3A:
    fld dword ptr [esp+0Ch]
L_10025A3E:
    fsub dword ptr [esp+10h]
L_10025A42:
    fstp    dword ptr [eax+esi*4]
L_10025A45:
    fld dword ptr [esp+14h]
L_10025A49:
    fsub dword ptr [esp+18h]
L_10025A4D:
    fstp    dword ptr [eax+esi*4+4]
L_10025A51:
    mov     esi, [esp+84h]
L_10025A58:
    mov     edx, [esi+4]
L_10025A5B:
    fld dword ptr flt_one
L_10025A61:
    mov     edi, [esi+8]
L_10025A64:
    mov dword ptr [esp+28h], edx
L_10025A68:
    lea     edx, [esi+8]
L_10025A6B:
    mov     esi, [esi+0Ch]
L_10025A6E:
    mov dword ptr [esp+6Ch], esi
L_10025A72:
    lea     esi, [ecx-2]
L_10025A75:
    cmp     esi, 2
L_10025A78:
    mov dword ptr [esp+68h], edi
L_10025A7C:
    mov dword ptr [esp+7Ch], esi
L_10025A80:
    jle     L_10025F6F
L_10025A86:
    lea     ecx, [eax+ebx*4-10h]
L_10025A8A:
    mov dword ptr [esp+84h], ecx
L_10025A91:
    lea     ecx, [eax+ebx*8-10h]
L_10025A95:
    push    ebp
L_10025A96:
    mov dword ptr [esp+68h], ecx
L_10025A9A:
    lea     ecx, [ebx+ebx*2]
L_10025A9D:
    lea     ebp, [eax+ecx*4]
L_10025AA0:
    lea     ecx, [ebp+10h]
L_10025AA3:
    add     ebp, 0FFFFFFF0h
L_10025AA6:
    mov dword ptr [esp+28h], ebp
L_10025AAA:
    mov     ebp, [esp+80h]
L_10025AB1:
    mov dword ptr [esp+5Ch], edx
L_10025AB5:
    lea     esi, [eax+ebx*4+10h]
L_10025AB9:
    lea     edx, [eax+ebx*8+10h]
L_10025ABD:
    shl     ebx, 4
L_10025AC0:
    inc     ebp
L_10025AC1:
    shr     ebp, 2
L_10025AC4:
    lea     edi, [eax+10h]
L_10025AC7:
    lea     ebx, [ebx+eax-10h]
L_10025ACB:
    mov dword ptr [esp+74h], ebp
L_10025ACF:
    mov     ebp, [esp+5Ch]
L_10025AD3:
    fadd    dword ptr [ebp+8]
L_10025AD6:
    add     ebp, 10h
L_10025AD9:
    mov dword ptr [esp+5Ch], ebp
L_10025ADD:
    fmul dword ptr [esp+6Ch]
L_10025AE1:
    fstp dword ptr [esp+64h]
L_10025AE5:
    fld dword ptr [esp+30h]
L_10025AE9:
    fadd    dword ptr [ebp-4]
L_10025AEC:
    fmul dword ptr [esp+6Ch]
L_10025AF0:
    fstp dword ptr [esp+60h]
L_10025AF4:
    fld dword ptr [esp+34h]
L_10025AF8:
    fadd    dword ptr [ebp+0]
L_10025AFB:
    fmul dword ptr [esp+70h]
L_10025AFF:
    fstp dword ptr [esp+24h]
L_10025B03:
    fld dword ptr [esp+38h]
L_10025B07:
    fsub    dword ptr [ebp+4]
L_10025B0A:
    fmul dword ptr [esp+70h]
L_10025B0E:
    fstp dword ptr [esp+20h]
L_10025B12:
    fld     dword ptr [ebp-8]
L_10025B15:
    mov     ebp, [ebp-4]
L_10025B18:
    mov dword ptr [esp+30h], ebp
L_10025B1C:
    mov     ebp, [esp+5Ch]
L_10025B20:
    mov     ebp, [ebp+0]
L_10025B23:
    mov dword ptr [esp+34h], ebp
L_10025B27:
    mov     ebp, [esp+5Ch]
L_10025B2B:
    fld     dword ptr [ebp+4]
L_10025B2E:
    fchs
L_10025B30:
    fstp dword ptr [esp+38h]
L_10025B34:
    fld     dword ptr [edi-8]
L_10025B37:
    fadd    dword ptr [edx-8]
L_10025B3A:
    fld     dword ptr [edi-4]
L_10025B3D:
    fchs
L_10025B3F:
    fsub    dword ptr [edx-4]
L_10025B42:
    fstp dword ptr [esp+84h]
L_10025B49:
    fld     dword ptr [edi-8]
L_10025B4C:
    fsub    dword ptr [edx-8]
L_10025B4F:
    fstp dword ptr [esp+10h]
L_10025B53:
    fld     dword ptr [edx-4]
L_10025B56:
    fsub    dword ptr [edi-4]
L_10025B59:
    fstp dword ptr [esp+18h]
L_10025B5D:
    fld     dword ptr [edx]
L_10025B5F:
    fadd    dword ptr [edi]
L_10025B61:
    fstp dword ptr [esp+3Ch]
L_10025B65:
    fld     dword ptr [edi+4]
L_10025B68:
    fchs
L_10025B6A:
    fsub    dword ptr [edx+4]
L_10025B6D:
    fstp dword ptr [esp+48h]
L_10025B71:
    fld     dword ptr [edi]
L_10025B73:
    fsub    dword ptr [edx]
L_10025B75:
    fstp dword ptr [esp+4Ch]
L_10025B79:
    fld     dword ptr [edx+4]
L_10025B7C:
    fsub    dword ptr [edi+4]
L_10025B7F:
    fstp dword ptr [esp+54h]
L_10025B83:
    fld     dword ptr [ecx-8]
L_10025B86:
    fadd    dword ptr [esi-8]
L_10025B89:
    fld     dword ptr [ecx-4]
L_10025B8C:
    fadd    dword ptr [esi-4]
L_10025B8F:
    fstp dword ptr [esp+80h]
L_10025B96:
    fld     dword ptr [esi-8]
L_10025B99:
    fsub    dword ptr [ecx-8]
L_10025B9C:
    fstp dword ptr [esp+1Ch]
L_10025BA0:
    fld     dword ptr [esi-4]
L_10025BA3:
    fsub    dword ptr [ecx-4]
L_10025BA6:
    fstp dword ptr [esp+14h]
L_10025BAA:
    fld     dword ptr [esi]
L_10025BAC:
    fadd    dword ptr [ecx]
L_10025BAE:
    fstp dword ptr [esp+40h]
L_10025BB2:
    fld     dword ptr [ecx+4]
L_10025BB5:
    fadd    dword ptr [esi+4]
L_10025BB8:
    fstp dword ptr [esp+44h]
L_10025BBC:
    fld     dword ptr [esi]
L_10025BBE:
    fsub    dword ptr [ecx]
L_10025BC0:
    fstp dword ptr [esp+58h]
L_10025BC4:
    fld     dword ptr [esi+4]
L_10025BC7:
    fsub    dword ptr [ecx+4]
L_10025BCA:
    fstp dword ptr [esp+50h]
L_10025BCE:
    fld     st
L_10025BD0:
    fadd    st, st(2)
L_10025BD2:
    fstp    dword ptr [edi-8]
L_10025BD5:
    fld dword ptr [esp+84h]
L_10025BDC:
    fsub dword ptr [esp+80h]
L_10025BE3:
    fstp    dword ptr [edi-4]
L_10025BE6:
    fld dword ptr [esp+40h]
L_10025BEA:
    fadd dword ptr [esp+3Ch]
L_10025BEE:
    fstp    dword ptr [edi]
L_10025BF0:
    fld dword ptr [esp+48h]
L_10025BF4:
    fsub dword ptr [esp+44h]
L_10025BF8:
    fstp    dword ptr [edi+4]
L_10025BFB:
    fxch    st(1)
L_10025BFD:
    fsub    st, st(1)
L_10025BFF:
    fstp    dword ptr [esi-8]
L_10025C02:
    fstp    st(0)
L_10025C04:
    fld dword ptr [esp+80h]
L_10025C0B:
    fadd dword ptr [esp+84h]
L_10025C12:
    fstp    dword ptr [esi-4]
L_10025C15:
    fld dword ptr [esp+3Ch]
L_10025C19:
    fsub dword ptr [esp+40h]
L_10025C1D:
    fstp    dword ptr [esi]
L_10025C1F:
    fld dword ptr [esp+44h]
L_10025C23:
    fadd dword ptr [esp+48h]
L_10025C27:
    fstp    dword ptr [esi+4]
L_10025C2A:
    fld dword ptr [esp+14h]
L_10025C2E:
    fadd dword ptr [esp+10h]
L_10025C32:
    fld dword ptr [esp+1Ch]
L_10025C36:
    fadd dword ptr [esp+18h]
L_10025C3A:
    fld dword ptr [esp+64h]
L_10025C3E:
    fmul    st, st(2)
L_10025C40:
    fld dword ptr [esp+60h]
L_10025C44:
    fmul    st, st(2)
L_10025C46:
    fsubp   st(1), st
L_10025C48:
    fstp    dword ptr [edx-8]
L_10025C4B:
    fld dword ptr [esp+64h]
L_10025C4F:
    fmul    st, st(1)
L_10025C51:
    fld dword ptr [esp+60h]
L_10025C55:
    fmul    st, st(3)
L_10025C57:
    faddp   st(1), st
L_10025C59:
    fstp    dword ptr [edx-4]
L_10025C5C:
    fstp    st(0)
L_10025C5E:
    fstp    st(0)
L_10025C60:
    fld dword ptr [esp+50h]
L_10025C64:
    fadd dword ptr [esp+4Ch]
L_10025C68:
    fld dword ptr [esp+58h]
L_10025C6C:
    fadd dword ptr [esp+54h]
L_10025C70:
    fld     st(2)
L_10025C72:
    fmul    st, st(2)
L_10025C74:
    fld dword ptr [esp+30h]
L_10025C78:
    fmul    st, st(2)
L_10025C7A:
    fsubp   st(1), st
L_10025C7C:
    fstp    dword ptr [edx]
L_10025C7E:
    fld     st(2)
L_10025C80:
    fmul    st, st(1)
L_10025C82:
    fld dword ptr [esp+30h]
L_10025C86:
    fmul    st, st(3)
L_10025C88:
    faddp   st(1), st
L_10025C8A:
    fstp    dword ptr [edx+4]
L_10025C8D:
    fstp    st(0)
L_10025C8F:
    fstp    st(0)
L_10025C91:
    fld dword ptr [esp+10h]
L_10025C95:
    fsub dword ptr [esp+14h]
L_10025C99:
    fld dword ptr [esp+18h]
L_10025C9D:
    fsub dword ptr [esp+1Ch]
L_10025CA1:
    fld dword ptr [esp+20h]
L_10025CA5:
    fmul    st, st(1)
L_10025CA7:
    fld dword ptr [esp+24h]
L_10025CAB:
    fmul    st, st(3)
L_10025CAD:
    faddp   st(1), st
L_10025CAF:
    fstp    dword ptr [ecx-8]
L_10025CB2:
    fld dword ptr [esp+24h]
L_10025CB6:
    fmul    st, st(1)
L_10025CB8:
    fld dword ptr [esp+20h]
L_10025CBC:
    fmul    st, st(3)
L_10025CBE:
    fsubp   st(1), st
L_10025CC0:
    fstp    dword ptr [ecx-4]
L_10025CC3:
    fstp    st(0)
L_10025CC5:
    fstp    st(0)
L_10025CC7:
    fld dword ptr [esp+4Ch]
L_10025CCB:
    fsub dword ptr [esp+50h]
L_10025CCF:
    fld dword ptr [esp+54h]
L_10025CD3:
    fsub dword ptr [esp+58h]
L_10025CD7:
    mov     ebp, [esp+88h]
L_10025CDE:
    fld dword ptr [esp+38h]
L_10025CE2:
    fmul    st, st(1)
L_10025CE4:
    fld dword ptr [esp+34h]
L_10025CE8:
    fmul    st, st(3)
L_10025CEA:
    faddp   st(1), st
L_10025CEC:
    fstp    dword ptr [ecx]
L_10025CEE:
    fld dword ptr [esp+34h]
L_10025CF2:
    fmul    st, st(1)
L_10025CF4:
    fld dword ptr [esp+38h]
L_10025CF8:
    fmul    st, st(3)
L_10025CFA:
    fsubp   st(1), st
L_10025CFC:
    fstp    dword ptr [ecx+4]
L_10025CFF:
    fstp    st(0)
L_10025D01:
    fstp    st(0)
L_10025D03:
    fld     dword ptr [ebp+8]
L_10025D06:
    mov     ebp, [esp+28h]
L_10025D0A:
    fadd    dword ptr [ebp+8]
L_10025D0D:
    mov     ebp, [esp+88h]
L_10025D14:
    fld     dword ptr [ebp+0Ch]
L_10025D17:
    mov     ebp, [esp+28h]
L_10025D1B:
    fchs
L_10025D1D:
    fsub    dword ptr [ebp+0Ch]
L_10025D20:
    mov     ebp, [esp+88h]
L_10025D27:
    fstp dword ptr [esp+84h]
L_10025D2E:
    fld     dword ptr [ebp+8]
L_10025D31:
    mov     ebp, [esp+28h]
L_10025D35:
    fsub    dword ptr [ebp+8]
L_10025D38:
    fstp dword ptr [esp+10h]
L_10025D3C:
    fld     dword ptr [ebp+0Ch]
L_10025D3F:
    mov     ebp, [esp+88h]
L_10025D46:
    fsub    dword ptr [ebp+0Ch]
L_10025D49:
    fstp dword ptr [esp+18h]
L_10025D4D:
    fld     dword ptr [ebp+0]
L_10025D50:
    mov     ebp, [esp+28h]
L_10025D54:
    fadd    dword ptr [ebp+0]
L_10025D57:
    mov     ebp, [esp+88h]
L_10025D5E:
    fstp dword ptr [esp+3Ch]
L_10025D62:
    fld     dword ptr [ebp+4]
L_10025D65:
    mov     ebp, [esp+28h]
L_10025D69:
    fchs
L_10025D6B:
    fsub    dword ptr [ebp+4]
L_10025D6E:
    mov     ebp, [esp+88h]
L_10025D75:
    fstp dword ptr [esp+48h]
L_10025D79:
    fld     dword ptr [ebp+0]
L_10025D7C:
    mov     ebp, [esp+28h]
L_10025D80:
    fsub    dword ptr [ebp+0]
L_10025D83:
    fstp dword ptr [esp+4Ch]
L_10025D87:
    fld     dword ptr [ebp+4]
L_10025D8A:
    mov     ebp, [esp+88h]
L_10025D91:
    fsub    dword ptr [ebp+4]
L_10025D94:
    mov     ebp, [esp+68h]
L_10025D98:
    fstp dword ptr [esp+54h]
L_10025D9C:
    fld     dword ptr [ebp+8]
L_10025D9F:
    fadd    dword ptr [ebx+8]
L_10025DA2:
    fld     dword ptr [ebp+0Ch]
L_10025DA5:
    fadd    dword ptr [ebx+0Ch]
L_10025DA8:
    fstp dword ptr [esp+80h]
L_10025DAF:
    fld     dword ptr [ebp+8]
L_10025DB2:
    fsub    dword ptr [ebx+8]
L_10025DB5:
    fstp dword ptr [esp+1Ch]
L_10025DB9:
    fld     dword ptr [ebp+0Ch]
L_10025DBC:
    fsub    dword ptr [ebx+0Ch]
L_10025DBF:
    fstp dword ptr [esp+14h]
L_10025DC3:
    fld     dword ptr [ebp+0]
L_10025DC6:
    fadd    dword ptr [ebx]
L_10025DC8:
    fstp dword ptr [esp+40h]
L_10025DCC:
    fld     dword ptr [ebx+4]
L_10025DCF:
    fadd    dword ptr [ebp+4]
L_10025DD2:
    fstp dword ptr [esp+44h]
L_10025DD6:
    fld     dword ptr [ebp+0]
L_10025DD9:
    fsub    dword ptr [ebx]
L_10025DDB:
    fstp dword ptr [esp+58h]
L_10025DDF:
    fld     dword ptr [ebp+4]
L_10025DE2:
    mov     ebp, [esp+88h]
L_10025DE9:
    fsub    dword ptr [ebx+4]
L_10025DEC:
    fstp dword ptr [esp+50h]
L_10025DF0:
    fld     st
L_10025DF2:
    fadd    st, st(2)
L_10025DF4:
    fstp    dword ptr [ebp+8]
L_10025DF7:
    fld dword ptr [esp+84h]
L_10025DFE:
    fsub dword ptr [esp+80h]
L_10025E05:
    fstp    dword ptr [ebp+0Ch]
L_10025E08:
    fld dword ptr [esp+40h]
L_10025E0C:
    fadd dword ptr [esp+3Ch]
L_10025E10:
    fstp    dword ptr [ebp+0]
L_10025E13:
    fld dword ptr [esp+48h]
L_10025E17:
    fsub dword ptr [esp+44h]
L_10025E1B:
    fstp    dword ptr [ebp+4]
L_10025E1E:
    mov     ebp, [esp+68h]
L_10025E22:
    fxch    st(1)
L_10025E24:
    fsub    st, st(1)
L_10025E26:
    fstp    dword ptr [ebp+8]
L_10025E29:
    fstp    st(0)
L_10025E2B:
    fld dword ptr [esp+80h]
L_10025E32:
    fadd dword ptr [esp+84h]
L_10025E39:
    fstp    dword ptr [ebp+0Ch]
L_10025E3C:
    fld dword ptr [esp+3Ch]
L_10025E40:
    fsub dword ptr [esp+40h]
L_10025E44:
    fstp    dword ptr [ebp+0]
L_10025E47:
    fld dword ptr [esp+44h]
L_10025E4B:
    fadd dword ptr [esp+48h]
L_10025E4F:
    fstp    dword ptr [ebp+4]
L_10025E52:
    mov     ebp, [esp+28h]
L_10025E56:
    fld dword ptr [esp+14h]
L_10025E5A:
    fadd dword ptr [esp+10h]
L_10025E5E:
    fld dword ptr [esp+1Ch]
L_10025E62:
    fadd dword ptr [esp+18h]
L_10025E66:
    fld dword ptr [esp+60h]
L_10025E6A:
    fmul    st, st(2)
L_10025E6C:
    fld dword ptr [esp+64h]
L_10025E70:
    fmul    st, st(2)
L_10025E72:
    fsubp   st(1), st
L_10025E74:
    fstp    dword ptr [ebp+8]
L_10025E77:
    fld dword ptr [esp+60h]
L_10025E7B:
    fmul    st, st(1)
L_10025E7D:
    fld dword ptr [esp+64h]
L_10025E81:
    fmul    st, st(3)
L_10025E83:
    faddp   st(1), st
L_10025E85:
    fstp    dword ptr [ebp+0Ch]
L_10025E88:
    fstp    st(0)
L_10025E8A:
    fstp    st(0)
L_10025E8C:
    fld dword ptr [esp+50h]
L_10025E90:
    fadd dword ptr [esp+4Ch]
L_10025E94:
    fld dword ptr [esp+58h]
L_10025E98:
    fadd dword ptr [esp+54h]
L_10025E9C:
    fld dword ptr [esp+30h]
L_10025EA0:
    fmul    st, st(2)
L_10025EA2:
    fld     st(3)
L_10025EA4:
    fmul    st, st(2)
L_10025EA6:
    fsubp   st(1), st
L_10025EA8:
    fstp    dword ptr [ebp+0]
L_10025EAB:
    fld dword ptr [esp+30h]
L_10025EAF:
    fmul    st, st(1)
L_10025EB1:
    fld     st(3)
L_10025EB3:
    fmul    st, st(3)
L_10025EB5:
    faddp   st(1), st
L_10025EB7:
    fstp    dword ptr [ebp+4]
L_10025EBA:
    fstp    st(0)
L_10025EBC:
    fstp    st(0)
L_10025EBE:
    fld dword ptr [esp+10h]
L_10025EC2:
    fsub dword ptr [esp+14h]
L_10025EC6:
    fld dword ptr [esp+18h]
L_10025ECA:
    fsub dword ptr [esp+1Ch]
L_10025ECE:
    fld dword ptr [esp+24h]
L_10025ED2:
    fmul    st, st(1)
L_10025ED4:
    fld dword ptr [esp+20h]
L_10025ED8:
    fmul    st, st(3)
L_10025EDA:
    faddp   st(1), st
L_10025EDC:
    fstp    dword ptr [ebx+8]
L_10025EDF:
    fld dword ptr [esp+20h]
L_10025EE3:
    fmul    st, st(1)
L_10025EE5:
    fld dword ptr [esp+24h]
L_10025EE9:
    fmul    st, st(3)
L_10025EEB:
    fsubp   st(1), st
L_10025EED:
    fstp    dword ptr [ebx+0Ch]
L_10025EF0:
    fstp    st(0)
L_10025EF2:
    fstp    st(0)
L_10025EF4:
    fld dword ptr [esp+4Ch]
L_10025EF8:
    fsub dword ptr [esp+50h]
L_10025EFC:
    fld dword ptr [esp+54h]
L_10025F00:
    fsub dword ptr [esp+58h]
L_10025F04:
    sub     ebp, 10h
L_10025F07:
    fld dword ptr [esp+34h]
L_10025F0B:
    mov dword ptr [esp+28h], ebp
L_10025F0F:
    mov     ebp, [esp+68h]
L_10025F13:
    fmul    st, st(1)
L_10025F15:
    sub     ebp, 10h
L_10025F18:
    fld dword ptr [esp+38h]
L_10025F1C:
    mov dword ptr [esp+68h], ebp
L_10025F20:
    mov     ebp, [esp+88h]
L_10025F27:
    fmul    st, st(3)
L_10025F29:
    sub     ebp, 10h
L_10025F2C:
    mov dword ptr [esp+88h], ebp
L_10025F33:
    mov     ebp, [esp+74h]
L_10025F37:
    faddp   st(1), st
L_10025F39:
    add     ecx, 10h
L_10025F3C:
    add     edx, 10h
L_10025F3F:
    fstp    dword ptr [ebx]
L_10025F41:
    add     esi, 10h
L_10025F44:
    fld dword ptr [esp+38h]
L_10025F48:
    add     edi, 10h
L_10025F4B:
    fmul    st, st(1)
L_10025F4D:
    sub     ebx, 10h
L_10025F50:
    fld dword ptr [esp+34h]
L_10025F54:
    dec     ebp
L_10025F55:
    fmul    st, st(3)
L_10025F57:
    mov dword ptr [esp+74h], ebp
L_10025F5B:
    fsubp   st(1), st
L_10025F5D:
    fstp    dword ptr [ebx+14h]
L_10025F60:
    fstp    st(0)
L_10025F62:
    fstp    st(0)
L_10025F64:
    jnz     L_10025ACF
L_10025F6A:
    mov     ecx, [esp+78h]
L_10025F6E:
    pop     ebp
L_10025F6F:
    fadd dword ptr [esp+28h]
L_10025F73:
    lea     edx, [ecx+ecx*2]
L_10025F76:
    lea     esi, [edx+ecx*2]
L_10025F79:
    lea     ebx, [ecx-2]
L_10025F7C:
    fmul dword ptr [esp+68h]
L_10025F80:
    fld dword ptr [esp+2Ch]
L_10025F84:
    lea     edi, [esi+ecx*2]
L_10025F87:
    fadd dword ptr [esp+28h]
L_10025F8B:
    fmul dword ptr [esp+68h]
L_10025F8F:
    fld dword ptr [esp+30h]
L_10025F93:
    fsub dword ptr [esp+28h]
L_10025F97:
    fmul dword ptr [esp+6Ch]
L_10025F9B:
    fstp dword ptr [esp+20h]
L_10025F9F:
    fld dword ptr [esp+34h]
L_10025FA3:
    fsub dword ptr [esp+28h]
L_10025FA7:
    fmul dword ptr [esp+6Ch]
L_10025FAB:
    fstp dword ptr [esp+1Ch]
L_10025FAF:
    fld     dword ptr [eax+ebx*4]
L_10025FB2:
    fadd    dword ptr [eax+esi*4-8]
L_10025FB6:
    fld     dword ptr [eax+ecx*4-4]
L_10025FBA:
    fchs
L_10025FBC:
    fsub    dword ptr [eax+esi*4-4]
L_10025FC0:
    fstp dword ptr [esp+80h]
L_10025FC7:
    fld     dword ptr [eax+ebx*4]
L_10025FCA:
    fsub    dword ptr [eax+esi*4-8]
L_10025FCE:
    fstp dword ptr [esp+0Ch]
L_10025FD2:
    fld     dword ptr [eax+esi*4-4]
L_10025FD6:
    fsub    dword ptr [eax+ecx*4-4]
L_10025FDA:
    fstp dword ptr [esp+14h]
L_10025FDE:
    fld     dword ptr [eax+edx*4-8]
L_10025FE2:
    fadd    dword ptr [eax+edi*4-8]
L_10025FE6:
    fld     dword ptr [eax+edx*4-4]
L_10025FEA:
    fadd    dword ptr [eax+edi*4-4]
L_10025FEE:
    fstp dword ptr [esp+7Ch]
L_10025FF2:
    fld     dword ptr [eax+edx*4-8]
L_10025FF6:
    fsub    dword ptr [eax+edi*4-8]
L_10025FFA:
    fstp dword ptr [esp+18h]
L_10025FFE:
    fld     dword ptr [eax+edx*4-4]
L_10026002:
    fsub    dword ptr [eax+edi*4-4]
L_10026006:
    fstp dword ptr [esp+10h]
L_1002600A:
    fld     st
L_1002600C:
    fadd    st, st(2)
L_1002600E:
    fstp    dword ptr [eax+ebx*4]
L_10026011:
    fld dword ptr [esp+80h]
L_10026018:
    fsub dword ptr [esp+7Ch]
L_1002601C:
    fstp    dword ptr [eax+ecx*4-4]
L_10026020:
    fxch    st(1)
L_10026022:
    fsub    st, st(1)
L_10026024:
    fstp    dword ptr [eax+edx*4-8]
L_10026028:
    fstp    st(0)
L_1002602A:
    fld dword ptr [esp+7Ch]
L_1002602E:
    fadd dword ptr [esp+80h]
L_10026035:
    fstp    dword ptr [eax+edx*4-4]
L_10026039:
    fld dword ptr [esp+10h]
L_1002603D:
    fadd dword ptr [esp+0Ch]
L_10026041:
    fld dword ptr [esp+18h]
L_10026045:
    fadd dword ptr [esp+14h]
L_10026049:
    fld     st(3)
L_1002604B:
    fmul    st, st(2)
L_1002604D:
    fld     st(3)
L_1002604F:
    fmul    st, st(2)
L_10026051:
    fsubp   st(1), st
L_10026053:
    fstp    dword ptr [eax+esi*4-8]
L_10026057:
    fld     st(3)
L_10026059:
    fmul    st, st(1)
L_1002605B:
    fld     st(3)
L_1002605D:
    fmul    st, st(3)
L_1002605F:
    faddp   st(1), st
L_10026061:
    fstp    dword ptr [eax+esi*4-4]
L_10026065:
    fstp    st(0)
L_10026067:
    fstp    st(0)
L_10026069:
    fld dword ptr [esp+0Ch]
L_1002606D:
    fsub dword ptr [esp+10h]
L_10026071:
    fld dword ptr [esp+14h]
L_10026075:
    fsub dword ptr [esp+18h]
L_10026079:
    fld dword ptr [esp+1Ch]
L_1002607D:
    fmul    st, st(1)
L_1002607F:
    fld dword ptr [esp+20h]
L_10026083:
    fmul    st, st(3)
L_10026085:
    faddp   st(1), st
L_10026087:
    fstp    dword ptr [eax+edi*4-8]
L_1002608B:
    fld dword ptr [esp+20h]
L_1002608F:
    fmul    st, st(1)
L_10026091:
    fld dword ptr [esp+1Ch]
L_10026095:
    fmul    st, st(3)
L_10026097:
    fsubp   st(1), st
L_10026099:
    fstp    dword ptr [eax+edi*4-4]
L_1002609D:
    fstp    st(0)
L_1002609F:
    fstp    st(0)
L_100260A1:
    fld     dword ptr [eax+esi*4]
L_100260A4:
    fadd    dword ptr [eax+ecx*4]
L_100260A7:
    fld     dword ptr [eax+ecx*4+4]
L_100260AB:
    fchs
L_100260AD:
    fsub    dword ptr [eax+esi*4+4]
L_100260B1:
    fstp dword ptr [esp+80h]
L_100260B8:
    fld     dword ptr [eax+ecx*4]
L_100260BB:
    fsub    dword ptr [eax+esi*4]
L_100260BE:
    fstp dword ptr [esp+0Ch]
L_100260C2:
    fld     dword ptr [eax+esi*4+4]
L_100260C6:
    fsub    dword ptr [eax+ecx*4+4]
L_100260CA:
    fstp dword ptr [esp+14h]
L_100260CE:
    fld     dword ptr [eax+edx*4]
L_100260D1:
    fadd    dword ptr [eax+edi*4]
L_100260D4:
    fld     dword ptr [eax+edi*4+4]
L_100260D8:
    fadd    dword ptr [eax+edx*4+4]
L_100260DC:
    fstp dword ptr [esp+7Ch]
L_100260E0:
    fld     dword ptr [eax+edx*4]
L_100260E3:
    fsub    dword ptr [eax+edi*4]
L_100260E6:
    fstp dword ptr [esp+18h]
L_100260EA:
    fld     dword ptr [eax+edx*4+4]
L_100260EE:
    fsub    dword ptr [eax+edi*4+4]
L_100260F2:
    fstp dword ptr [esp+10h]
L_100260F6:
    fld     st
L_100260F8:
    fadd    st, st(2)
L_100260FA:
    fstp    dword ptr [eax+ecx*4]
L_100260FD:
    fld dword ptr [esp+80h]
L_10026104:
    fsub dword ptr [esp+7Ch]
L_10026108:
    fstp    dword ptr [eax+ecx*4+4]
L_1002610C:
    fxch    st(1)
L_1002610E:
    fsub    st, st(1)
L_10026110:
    fstp    dword ptr [eax+edx*4]
L_10026113:
    fstp    st(0)
L_10026115:
    fld dword ptr [esp+7Ch]
L_10026119:
    fadd dword ptr [esp+80h]
L_10026120:
    fstp    dword ptr [eax+edx*4+4]
L_10026124:
    fld dword ptr [esp+10h]
L_10026128:
    fadd dword ptr [esp+0Ch]
L_1002612C:
    fld dword ptr [esp+18h]
L_10026130:
    fadd dword ptr [esp+14h]
L_10026134:
    fld     st(1)
L_10026136:
    fsub    st, st(1)
L_10026138:
    fmul dword ptr [esp+28h]
L_1002613C:
    fstp    dword ptr [eax+esi*4]
L_1002613F:
    fadd    st, st(1)
L_10026141:
    fmul dword ptr [esp+28h]
L_10026145:
    fstp    dword ptr [eax+esi*4+4]
L_10026149:
    fstp    st(0)
L_1002614B:
    fld dword ptr [esp+0Ch]
L_1002614F:
    fsub dword ptr [esp+10h]
L_10026153:
    fld dword ptr [esp+14h]
L_10026157:
    fsub dword ptr [esp+18h]
L_1002615B:
    fld     st
L_1002615D:
    fadd    st, st(2)
L_1002615F:
    fmul dword ptr [esp+28h]
L_10026163:
    fchs
L_10026165:
    fstp    dword ptr [eax+edi*4]
L_10026168:
    fsub    st, st(1)
L_1002616A:
    fmul dword ptr [esp+28h]
L_1002616E:
    fchs
L_10026170:
    fstp    dword ptr [eax+edi*4+4]
L_10026174:
    fstp    st(0)
L_10026176:
    fld     dword ptr [eax+esi*4+8]
L_1002617A:
    fadd    dword ptr [eax+ecx*4+8]
L_1002617E:
    fld     dword ptr [eax+ecx*4+0Ch]
L_10026182:
    fchs
L_10026184:
    fsub    dword ptr [eax+esi*4+0Ch]
L_10026188:
    fstp dword ptr [esp+80h]
L_1002618F:
    fld     dword ptr [eax+ecx*4+8]
L_10026193:
    fsub    dword ptr [eax+esi*4+8]
L_10026197:
    fstp dword ptr [esp+0Ch]
L_1002619B:
    fld     dword ptr [eax+esi*4+0Ch]
L_1002619F:
    fsub    dword ptr [eax+ecx*4+0Ch]
L_100261A3:
    fstp dword ptr [esp+14h]
L_100261A7:
    fld     dword ptr [eax+edi*4+8]
L_100261AB:
    fadd    dword ptr [eax+edx*4+8]
L_100261AF:
    fld     dword ptr [eax+edi*4+0Ch]
L_100261B3:
    fadd    dword ptr [eax+edx*4+0Ch]
L_100261B7:
    fstp dword ptr [esp+7Ch]
L_100261BB:
    fld     dword ptr [eax+edx*4+8]
L_100261BF:
    fsub    dword ptr [eax+edi*4+8]
L_100261C3:
    fstp dword ptr [esp+18h]
L_100261C7:
    fld     dword ptr [eax+edx*4+0Ch]
L_100261CB:
    fsub    dword ptr [eax+edi*4+0Ch]
L_100261CF:
    fstp dword ptr [esp+10h]
L_100261D3:
    fld     st
L_100261D5:
    fadd    st, st(2)
L_100261D7:
    fstp    dword ptr [eax+ecx*4+8]
L_100261DB:
    fld dword ptr [esp+80h]
L_100261E2:
    fsub dword ptr [esp+7Ch]
L_100261E6:
    fstp    dword ptr [eax+ecx*4+0Ch]
L_100261EA:
    fxch    st(1)
L_100261EC:
    fsub    st, st(1)
L_100261EE:
    fstp    dword ptr [eax+edx*4+8]
L_100261F2:
    fstp    st(0)
L_100261F4:
    fld dword ptr [esp+7Ch]
L_100261F8:
    fadd dword ptr [esp+80h]
L_100261FF:
    fstp    dword ptr [eax+edx*4+0Ch]
L_10026203:
    fld dword ptr [esp+10h]
L_10026207:
    fadd dword ptr [esp+0Ch]
L_1002620B:
    fld dword ptr [esp+18h]
L_1002620F:
    fadd dword ptr [esp+14h]
L_10026213:
    fld     st(2)
L_10026215:
    fmul    st, st(2)
L_10026217:
    fld     st(4)
L_10026219:
    fmul    st, st(2)
L_1002621B:
    fsubp   st(1), st
L_1002621D:
    fstp    dword ptr [eax+esi*4+8]
L_10026221:
    fxch    st(2)
L_10026223:
    fmul    st, st(2)
L_10026225:
    fxch    st(3)
L_10026227:
    fmul    st, st(1)
L_10026229:
    faddp   st(3), st
L_1002622B:
    fxch    st(2)
L_1002622D:
    fstp    dword ptr [eax+esi*4+0Ch]
L_10026231:
    fstp    st(0)
L_10026233:
    fstp    st(0)
L_10026235:
    fld dword ptr [esp+0Ch]
L_10026239:
    fsub dword ptr [esp+10h]
L_1002623D:
    fld dword ptr [esp+14h]
L_10026241:
    fsub dword ptr [esp+18h]
L_10026245:
    fld dword ptr [esp+20h]
L_10026249:
    fmul    st, st(1)
L_1002624B:
    fld dword ptr [esp+1Ch]
L_1002624F:
    fmul    st, st(3)
L_10026251:
    faddp   st(1), st
L_10026253:
    fstp    dword ptr [eax+edi*4+8]
L_10026257:
    fld dword ptr [esp+1Ch]
L_1002625B:
    fmul    st, st(1)
L_1002625D:
    fld dword ptr [esp+20h]
L_10026261:
    fmul    st, st(3)
L_10026263:
    fsubp   st(1), st
L_10026265:
    fstp    dword ptr [eax+edi*4+0Ch]
L_10026269:
    pop     edi
L_1002626A:
    pop     esi
L_1002626B:
    fstp    st(0)
L_1002626D:
    pop     ebx
L_1002626E:
    fstp    st(0)
L_10026270:
    add     esp, 6Ch
L_10026273:
    retn
    ret
    END

    ret

END