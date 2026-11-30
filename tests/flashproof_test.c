/* Host shim for the existing MOS gateway and exact VDPL-064 reply path.
 * Compile non-PIE so the static wire buffers fit in 24-bit host addresses. */
#include <agon/mos.h>
#include <assert.h>
#include <string.h>
#include "flashproof.h"

static uint8_t saved[96], snapshot[84];
static unsigned saved_size, words, elapsed_ms;
static uint16_t arm_tag;
static bool installed, leased, compatible = true, advertise = true, refuse_release;
static bool host_capability = true, refuse_selection;
static char console[100];
static const char challenge[] = "0123456789abcdef";
static const uint8_t challenge_wire[] = {0xef, 0xcd, 0xab, 0x89, 0x67, 0x45, 0x23, 0x01};

void ota_packet_callback(void) {}
bool ota_emos_compatible(void) { return compatible; }
void outstring(const char *line)
{
    assert(!leased && !installed && strlen(line) < sizeof console);
    strcpy(console, line);
}
void delayms(int ms) { assert(ms == 1); ++elapsed_ms; }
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
    assert(req[5] == 6 && !memcmp(req + 25, "ext", 3) && !memcmp(req + 41, "sdlink", 6));
    const uint8_t *frame = address(req + 10);
    const unsigned count = word(req + 13);
    if (frame[0] == 4) {
        assert(count == 1 && word(req + 19) == 4 && !installed && !leased);
        uint8_t *token = (uint8_t *)address(req + 16);
        memcpy(token, "\x01\x00\x00\x00", 4);
        leased = true;
        return 0;
    }
    assert(leased && !address(req + 16) && !word(req + 19));
    if (frame[0] == 3) {
        assert(count == 1 && !installed);
        if (refuse_release) return 1;
        leased = false;
        return 0;
    }
    assert(frame[0] == 2 && !memcmp(frame + 1, "OF\x01", 3));
    assert(count >= 21 && count <= 97);
    memcpy(saved, frame + 1, saved_size = count - 1);
    return 0;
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
    } else if (p[3] == 0x23) {
        assert(p[3] == 0x23 && count == 10 && word(p + 6) == 0x123);
        arm_tag = word(p + 4);
        reply(0xb3, arm_tag, 0);
    } else if (p[3] == 0x24) {
        assert(count == 4);
        if (host_capability) reply(0xb5, 0, 0x0101);
    } else if (p[3] == 0x25) {
        assert(count == 11 && !memcmp(p + 6, "\x01\x23\x01\x00\x00", 5));
        arm_tag = word(p + 4);
        reply(0xb6, arm_tag, 0);
    } else {
        assert(p[3] == 0x26 && count == 43 && !memcmp(p + 6, "\x00\x23\x01\x00\x00", 5));
        for (unsigned i = 0; i < 32; ++i) assert(p[11 + i] == i);
        reply(refuse_selection ? 0xc7 : 0xb7, word(p + 4), refuse_selection ? 9 : 0);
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
    assert(flashproof_finish_vdp() && saved_size == 20 && saved[14] == 1 && saved[15] == 1);
    assert(!memcmp(saved + 16, "\x00\x00\x00\x00", 4));
    assert(flashproof_arm_vdp(0x123));
    reply(0xc4, arm_tag, 7);
    assert(!flashproof_finish_vdp() && saved[12] == 7 && saved[14] == 255);
    assert(flashproof_arm_vdp(0x123));
    elapsed_ms = 0;
    assert(!flashproof_finish_vdp() && elapsed_ms == 110000);
    assert(saved[3] == 2 && saved[12] == 255 && saved[13] == 255);
    assert(flashproof_end() && !installed && !leased);
    advertise = false;
    assert(!flashproof_begin(challenge, true) && !installed && !leased);
    compatible = false;
    assert(!flashproof_begin(challenge, false) && !leased);
    compatible = true;
    assert(flashproof_begin(challenge, false));
    assert(flashproof_ready(false, 0x20000, 0x89abcdef) && saved_size == 20 && saved[3] == 3);
    refuse_release = true;
    assert(!flashproof_end() && leased);
    refuse_release = false;
    assert(flashproof_end() && !leased && !installed);
    assert(flashproof_begin(challenge, false));
    assert(flashproof_host_capability() && flashproof_host_arm(1, 0x123));
    reply(0xb4, arm_tag + 1, 1);
    reply(0xb4, arm_tag, 1);
    assert(flashproof_host_finish(1) && saved[14] == 1 && saved[15] == 0);
    assert(flashproof_host_arm(1, 0x123));
    reply(0xb4, arm_tag, 0);
    assert(!flashproof_host_finish(1) && saved[14] == 255);
    const char digest[] = "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f";
    assert(flashproof_host_select(0, 0x123, digest) && saved[12] == 0 && saved[14] == 0 && saved[15] == 0);
    refuse_selection = true;
    assert(!flashproof_host_select(0, 0x123, digest) && saved[12] == 9 && saved[14] == 255);
    assert(flashproof_end() && !leased && !installed);
    host_capability = false;
    assert(flashproof_begin(challenge, false) && !flashproof_host_capability());
    assert(flashproof_end() && !leased && !installed);
    flashproof_finish_mos(0x20000, 0x89abcdef, 2);
    assert(!strcmp(console, "\r\nFLASHMOS1 0123456789abcdef 00020000 89abcdef 02\r\n"));
}
