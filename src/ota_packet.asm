; EMOS passes the validated keyboard callback payload in DE.
.assume adl=1
.section .text
.global _ota_packet_callback
_ota_packet_callback:
    push af
    push bc
    push de
    push hl
    push ix
    push iy
    push de
    call _ota_receive
    pop de
    pop iy
    pop ix
    pop hl
    pop de
    pop bc
    pop af
    ret
