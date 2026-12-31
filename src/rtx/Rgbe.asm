; Windows x64 leaf functions. RCX = R plane, EDX = plane stride, R8 = texels.
; Only volatile registers. Process whole vectors; C++ handles the remaining pixels.
; Each output has six 32-bit fields. Write RGB only, never PDF/threshold/alias.
.const
ALIGN 16
nine DD 8 DUP (9)
one DD 8 DUP (1)
floatBias DD 8 DUP (127)
rgbeBias DD 16 DUP (136)

; After unpack/shuffle, each half's RG pairs are ordered 0,1,4,5,2,3,6,7.
; Selectors 16..31 address the blue vector. The store masks skip unused lanes.
perm0 DD 0, 1, 16, 0, 0, 0, 2, 3, 17, 0, 0, 0, 8, 9, 18, 0
perm1 DD 0, 0, 10, 11, 19, 0, 0, 0, 4, 5, 20, 0, 0, 0, 6, 7
perm2 DD 21, 0, 0, 0, 12, 13, 22, 0, 0, 0, 14, 15, 23, 0, 0, 0
perm3 DD 0, 1, 24, 0, 0, 0, 2, 3, 25, 0, 0, 0, 8, 9, 26, 0
perm4 DD 0, 0, 10, 11, 27, 0, 0, 0, 4, 5, 28, 0, 0, 0, 6, 7
perm5 DD 29, 0, 0, 0, 12, 13, 30, 0, 0, 0, 14, 15, 31, 0, 0, 0
.code

peanut_rgbe_avx2 PROC
    mov edx, edx
    lea r10, [rdx+rdx*2]
    mov r11d, edx
    and r11d, -8
    jz peanut_rgbe_avx2_done
    ALIGN 16
peanut_rgbe_avx2_pixels:
    vpmovzxbd ymm0, qword ptr [rcx+r10]
    vpmovzxbd ymm1, qword ptr [rcx]
    vpmovzxbd ymm2, qword ptr [rcx+rdx]
    vpmovzxbd ymm3, qword ptr [rcx+rdx*2]
    ; Split 2^(E-136) into two normal f32 factors. The larger factor has
    ; biased exponent max(E-9,1); the smaller one is applied first (exact).
    ; E=0 forces zero. Only the final multiply can produce subnormal RGB.
    vpxor ymm4, ymm4, ymm4
    vpcmpgtd ymm5, ymm0, ymm4
    vpsubd ymm0, ymm0, ymmword ptr [nine]
    vpmaxsd ymm4, ymm0, ymmword ptr [one]
    vpsubd ymm0, ymm0, ymm4
    vpaddd ymm0, ymm0, ymmword ptr [floatBias]
    vpand ymm0, ymm5, ymm0
    vpslld ymm0, ymm0, 23
    vpslld ymm4, ymm4, 23
    vcvtdq2ps ymm1, ymm1
    vcvtdq2ps ymm2, ymm2
    vcvtdq2ps ymm3, ymm3
    vmulps ymm1, ymm1, ymm0
    vmulps ymm2, ymm2, ymm0
    vmulps ymm3, ymm3, ymm0
    vmulps ymm1, ymm1, ymm4
    vmulps ymm2, ymm2, ymm4
    vmulps ymm3, ymm3, ymm4
    vunpcklps ymm4, ymm1, ymm2
    vunpckhps ymm5, ymm1, ymm2
    vmovlps qword ptr [r8+0], xmm4
    vextractps dword ptr [r8+8], xmm3, 0
    vmovhps qword ptr [r8+24], xmm4
    vextractps dword ptr [r8+32], xmm3, 1
    vmovlps qword ptr [r8+48], xmm5
    vextractps dword ptr [r8+56], xmm3, 2
    vmovhps qword ptr [r8+72], xmm5
    vextractps dword ptr [r8+80], xmm3, 3
    vextractf128 xmm3, ymm3, 1
    vextractf128 xmm4, ymm4, 1
    vextractf128 xmm5, ymm5, 1
    vmovlps qword ptr [r8+96], xmm4
    vextractps dword ptr [r8+104], xmm3, 0
    vmovhps qword ptr [r8+120], xmm4
    vextractps dword ptr [r8+128], xmm3, 1
    vmovlps qword ptr [r8+144], xmm5
    vextractps dword ptr [r8+152], xmm3, 2
    vmovhps qword ptr [r8+168], xmm5
    vextractps dword ptr [r8+176], xmm3, 3
    add rcx, 8
    add r8, 192
    sub r11d, 8
    jnz peanut_rgbe_avx2_pixels
    vzeroupper
