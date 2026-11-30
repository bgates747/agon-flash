/* Controlled Agon FLASH status. Normal utility modes do not call this path. */
#include <agon/mos.h>
#include <string.h>
#include "agontimer.h"
#include "flashproof.h"

enum {
    PROBE = 0x20, CAPTURE, READ_WORD, ARM, HOST_PROBE, HOST_ARM, HOST_SELECT,
    SNAPSHOT_BYTES = 84,
    LINK_SEND = 2, LINK_RELEASE, LINK_ACQUIRE, LINK_MIN_RECORD = 20,
    RECORD_HEADER = 12,
};

/* The Pi's post-confirmation deadline also budgets time to send the image. */
#define VDP_TERMINAL_WAIT_MS 110000UL

static uint8_t operation_id[8], frame[1 + RECORD_HEADER + SNAPSHOT_BYTES], command[43];
static uint8_t lease_token[4];
static uint16_t next_tag;
static volatile uint16_t pending_tag, reply_value, terminal_tag, terminal_value;
static volatile uint8_t pending_kind, reply_kind, terminal_kind;
static bool callbacks, lease;

extern void ota_packet_callback(void);
extern unsigned flashproof_gateway(const void *request);
extern bool ota_emos_compatible(void);
extern void outstring(const char *message);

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

/* Production EMOS's foreground ext.sdlink gateway. EMOS keeps UART ownership. */
static bool call_gateway(size_t length, uint8_t *output, size_t capacity)
{
    static uint8_t request[66] = {
        [0] = 66, [2] = 1, [4] = 3, [5] = 6, [6] = 2,
        [25] = 'e', 'x', 't',
        [41] = 's', 'd', 'l', 'i', 'n', 'k',
    };
    put24(request + 10, (uint24_t)frame);
    put24(request + 13, length);
    put24(request + 16, (uint24_t)output);
    put24(request + 19, capacity);
    if (flashproof_gateway(request)) return false;
    return true;
}

static uint8_t *message(uint8_t kind)
{
    frame[0] = LINK_SEND;
    frame[1] = 'O';
    frame[2] = 'F';
    frame[3] = 1;
    frame[4] = kind;
    memcpy(frame + 5, operation_id, sizeof operation_id);
    return frame + 1 + RECORD_HEADER;
}

