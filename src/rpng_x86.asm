;
; rpng: Inner loops for the Pentium III (MMX and SSE, no SSE2).
;
; Copyright (c) 2026 Marckey2007
; SPDX-License-Identifier: Zlib
;
; - Xbox (nxdk or XDK): nasm -f win32 rpng_x86.asm -o rpng_x86.obj
; - Linux (tests): nasm -f elf32 -DELF rpng_x86.asm
;

%ifndef LITBITS
%define LITBITS 10              ; must match RPNG_LITBITS
%endif
%if LITBITS = 9
LITN equ 864
%elif LITBITS = 10
LITN equ 1344
%else
LITN equ 2352
%endif

%ifdef ELF
%define SYM(n) n
section .note.GNU-stack noalloc noexec nowrite progbits
section .text align=32
section .rodata align=32
%else
%define SYM(n) _ %+ n
section .text align=32
section .rdata align=16
%endif

align 16
k_rb    dd 0x00ff00ff, 0x00ff00ff
k_01    dd 0x01010101, 0x01010101
; Matches closer than 8 bytes: build an 8 byte pattern and store it every k_step bytes
k_step  dd 0, 8, 8, 6, 8, 5, 6, 7
k_low   dd 0,0, 0xff,0, 0xffff,0, 0xffffff,0, -1,0, -1,0xff, -1,0xffff, -1,0xffffff
k_sh1   dd 0,0, 8,0, 16,0, 24,0, 32,0, 40,0, 48,0, 56,0
k_sh2   dd 0,0, 16,0, 32,0, 48,0, 64,0, 64,0, 64,0, 64,0
k_sh3   dd 0,0, 32,0, 64,0, 64,0, 64,0, 64,0, 64,0, 64,0

section .text

; INFLATE

; int rpng_inflate_fast(fast *f)
; edx: f, ebx: bits, ebp: bit count (low byte only), esi: in, edi: out
F_IN    equ 0
F_INLIM equ 4
F_OUT   equ 8
F_OUTLIM equ 12
F_BITS  equ 16
F_CNT   equ 20
F_BASE  equ 24
F_SAVE  equ 28
F_MASK  equ 32
F_LIT   equ 160
F_DIST  equ F_LIT + LITN * 4

%macro REFILL 0                 ; to 24..31 bits, clobbers eax and ecx
    mov     ecx, ebp
    mov     eax, [esi]
    shl     eax, cl
    not     ecx
    shr     ecx, 3
    or      ebx, eax
    and     ecx, 3
    or      ebp, 24
    add     esi, ecx
%endmacro

%macro LOOKUP 0                 ; ecx = entry
    mov     eax, (1 << LITBITS) - 1
    and     eax, ebx
    mov     ecx, [edx + eax * 4 + F_LIT]
%endmacro

%macro LITERALS 0               ; one or two, from ecx
    shr     ebx, cl
    sub     ebp, ecx
    shr     ecx, 8
    mov     [edi], cx
    shr     ecx, 16
    add     edi, ecx
%endmacro

global SYM(rpng_inflate_fast)
align 32
SYM(rpng_inflate_fast):
    push    ebx
    push    esi
    push    edi
    push    ebp
    mov     edx, [esp + 20]
    mov     esi, [edx + F_IN]
    mov     edi, [edx + F_OUT]
    mov     ebx, [edx + F_BITS]
    mov     ebp, [edx + F_CNT]
    jmp     .next

align 16
.lits:                          ; ecx: literals, at least 24 bits left
    LITERALS
    LOOKUP
    test    ecx, ecx
    js      .refill_len
    LITERALS
.next:
    cmp     esi, [edx + F_INLIM]
    jae     .limit
    cmp     edi, [edx + F_OUTLIM]
    jae     .limit
    REFILL
    prefetchnta [esi + 160]
    LOOKUP
    test    ecx, ecx
    jns     .lits
    jmp     .len

align 16
.refill_len:                    ; after a literal: a length may need 20 bits
    REFILL
    LOOKUP
.len:
    test    ecx, 0x40000000
    jnz     .special