peanut_rgbe_avx2_done:
    ret
peanut_rgbe_avx2 ENDP

peanut_rgbe_avx512 PROC
    mov edx, edx
    lea r10, [rdx+rdx*2]
    mov r11d, edx
    and r11d, -16
    jz peanut_rgbe_avx512_done
    mov eax, 71C7h
    kmovw k1, eax
    mov eax, 0C71Ch
    kmovw k2, eax
    mov eax, 1C71h
    kmovw k3, eax
    vmovdqu32 zmm16, zmmword ptr [rgbeBias]
    vmovdqu32 zmm17, zmmword ptr [perm0]
    vmovdqu32 zmm18, zmmword ptr [perm1]
    vmovdqu32 zmm19, zmmword ptr [perm2]
    vmovdqu32 zmm20, zmmword ptr [perm3]
    vmovdqu32 zmm21, zmmword ptr [perm4]
    vmovdqu32 zmm22, zmmword ptr [perm5]
    ALIGN 16
peanut_rgbe_avx512_pixels:
    vpmovzxbd zmm0, xmmword ptr [rcx+r10]
    vpmovzxbd zmm1, xmmword ptr [rcx]
    vpmovzxbd zmm2, xmmword ptr [rcx+rdx]
    vpmovzxbd zmm3, xmmword ptr [rcx+rdx*2]
    ; Warm the next two blocks for masked writes, staying within this row.
    cmp r11d, 48
    jb scale_rgb
    prefetcht0 byte ptr [r8+768]
    prefetcht0 byte ptr [r8+832]
    prefetcht0 byte ptr [r8+896]
    prefetcht0 byte ptr [r8+960]
    prefetcht0 byte ptr [r8+1024]
    prefetcht0 byte ptr [r8+1088]
scale_rgb:
    ; Scale the exact mantissas by 2^(E-136), masking out E=0.
    vptestmd k4, zmm0, zmm0
    vpsubd zmm0, zmm0, zmm16
    vcvtdq2ps zmm0, zmm0
    vcvtdq2ps zmm1, zmm1
    vcvtdq2ps zmm2, zmm2
    vcvtdq2ps zmm3, zmm3
    vscalefps zmm1{k4}{z}, zmm1, zmm0
    vscalefps zmm2{k4}{z}, zmm2, zmm0
    vscalefps zmm3{k4}{z}, zmm3, zmm0
    vunpcklps zmm4, zmm1, zmm2
    vunpckhps zmm5, zmm1, zmm2
    vshuff32x4 zmm1, zmm4, zmm5, 44h
    vshuff32x4 zmm2, zmm4, zmm5, 0eeh
    vmovaps zmm0, zmm1
    vpermt2ps zmm0, zmm17, zmm3
    vmovups zmmword ptr [r8+0]{k1}, zmm0
    vmovaps zmm0, zmm1
    vpermt2ps zmm0, zmm18, zmm3
    vmovups zmmword ptr [r8+64]{k2}, zmm0
    vmovaps zmm0, zmm1
    vpermt2ps zmm0, zmm19, zmm3
    vmovups zmmword ptr [r8+128]{k3}, zmm0
    vmovaps zmm0, zmm2
    vpermt2ps zmm0, zmm20, zmm3
    vmovups zmmword ptr [r8+192]{k1}, zmm0
    vmovaps zmm0, zmm2
    vpermt2ps zmm0, zmm21, zmm3
    vmovups zmmword ptr [r8+256]{k2}, zmm0
    vmovaps zmm0, zmm2
    vpermt2ps zmm0, zmm22, zmm3
    vmovups zmmword ptr [r8+320]{k3}, zmm0
    add rcx, 16
    add r8, 384
    sub r11d, 16
    jnz peanut_rgbe_avx512_pixels
    vzeroupper
peanut_rgbe_avx512_done:
    ret
peanut_rgbe_avx512 ENDP
END
