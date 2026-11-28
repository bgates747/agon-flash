; EMOS passes the validated keyboard callback payload in DE.
.assume adl=1
.section .text
.global _ota_packet_callback
.global _flashproof_gateway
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