.len2:
    shr     ebx, cl
    sub     ebp, ecx
    mov     eax, ecx
    mov     [edx + F_SAVE], edi
    shr     eax, 16
    movzx   ecx, ch
    and     eax, 0x1ff
    mov     edi, [edx + ecx * 4 + F_MASK]
    and     edi, ebx
    shr     ebx, cl
    sub     ebp, ecx
    add     edi, eax            ; length
    REFILL
    movzx   eax, bl
    mov     ecx, [edx + eax * 4 + F_DIST]
    test    ecx, ecx
    js      .dist_special
.dist2:                         ; at most 8 + 13 bits, 7 + 13 after a second table
    shr     ebx, cl
    sub     ebp, ecx
    mov     eax, ecx
    shr     eax, 16
    movzx   ecx, ch
    push    esi
    mov     esi, [edx + ecx * 4 + F_MASK]
    and     esi, ebx
    shr     ebx, cl
    sub     ebp, ecx
    add     eax, esi            ; distance
    mov     ecx, edi
    mov     edi, [edx + F_SAVE]
    mov     esi, edi
    sub     esi, [edx + F_BASE]
    cmp     eax, esi
    ja      .bad_pop
    mov     esi, edi
    sub     esi, eax
    cmp     eax, 16
    jb      .near
    movq    mm0, [esi]
    movq    [edi], mm0
    sub     ecx, 8
    jbe     .copied8
align 16
.copy:
    movq    mm0, [esi + 8]
    add     esi, 8
    movq    [edi + 8], mm0
    add     edi, 8
    sub     ecx, 8
    ja      .copy
.copied8:
    lea     edi, [edi + ecx + 8]
    pop     esi
    jmp     .next

align 16
.near:
    cmp     eax, 8
    jb      .pattern
    movq    mm0, [esi]          ; 8..15 back: repeat the same 16 bytes
    movq    mm1, [esi + 8]      ; bytes past the distance get overwritten
.near_copy:
    movq    [edi], mm0
    movq    [edi + 8], mm1
    add     edi, eax
    sub     ecx, eax
    ja      .near_copy
    add     edi, ecx
    pop     esi
    jmp     .next

align 16
.pattern:
    movq    mm0, [esi]
    pand    mm0, [k_low + eax * 8]
    movq    mm1, mm0
    psllq   mm0, [k_sh1 + eax * 8]
    por     mm0, mm1
    movq    mm1, mm0
    psllq   mm0, [k_sh2 + eax * 8]
    por     mm0, mm1
    movq    mm1, mm0
    psllq   mm0, [k_sh3 + eax * 8]
    por     mm0, mm1
    mov     eax, [k_step + eax * 4]
.pattern_copy:
    movq    [edi], mm0
    add     edi, eax
    sub     ecx, eax
    ja      .pattern_copy
    add     edi, ecx
    pop     esi
    jmp     .next

align 16
.special:
    test    ecx, 0x30000000
    jnz     .end_or_bad
    shr     ebx, cl             ; second table
    sub     ebp, ecx
    mov     eax, ecx
    shr     eax, 16
    movzx   ecx, ch
    and     eax, 0xfff
    mov     ecx, [edx + ecx * 4 + F_MASK]
    and     ecx, ebx
    add     eax, ecx
    mov     ecx, [edx + eax * 4 + F_LIT]
    test    ecx, ecx
    js      .long_len
    LITERALS
    jmp     .next
.long_len:
    test    ecx, 0x40000000
    jz      .len2
.end_or_bad:
    test    ecx, 0x10000000
    jnz     .bad
    shr     ebx, cl
    sub     ebp, ecx
    mov     eax, 1
    jmp     .out

.dist_special:
    test    ecx, 0x40000000
    jnz     .bad_saved
    shr     ebx, cl
    sub     ebp, ecx
    mov     eax, ecx
    shr     eax, 16
    movzx   ecx, ch
    and     eax, 0x3fff
    mov     ecx, [edx + ecx * 4 + F_MASK]
    and     ecx, ebx
    add     eax, ecx
    push    dword [edx + eax * 4 + F_DIST]
    REFILL
    pop     ecx
    test    ecx, ecx
    jns     .dist2
