; EMOS passes the validated keyboard callback payload in DE.
.assume adl=1
.section .text
.global _ota_packet_callback
.global _flashproof_gateway
.global _flashproof_paint_stack
_ota_packet_callback:
    push af
    push bc
    push de
    push hl
    push ix
    push iy
    push de
    call _ota_receive
    call _flashproof_receive
    pop de
    pop iy
    pop ix
    pop hl
    pop de
    pop bc
    pop af
    ret

_flashproof_gateway:
    ld hl,3
    add hl,sp
    ld hl,(hl)
    ld a,051h
    rst.lil 08h
    ld hl,0
    ld l,a
    ret

; Paint only the unused gap beneath the current command's C stack. Avoid
; interrupts while writing and restore the caller's interrupt enable state.
_flashproof_paint_stack:
    ld a,i
    push af
    di
    ld hl,0
    add hl,sp
    ld de,bss_end
    or a
    sbc hl,de
    jr c,.paint_done
    jr z,.paint_done
    push hl
    pop bc
    ld hl,bss_end
    ld de,bss_end+1
    ld (hl),0a5h
    dec bc
    ld a,b
    or c
    jr z,.paint_done
    ldir
.paint_done:
    pop af
    jp po,.return
    ei
.return:
    ret
