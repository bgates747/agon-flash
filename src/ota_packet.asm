; EMOS passes the validated keyboard callback payload in DE.
.assume adl=1
.section .text
.global _ota_packet_callback
.global _flashproof_gateway
.global _flashproof_call_ram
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

; Keep the argument and caller stack in RAM throughout the relocated call.
_flashproof_call_ram:
    ld hl,3
    add hl,sp
    ld de,(hl)
    inc hl
    inc hl
    inc hl
    ld hl,(hl)
    push hl
    ld hl,flashproof_ram_return
    push hl
    ex de,hl
    jp (hl)
flashproof_ram_return:
    pop de
    ld hl,0
    ld l,a
    ret