static bool publish(unsigned body)
{
    unsigned size = RECORD_HEADER + body;
    if (size < LINK_MIN_RECORD) {
        memset(frame + 1 + size, 0, LINK_MIN_RECORD - size);
        size = LINK_MIN_RECORD;
    }
    return call_gateway(1 + size, NULL, 0);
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

static bool request_kind(uint8_t op, uint8_t kind, uint16_t tag, unsigned length,
                         unsigned timeout, uint16_t *word)
{
    command[0] = 23;
    command[1] = 0;
    command[2] = 0xa1;
    command[3] = op;
    command[4] = (uint8_t)tag;
    command[5] = (uint8_t)(tag >> 8);
    pending_tag = tag;
    reply_kind = 0;
    pending_kind = kind;
    mos_puts((const char *)command, op == PROBE || op == HOST_PROBE ? 4 : 6 + length, 0);
    while (!reply_kind && timeout--) delayms(1);
    bool valid = reply_kind == pending_kind;
    pending_kind = 0;
    *word = reply_kind ? reply_value : 0;
    return valid;
}

static bool request(uint8_t op, uint16_t tag, unsigned length, unsigned timeout, uint16_t *word)
{
    return request_kind(op, 0xb0 + op - PROBE, tag, length, timeout, word);
}

bool flashproof_begin(const char *operation, bool needs_vdp)
{
    if (!ota_emos_compatible() || !parse_hex(operation, operation_id, sizeof operation_id) ||
        !memcmp(operation_id, (uint8_t[8]){0}, sizeof operation_id))
        return false;
    memset(lease_token, 0, sizeof lease_token);
    frame[0] = LINK_ACQUIRE;
    if (!call_gateway(1, lease_token, sizeof lease_token)) return false;
    lease = true;
    if (!memcmp(lease_token, (uint8_t[4]){0}, sizeof lease_token)) {
        flashproof_end();
        return false;
    }
    if (!needs_vdp) return true;
    next_tag = get16(operation_id);
    callbacks = true;
    mos_setkbvector(ota_packet_callback, 0);
    uint16_t word;
    if (request(PROBE, 0, 0, 2000, &word) && word == 0x0103) return true;
    flashproof_end();
    return false;
}

bool flashproof_end(void)
{
    if (callbacks) mos_setkbvector(NULL, 0);
    callbacks = false;
    pending_kind = 0;
    terminal_tag = 0;
    if (!lease) return true;
    frame[0] = LINK_RELEASE;
    if (!call_gateway(1, NULL, 0)) return false;
    lease = false;
    return true;
}

bool flashproof_snapshot(const char *length)
{
    uint16_t word;
    memcpy(command + 6, operation_id, 8);
    put32(command + 14, 0);
    if (!parse_hex(length, command + 18, 4) ||
        !request(CAPTURE, new_tag(), 16, 8000, &word) || word != 42)
        return false;
    uint8_t *snapshot = message(5);
    for (unsigned index = 0; index < SNAPSHOT_BYTES / 2; ++index) {
        command[14] = (uint8_t)index;
        if (!request(READ_WORD, new_tag(), 9, 250, &word)) return false;
        snapshot[index * 2] = (uint8_t)word;
        snapshot[index * 2 + 1] = (uint8_t)(word >> 8);
    }
    return !memcmp(snapshot + 4, operation_id, 8) && publish(SNAPSHOT_BYTES);
}

bool flashproof_ready(bool vdp, uint32_t bytes, uint32_t crc)
{
    uint8_t *body = message(vdp ? 1 : 3);
    put32(body, bytes);
    put32(body + 4, crc);
    return publish(8);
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
    uint32_t remaining = VDP_TERMINAL_WAIT_MS;
    while (!terminal_kind && remaining--) delayms(1);
    if (!terminal_kind) return flashproof_vdp_error(0xffff);
    if (terminal_kind != 0xb4 || terminal_value > 1)
        return flashproof_vdp_error(terminal_value ? terminal_value : 0xffff);
    uint8_t *body = message(2);
    body[0] = body[1] = 0;
    body[2] = (uint8_t)terminal_value;
    body[3] = 1;
    return publish(4);
}

bool flashproof_host_capability(void)
{
    next_tag = get16(operation_id);
    callbacks = true;
    mos_setkbvector(ota_packet_callback, 0);
    uint16_t word;
    return request_kind(HOST_PROBE, 0xb5, 0, 0, 2000, &word) && word == 0x0101;
}

bool flashproof_host_arm(uint8_t slot, uint32_t bytes)
{
    uint16_t word;
    command[6] = slot;
    put32(command + 7, bytes);
    terminal_kind = 0;
    terminal_tag = new_tag();
    if (request_kind(HOST_ARM, 0xb6, terminal_tag, 5, 2000, &word) && word == 0)
        return true;
    return flashproof_vdp_error(word ? word : 0xfffd);
}

#ifdef AGONDEV
static uint16_t stack_watermark(uint16_t *intact)
{
    extern volatile uint8_t stack_floor[] asm("bss_end");
    extern uint8_t stack_top[] asm("__stack");
    uintptr_t current = (uintptr_t)stack_floor;
    while (current < (uintptr_t)stack_top && *(volatile uint8_t *)current == 0xa5)
        ++current;
    *intact = current - (uintptr_t)stack_floor;
    return (uintptr_t)stack_top - current;
}
#endif

static bool host_selected(uint8_t slot)
{
#ifdef AGONDEV
    uint16_t intact;
    uint16_t used = stack_watermark(&intact);
    uint8_t *body = message(6);
    body[0] = body[1] = 0;
    body[2] = slot;
    body[3] = 0;
    body[4] = (uint8_t)used;
    body[5] = (uint8_t)(used >> 8);
    body[6] = (uint8_t)intact;
    body[7] = (uint8_t)(intact >> 8);
    return publish(8);
#else
    uint8_t *body = message(2);
    body[0] = body[1] = 0;
    body[2] = slot;
    body[3] = 0;
    return publish(4);
#endif
}

bool flashproof_host_finish(uint8_t slot)
{
    uint32_t remaining = VDP_TERMINAL_WAIT_MS;
    while (!terminal_kind && remaining--) delayms(1);
    if (terminal_kind == 0xb4 && terminal_value == slot) return host_selected(slot);
    return flashproof_vdp_error(terminal_kind == 0xc4 && terminal_value ? terminal_value : 0xffff);
}

bool flashproof_host_select(uint8_t slot, uint32_t bytes, const char *digest)
{
    uint8_t reversed[32];
    uint16_t word = 0;
    if (!parse_hex(digest, reversed, sizeof reversed))
        return flashproof_vdp_error(0xfffc);
    command[6] = slot;
    put32(command + 7, bytes);
    for (unsigned i = 0; i < sizeof reversed; ++i)
        command[11 + i] = reversed[sizeof reversed - 1 - i];
    if (request_kind(HOST_SELECT, 0xb7, new_tag(), 37, 10000, &word) && word == slot)
        return host_selected(slot);
    return flashproof_vdp_error(word ? word : 0xffff);
}

bool flashproof_vdp_error(uint16_t error)
{
    uint8_t *body = message(2);
    body[0] = (uint8_t)error;
    body[1] = (uint8_t)(error >> 8);
    body[2] = 255;
    body[3] = 0;
    publish(4);
    return false;
}

static void put_hex(char *text, uint32_t value, unsigned digits)
{
    while (digits) {
        text[--digits] = "0123456789abcdef"[value & 15];
        value >>= 4;
    }
}

void flashproof_switch_stack(void)
{
#ifdef AGONDEV
    static char line[] = "\r\nFLASHSW1 0000 0000\r\n";
    uint16_t intact;
    uint16_t used = stack_watermark(&intact);
    put_hex(line + 11, used, 4);
    put_hex(line + 16, intact, 4);
    mos_puts(line, sizeof line - 1, 0);
#endif
}

void flashproof_finish_mos(uint32_t bytes, uint32_t actual_crc, uint8_t status)
{
    // ROM may have been replaced and interrupts disabled. Use the existing
    // RAM-linked FLASH console writer, without calling the MOS or P4 gateway.
    static char line[] = "\r\nFLASHMOS1 0000000000000000 00000000 00000000 00\r\n";
    for (unsigned index = 0; index < sizeof operation_id; ++index)
        put_hex(line + 12 + 2 * index, operation_id[7 - index], 2);
    put_hex(line + 29, bytes, 8);
    put_hex(line + 38, actual_crc, 8);
    put_hex(line + 47, status, 2);
    outstring(line);
}
