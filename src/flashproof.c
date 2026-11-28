/* Controlled Agon FLASH status. Normal utility modes do not call this path. */
#include <agon/mos.h>
#include <string.h>
#include "agontimer.h"
#include "flashproof.h"

enum { PROBE = 0x20, CAPTURE, READ_WORD, ARM, SNAPSHOT_BYTES = 84, RAM_BYTES = 128 };

static uint8_t operation_id[8], frame[101], command[22], ram_sender[RAM_BYTES];
static uint16_t next_tag;
static volatile uint16_t pending_tag, reply_value, terminal_tag, terminal_value;
static volatile uint8_t pending_kind, reply_kind, terminal_kind;
static bool callbacks;

extern void ota_packet_callback(void);
extern unsigned flashproof_gateway(const void *request);
extern unsigned flashproof_call_ram(const void *code, const void *message);

static uint16_t get16(const uint8_t *bytes)
{
    return (uint16_t)bytes[0] | (uint16_t)bytes[1] << 8;
}

static void put32(uint8_t *bytes, uint32_t value)
{
    for (unsigned index = 0; index < 4; ++index) {
        bytes[index] = (uint8_t)value;
        value >>= 8;
    }
}

static void put24(uint8_t *bytes, uint24_t value)
{
    bytes[0] = (uint8_t)value;
    bytes[1] = (uint8_t)(value >> 8);
    bytes[2] = (uint8_t)(value >> 16);
}

static bool parse_hex(const char *text, uint8_t *bytes, size_t count)
{
    if (strlen(text) != count * 2) return false;
    for (size_t index = count; index; --index) {
        uint8_t value = 0;
        for (unsigned half = 0; half < 2; ++half) {
            char digit = *text++;
            if (digit >= '0' && digit <= '9') digit -= '0';
            else if (digit >= 'a' && digit <= 'f') digit -= 'a' - 10;
            else return false;
            value = (uint8_t)(value * 16 + digit);
        }
        bytes[index - 1] = value;
    }
    return true;
}

/* EMOS's existing version-1 gateway, namespace ext, provider flashproof. */
static bool call_gateway(size_t length, uint8_t *output, size_t capacity)
{
    static uint8_t request[66] = {
        [0] = 66, [2] = 1, [4] = 3, [5] = 10, [6] = 2,
        [25] = 'e', 'x', 't',
        [41] = 'f', 'l', 'a', 's', 'h', 'p', 'r', 'o', 'o', 'f',
    };
    put24(request + 10, (uint24_t)frame);
    put24(request + 13, length);
    put24(request + 16, (uint24_t)output);
    put24(request + 19, capacity);
    if (flashproof_gateway(request)) return false;
    return !capacity || get16(request + 22) != 0;
}

static uint8_t *message(uint8_t kind, unsigned body)
{
    frame[0] = 1;
    frame[1] = 23;
    frame[2] = 0;
    frame[3] = 0xf3;
    frame[4] = 12 + body;
    frame[5] = 'O';
    frame[6] = 'F';
    frame[7] = 1;
    frame[8] = kind;
    for (unsigned index = 0; index < 8; ++index) frame[9 + index] = operation_id[index];
    return frame + 17;
}

void flashproof_receive(const uint8_t *reply)
{
    if (!callbacks || memcmp(reply, "VDPL\x01", 5)) return;
    uint8_t kind = reply[5];
    uint16_t tag = get16(reply + 6);
    if (terminal_tag && tag == terminal_tag && !terminal_kind && (kind == 0xb4 || kind == 0xc4)) {
        terminal_value = get16(reply + 8);
        terminal_kind = kind;
    } else if (pending_kind && !reply_kind && tag == pending_tag &&
               (kind == pending_kind || kind == pending_kind + 0x10)) {
        reply_value = get16(reply + 8);
        reply_kind = kind;
    }
}

static uint16_t new_tag(void)
{
    if (!++next_tag) ++next_tag;
    return next_tag;
}