.bad_saved:
    mov     edi, [edx + F_SAVE]
    jmp     .bad
.bad_pop:
    pop     esi
.bad:
    mov     eax, -1
    jmp     .out
.limit:
    xor     eax, eax
.out:
    and     ebp, 31
    and     ebx, [edx + ebp * 4 + F_MASK]
    mov     [edx + F_IN], esi
    mov     [edx + F_OUT], edi
    mov     [edx + F_BITS], ebx
    mov     [edx + F_CNT], ebp
    pop     ebp
    pop     edi
    pop     esi
    pop     ebx
    ret

; UNFILTER

; void rpng_unfilter3/4(u8 *d, const u8 *s, const u8 *p, u32 n, u32 type)
; Pixels of 3 or 4 bytes to pixels of 4, p is the row above. With 3 bytes the fourth is garbage,
; alpha is put over it on output.

%macro UNFILTER 1
%assign B %1
align 32
SYM(rpng_unfilter%1):
    push    esi
    push    edi
    mov     edi, [esp + 12]
    mov     esi, [esp + 16]
    mov     edx, [esp + 20]
    mov     ecx, [esp + 24]
    mov     eax, [esp + 28]
    lea     edi, [edi + ecx * 4]
    lea     edx, [edx + ecx * 4]
    neg     ecx
    cmp     eax, 1
    jb      %%none
    je      %%sub
    cmp     eax, 3
    jb      %%up
    je      %%avg

    ; Paeth: a left, b above, c above left, t = 3c - a - b.
    ; hi if t <= lo, lo if t >= hi, else c. Verified for all values in test/paeth.c
    pxor    mm7, mm7
    pxor    mm0, mm0            ; a
    pxor    mm1, mm1            ; c
align 16
%%paeth_px:
    movd    mm2, [edx + ecx * 4]
    movq    mm3, mm1
    punpcklbw mm2, mm7          ; b
    paddw   mm3, mm1
    movq    mm4, mm0
    paddw   mm3, mm1            ; 3c
    pminsw  mm4, mm2            ; lo
    psubw   mm3, mm2
    movq    mm5, mm0
    psubw   mm3, mm0            ; t
    pmaxsw  mm5, mm2            ; hi
    movq    mm0, mm5
    pcmpgtw mm0, mm3            ; hi > t: c, else lo
    pand    mm1, mm0
    pandn   mm0, mm4
    pcmpgtw mm3, mm4            ; t > lo: that, else hi
    por     mm0, mm1
    movq    mm1, mm2            ; the next c
    pand    mm0, mm3
    pandn   mm3, mm5
    movd    mm4, [esi]
    por     mm0, mm3
    add     esi, B
    packuswb mm0, mm0
    paddb   mm0, mm4
    movd    [edi + ecx * 4], mm0
    punpcklbw mm0, mm7
    inc     ecx
    jnz     %%paeth_px
    jmp     %%end

align 16
%%avg:                          ; pavgb rounds up, so subtract that bit
    pxor    mm0, mm0
    movq    mm7, [k_01]
align 16
%%avg_px:
    movd    mm1, [edx + ecx * 4]
    movd    mm3, [esi]
    movq    mm2, mm1
    pavgb   mm1, mm0
    pxor    mm2, mm0
    add     esi, B
    pand    mm2, mm7
    psubb   mm3, mm2
    movq    mm0, mm1
    paddb   mm0, mm3
    movd    [edi + ecx * 4], mm0
    inc     ecx
    jnz     %%avg_px
    jmp     %%end

align 16
%%sub:
    pxor    mm0, mm0
    test    ecx, 1
    jz      %%sub_2
    movd    mm0, [esi]
    add     esi, B
    movd    [edi + ecx * 4], mm0
    inc     ecx
    jz      %%end
    punpckldq mm0, mm0
%%sub_2:                        ; mm0: last pixel, twice
align 16
%%sub_px:
%if B = 4
    movq    mm1, [esi]
%else
    movd    mm1, [esi]
    punpckldq mm1, [esi + 3]
