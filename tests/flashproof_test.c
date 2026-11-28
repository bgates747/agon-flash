/* Host shim for the existing MOS gateway and exact VDPL-064 reply path.
 * Compile non-PIE so the static wire buffers fit in 24-bit host addresses. */
#include <agon/mos.h>
#include <assert.h>
#include <string.h>
#include "flashproof.h"

static uint8_t saved[96], snapshot[84];
static unsigned saved_size, words;
static uint16_t arm_tag;
static bool installed, advertise = true;
static const char challenge[] = "0123456789abcdef";
static const uint8_t challenge_wire[] = {0xef, 0xcd, 0xab, 0x89, 0x67, 0x45, 0x23, 0x01};

void ota_packet_callback(void) {}
void delayms(int ms) { assert(ms == 1); }
void mos_setkbvector(void (*cb)(void), uint8_t size) { assert(!size); installed = cb != NULL; }

static unsigned word(const uint8_t *p) { return p[0] | (unsigned)p[1] << 8; }

static const uint8_t *address(const uint8_t *p)
{
    return (const uint8_t *)((uintptr_t)word(p) | (uintptr_t)p[2] << 16);
}

unsigned flashproof_gateway(const void *data)
{
    const uint8_t *req = data;
    assert(word(req) == 66 && req[2] == 1 && word(req + 6) == 2);
    assert(!memcmp(req + 25, "ext", 3) && !memcmp(req + 41, "flashproof", 10));
    const uint8_t *frame = address(req + 10);
    const unsigned count = word(req + 13);
    if (!frame[0]) { assert(count == 1 && !installed); return 0; }
    assert(frame[0] == 1 && !memcmp(frame + 1, "\x17\x00\xf3", 3));
    assert(count == (unsigned)frame[4] + 5 && frame[4] <= sizeof saved);
    memcpy(saved, frame + 5, saved_size = frame[4]);
    return 0;
}

unsigned flashproof_call_ram(const void *code, const void *message)
{
    (void)code;
    const uint8_t *frame = message;
    assert(!memcmp(frame, "\x17\x00\xf3\x15", 4));
    memcpy(saved, frame + 4, saved_size = 21);
    return 1;
}

static void reply(unsigned kind, uint16_t tag, unsigned value)
{
    const uint8_t data[10] = {'V', 'D', 'P', 'L', 1, kind, tag, tag >> 8, value, value >> 8};
    flashproof_receive(data);
}

void mos_puts(const char *data, unsigned count, char delimiter)
{
    const uint8_t *p = (const uint8_t *)data;
    assert(!delimiter && installed && !memcmp(data, "\x17\x00\xa1", 3));
    if (p[3] == 0x20) {
        assert(count == 4);
        if (advertise) reply(0xb0, 0, 0x0103);
    } else if (p[3] == 0x21) {
        assert(count == 22 && !memcmp(p + 6, challenge_wire, 8));
        assert(!memcmp(p + 14, "\x00\x00\x00\x00\x23\x01\x00\x00", 8));
        reply(0xb1, word(p + 4), 42);
    } else if (p[3] == 0x22) {
        assert(count == 15 && p[14] == words++ && !memcmp(p + 6, challenge_wire, 8));
        reply(0xb2, word(p + 4), word(snapshot + p[14] * 2));
    } else {
        assert(p[3] == 0x23 && count == 10 && word(p + 6) == 0x123);
        arm_tag = word(p + 4);
        reply(0xb3, arm_tag, 0);
    }
}

int main(void)
{
    memcpy(snapshot + 4, challenge_wire, sizeof challenge_wire);
    assert(flashproof_begin(challenge, true));
    assert(flashproof_snapshot("00000123") && words == 42 && saved_size == 96);
    assert(!memcmp(saved, "OF\x01\x05", 4) && !memcmp(saved + 12, snapshot, 84));
    assert(flashproof_ready(true, 0x123, 0x89abcdef) && saved[3] == 1);
    assert(flashproof_arm_vdp(0x123));
    reply(0xc4, arm_tag + 1, 5);
    reply(0xb4, arm_tag, 1);
    assert(flashproof_finish_vdp() && saved_size == 16 && saved[14] == 1 && saved[15] == 1);
    assert(flashproof_arm_vdp(0x123));
    reply(0xc4, arm_tag, 7);
    assert(!flashproof_finish_vdp() && saved[12] == 7 && saved[14] == 255);
    flashproof_end();
    assert(!installed);
    advertise = false;
    assert(!flashproof_begin(challenge, true) && !installed);
    assert(flashproof_begin(challenge, false));
    flashproof_finish_mos(0x20000, 0x89abcdef, 2);
    assert(saved_size == 21 && saved[3] == 4 && saved[14] == 2 && saved[16] == 0xef && saved[20] == 2);
}