static bool request(uint8_t op, uint16_t tag, unsigned length, unsigned timeout, uint16_t *word)
{
    command[0] = 23;
    command[1] = 0;
    command[2] = 0xa1;
    command[3] = op;
    command[4] = (uint8_t)tag;
    command[5] = (uint8_t)(tag >> 8);
    pending_tag = tag;
    reply_kind = 0;
    pending_kind = 0xb0 + op - PROBE;
    mos_puts((const char *)command, op == PROBE ? 4 : 6 + length, 0);
    while (!reply_kind && timeout--) delayms(1);
    bool valid = reply_kind == pending_kind;
    pending_kind = 0;
    if (valid) *word = reply_value;
    return valid;
}

bool flashproof_begin(const char *operation, bool needs_vdp)
{
    if (!parse_hex(operation, operation_id, sizeof operation_id) ||
        !memcmp(operation_id, (uint8_t[8]){0}, sizeof operation_id))
        return false;
    frame[0] = 0;
    if (!call_gateway(1, NULL, 0)) return false;
    if (!needs_vdp) return true;
    next_tag = get16(operation_id);
    callbacks = true;
    mos_setkbvector(ota_packet_callback, 0);
    uint16_t word;
    if (request(PROBE, 0, 0, 2000, &word) && word == 0x0103) return true;
    flashproof_end();
    return false;
}

void flashproof_end(void)
{
    if (callbacks) mos_setkbvector(NULL, 0);
    callbacks = false;
    pending_kind = 0;
    terminal_tag = 0;
}

bool flashproof_snapshot(const char *length)
{
    uint16_t word;
    memcpy(command + 6, operation_id, 8);
    put32(command + 14, 0);
    if (!parse_hex(length, command + 18, 4) ||
        !request(CAPTURE, new_tag(), 16, 8000, &word) || word != 42)
        return false;
    uint8_t *snapshot = message(5, SNAPSHOT_BYTES);
    for (unsigned index = 0; index < SNAPSHOT_BYTES / 2; ++index) {
        command[14] = (uint8_t)index;
        if (!request(READ_WORD, new_tag(), 9, 250, &word)) return false;
        snapshot[index * 2] = (uint8_t)word;
        snapshot[index * 2 + 1] = (uint8_t)(word >> 8);
    }
    return !memcmp(snapshot + 4, operation_id, 8) && call_gateway(sizeof frame, NULL, 0);
}

bool flashproof_ready(bool vdp, uint32_t bytes, uint32_t crc)
{
    uint8_t *body = message(vdp ? 1 : 3, 8);
    put32(body, bytes);
    put32(body + 4, crc);
    return call_gateway(25, NULL, 0);
}

bool flashproof_arm_vdp(uint32_t bytes)
{
    uint16_t word;
    put32(command + 6, bytes);
    terminal_kind = 0;
    terminal_tag = new_tag();
    return request(ARM, terminal_tag, 4, 2000, &word) && word == 0;
}

bool flashproof_finish_vdp(void)
{
    unsigned remaining = 110000;
    while (!terminal_kind && remaining--) delayms(1);
    if (!terminal_kind) return flashproof_vdp_error(0xffff);
    if (terminal_kind != 0xb4 || terminal_value > 1)
        return flashproof_vdp_error(terminal_value ? terminal_value : 0xffff);
    uint8_t *body = message(2, 4);
    body[0] = body[1] = 0;
    body[2] = (uint8_t)terminal_value;
    body[3] = 1;
    return call_gateway(21, NULL, 0);
}

bool flashproof_vdp_error(uint16_t error)
{
    uint8_t *body = message(2, 4);
    body[0] = (uint8_t)error;
    body[1] = (uint8_t)(error >> 8);
    body[2] = 255;
    body[3] = 0;
    call_gateway(21, NULL, 0);
    return false;
}

bool flashproof_prepare_mos(void)
{
    frame[0] = 2;
    return call_gateway(1, ram_sender, sizeof ram_sender);
}

void flashproof_finish_mos(uint32_t bytes, uint32_t actual_crc, uint8_t status)
{
    uint8_t *body = message(4, 9);
    put32(body, bytes);
    put32(body + 4, actual_crc);
    body[8] = status;
    flashproof_call_ram(ram_sender, frame + 1);
}