%endif
    add     esi, 2 * B
    movq    mm2, mm1
    psllq   mm1, 32
    paddb   mm0, mm2
    paddb   mm0, mm1
    movq    [edi + ecx * 4], mm0
    punpckhdq mm0, mm0
    add     ecx, 2
    jnz     %%sub_px
    jmp     %%end

align 16
%%up:
    test    ecx, 1
    jz      %%up_2
    movd    mm0, [esi]
    movd    mm1, [edx + ecx * 4]
    paddb   mm0, mm1
    add     esi, B
    movd    [edi + ecx * 4], mm0
    inc     ecx
    jz      %%end
align 16
%%up_2:
%if B = 4
    movq    mm0, [esi]
%else
    movd    mm0, [esi]
    punpckldq mm0, [esi + 3]
%endif
    add     esi, 2 * B
    paddb   mm0, [edx + ecx * 4]
    movq    [edi + ecx * 4], mm0
    add     ecx, 2
    jnz     %%up_2
    jmp     %%end

align 16
%%none:
    test    ecx, 1
    jz      %%none_2
    movd    mm0, [esi]
    add     esi, B
    movd    [edi + ecx * 4], mm0
    inc     ecx
    jz      %%end
align 16
%%none_2:
%if B = 4
    movq    mm0, [esi]
%else
    movd    mm0, [esi]
    punpckldq mm0, [esi + 3]
%endif
    add     esi, 2 * B
    movq    [edi + ecx * 4], mm0
    add     ecx, 2
    jnz     %%none_2
%%end:
    pop     edi
    pop     esi
    ret
%endmacro

global SYM(rpng_unfilter3)
global SYM(rpng_unfilter4)
UNFILTER 3
UNFILTER 4

; void rpng_up(u8 *d, const u8 *s, const u8 *p, u32 n)
global SYM(rpng_up)
align 16
SYM(rpng_up):
    push    esi
    push    edi
    mov     edi, [esp + 12]
    mov     esi, [esp + 16]
    mov     edx, [esp + 20]
    mov     ecx, [esp + 24]
    sub     ecx, 8
    jb      .tail
.eight:
    movq    mm0, [esi]
    add     esi, 8
    paddb   mm0, [edx]
    add     edx, 8
    movq    [edi], mm0
    add     edi, 8
    sub     ecx, 8
    jae     .eight
.tail:
    add     ecx, 8
    jz      .end
.one:
    mov     al, [esi]
    inc     esi
    add     al, [edx]
    inc     edx
    mov     [edi], al
    inc     edi
    dec     ecx
    jnz     .one
.end:
    pop     edi
    pop     esi
    ret

; OUTPUT

; RGBA bytes to A8R8G8B8. %1: pixels, %2: temp, mm7: k_rb, mm5: ~k_rb, mm6: alpha
%macro ARGB 2
    movq    %2, %1
    pand    %1, mm7
    pshufw  %1, %1, 0xb1
    pand    %2, mm5
    por     %1, %2
    por     %1, mm6
%endmacro
%macro ARGB_SETUP 1
    movq    mm7, [k_rb]
    pcmpeqd mm5, mm5
    pxor    mm5, mm7
    movd    mm6, %1
    punpckldq mm6, mm6
%endmacro

; void rpng_emit(void *d, const u32 *s, u32 n, u32 alpha)
global SYM(rpng_emit)
align 16
SYM(rpng_emit):
    push    esi
    push    edi
    mov     edi, [esp + 12]
    mov     esi, [esp + 16]
    mov     ecx, [esp + 20]
    ARGB_SETUP [esp + 24]
    sub     ecx, 8
    jb      .tail
align 16
.eight:                         ; one 32 byte line
    movq    mm0, [esi]
    movq    mm2, [esi + 8]
    ARGB    mm0, mm1
    ARGB    mm2, mm3
    movntq  [edi], mm0
    movntq  [edi + 8], mm2
    movq    mm0, [esi + 16]
    movq    mm2, [esi + 24]
    ARGB    mm0, mm1
    ARGB    mm2, mm3
    add     esi, 32
    movntq  [edi + 16], mm0
    movntq  [edi + 24], mm2
    add     edi, 32
    sub     ecx, 8
    jae     .eight
.tail:
    add     ecx, 8
    jz      .end
.one:
    movd    mm0, [esi]
    add     esi, 4
    ARGB    mm0, mm1
    movd    [edi], mm0
    add     edi, 4
    dec     ecx
    jnz     .one
.end:
    pop     edi
    pop     esi
    ret

; void rpng_emit_swz(void *d, const u32 *const *rows, u32 blocks, u32 mask, u32 alpha)
; Four rows as 4x4 blocks of 64 bytes. mask: x bits of the offset in bytes, from 4 pixels up
global SYM(rpng_emit_swz)
align 32
SYM(rpng_emit_swz):
    push    ebx
    push    esi
    push    edi
    push    ebp
    ARGB_SETUP [esp + 36]
    mov     eax, [esp + 24]
    mov     esi, [eax]
    mov     ebx, [eax + 4]
    mov     ecx, [eax + 8]
    mov     edx, [eax + 12]
    xor     eax, eax            ; offset
    xor     ebp, ebp
    mov     edi, [esp + 20]
align 16
.block:
    movq    mm0, [esi + ebp]
    movq    mm2, [ebx + ebp]
    ARGB    mm0, mm1
    ARGB    mm2, mm3
    movntq  [edi + eax], mm0
    movntq  [edi + eax + 8], mm2
    movq    mm0, [esi + ebp + 8]
    movq    mm2, [ebx + ebp + 8]
    ARGB    mm0, mm1
    ARGB    mm2, mm3
    movntq  [edi + eax + 16], mm0
    movntq  [edi + eax + 24], mm2
    movq    mm0, [ecx + ebp]
    movq    mm2, [edx + ebp]
    ARGB    mm0, mm1
    ARGB    mm2, mm3
    movntq  [edi + eax + 32], mm0
    movntq  [edi + eax + 40], mm2
    movq    mm0, [ecx + ebp + 8]
    movq    mm2, [edx + ebp + 8]
    ARGB    mm0, mm1
    ARGB    mm2, mm3
    movntq  [edi + eax + 48], mm0
    movntq  [edi + eax + 56], mm2
    add     ebp, 16
    sub     eax, [esp + 32]
    and     eax, [esp + 32]
    dec     dword [esp + 28]
    jnz     .block
    pop     ebp
    pop     edi
    pop     esi
    pop     ebx
    ret

; void rpng_palette(u32 *d, const u8 *s, u32 n, const u32 *pal)
; Writes one more pixel if n is odd
global SYM(rpng_palette)
align 16
SYM(rpng_palette):
    push    ebx
    push    esi
    push    edi
    mov     edi, [esp + 16]
    mov     esi, [esp + 20]
    mov     ecx, [esp + 24]
    mov     ebx, [esp + 28]
    inc     ecx
    shr     ecx, 1
align 16
.two:
    movzx   eax, byte [esi]
    movzx   edx, byte [esi + 1]
    add     esi, 2
    movd    mm0, [ebx + eax * 4]
    punpckldq mm0, [ebx + edx * 4]
    movq    [edi], mm0
    add     edi, 8
    dec     ecx
    jnz     .two
    pop     edi
    pop     esi
    pop     ebx
    ret

; void rpng_move(void *d, const void *s, u32 n)
; n is rounded up to 32
global SYM(rpng_move)
align 16
SYM(rpng_move):
    push    esi
    push    edi
    mov     edi, [esp + 12]
    mov     esi, [esp + 16]
    mov     ecx, [esp + 20]
    add     ecx, 31
    shr     ecx, 5
    jz      .end
align 16
.line:
    movq    mm0, [esi]
    movq    mm1, [esi + 8]
    movq    mm2, [esi + 16]
    movq    mm3, [esi + 24]
    add     esi, 32
    movq    [edi], mm0
    movq    [edi + 8], mm1
    movq    [edi + 16], mm2
    movq    [edi + 24], mm3
    add     edi, 32
    dec     ecx
    jnz     .line
.end:
    pop     edi
    pop     esi
    ret

global SYM(rpng_end)
SYM(rpng_end):
    sfence
    emms
    ret
