/* Verified SD OTA sender. Stock FLASH commands keep their original path. */
#include <agon/mos.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "agontimer.h"
#include "verified_ota.h"

enum {
    PROBE = 3, SNAPSHOT, READ_WORD, BEGIN, WRITE, FINISH, ACTIVATE,
    SNAPSHOT_BYTES = 80, CHUNK_BYTES = 1024,
    STATE_IDLE = 0, STATE_VERIFIED = 3, STATE_ACTIVATED = 4,
    TRANSACTION = 4, NONCE = 8, RUNNING = 16, CONFIGURED = 17, TARGET = 18,
    DIGEST_VALID = 19, ACCEPTED = 20, LENGTH = 24, DIGEST = 28,
    BUILD = 60, BUILD_BYTES = 16, SHA_BYTES = 32,
    REPLY_MS = 2000, FLASH_REPLY_MS = 30000,
};

static uint8_t packet[6 + 18 + CHUNK_BYTES];
static uint8_t *const body = packet + 6;
static uint16_t next_tag;
static volatile uint16_t pending_tag, reply_value;
static volatile uint8_t waiting, reply_kind;
static volatile uint8_t last_op;
static uint16_t last_error;
static FIL progress_file;
static bool progress_ok;

extern void ota_packet_callback(void);
extern bool ota_emos_compatible(void);

static uint16_t get16(const uint8_t *bytes)
{
    return (uint16_t)bytes[0] | (uint16_t)bytes[1] << 8;
}

static uint32_t get32(const uint8_t *bytes)
{
    return (uint32_t)get16(bytes) | (uint32_t)get16(bytes + 2) << 16;
}

static void put16(uint8_t *bytes, uint16_t value)
{
    bytes[0] = (uint8_t)value;
    bytes[1] = (uint8_t)(value >> 8);
}

static void put32(uint8_t *bytes, uint32_t value)
{
    put16(bytes, (uint16_t)value);
    put16(bytes + 2, (uint16_t)(value >> 16));
}

/* EMOS supplies DE pointing to its ten-byte reply. The assembly adapter
 * preserves registers. Publish the kind last, after the word is stored.
 */
void ota_receive(const uint8_t *reply)
{
    if (!waiting || reply_kind || memcmp(reply, "VDPL\x01", 5) ||
        get16(reply + 6) != pending_tag)
        return;
    if (reply[5] != 0xa0 + last_op && reply[5] != 0xe0 + last_op)
        return;
    reply_value = get16(reply + 8);
    reply_kind = reply[5];
}

static bool request(uint8_t op, unsigned length, unsigned timeout, uint16_t *word)
{
    uint16_t tag = op == PROBE ? 0 : ++next_tag;
    if (op != PROBE && !tag) tag = ++next_tag;
    packet[0] = 23;
    packet[1] = 0;
    packet[2] = 0xa1;
    packet[3] = op;
    put16(packet + 4, tag);
    last_op = op;
    last_error = 0;
    reply_kind = 0;
    pending_tag = tag;
    waiting = 1;
    mos_puts((const char *)packet, op == PROBE ? 4 : 6 + length, 0);
    while (!reply_kind && timeout--) delayms(1);
    waiting = 0;
    if (reply_kind != 0xa0 + op) {
        last_error = reply_kind ? reply_value : 0xffff;
        return false;
    }
    if (word) *word = reply_value;
    return word || reply_value == 0;
}

static bool snapshot(uint32_t transaction, uint8_t *record)
{
    put32(body, transaction);
    if (!request(SNAPSHOT, 4, REPLY_MS, NULL)) return false;
    for (unsigned i = 0; i < SNAPSHOT_BYTES / 2; ++i) {
        uint16_t word;
        put32(body, transaction);
        body[4] = (uint8_t)i;
        if (!request(READ_WORD, 5, REPLY_MS, &word)) return false;
        put16(record + i * 2, word);
    }
    return record[0] == 1 &&
        (!transaction || get32(record + TRANSACTION) == transaction) &&
        !get32(record + 76) && (get32(record + NONCE) || get32(record + NONCE + 4));
}

static void bind(const uint8_t *record, uint32_t transaction)
{
    put32(body, transaction);
    memcpy(body + 4, record + NONCE, 8);
}

static bool same_boot(const uint8_t *first, const uint8_t *last)
{
    return first[RUNNING] == last[RUNNING] &&
        !memcmp(first + NONCE, last + NONCE, 8) &&
        !memcmp(first + BUILD, last + BUILD, BUILD_BYTES);
}

static bool verified(const uint8_t *record)
{
    return record[0] == 1 && record[1] == STATE_VERIFIED &&
        !get16(record + 2) && get32(record + TRANSACTION) && record[DIGEST_VALID] == 1 &&
        record[RUNNING] <= 1 && record[CONFIGURED] == record[RUNNING] &&
        record[TARGET] == 1 - record[RUNNING] && get32(record + LENGTH) &&
        get32(record + ACCEPTED) == get32(record + LENGTH);
}

static int hex_digit(char value)
{
    if (value >= '0' && value <= '9') return value - '0';
    if (value >= 'a' && value <= 'f') return value - 'a' + 10;
    if (value >= 'A' && value <= 'F') return value - 'A' + 10;
    return -1;
}

static bool read_hex(const char *text, uint8_t *bytes, unsigned size)
{
    if (strlen(text) != size * 2) return false;
    for (unsigned i = 0; i < size; ++i) {
        int hi = hex_digit(text[i * 2]);
        int lo = hex_digit(text[i * 2 + 1]);
        if (hi < 0 || lo < 0) return false;
        bytes[i] = (uint8_t)(hi * 16 + lo);
    }
    return true;
}

static bool read_length(const char *text, uint32_t *length)
{
    uint32_t value = 0;
    if (!*text) return false;
    for (; *text; ++text) {
        if (*text < '0' || *text > '9' || value > (0xffffffUL - (*text - '0')) / 10)
            return false;
        value = value * 10 + (*text - '0');
    }
    *length = value;
    return value != 0;
}

static void note(const char *line)
{
    mos_putstring(line);
    unsigned len = strlen(line);
    if (ffs_fwrite(&progress_file, line, len) != len) progress_ok = false;
}

static void progress(uint32_t sent, uint32_t length)
{
    char line[60];
    snprintf(line, sizeof line, "AGFLASH sent %lu/%lu bytes\r\n",
             (unsigned long)sent, (unsigned long)length);
    note(line);
}

static bool stage(const char *path, uint32_t transaction, uint8_t target,
                  uint32_t length, const uint8_t *expected, uint8_t *receipt)
{
    FIL image;
    if (ffs_fopen(&image, path, FA_READ | FA_OPEN_EXISTING) != FR_OK) return false;

    uint8_t *before = receipt;
    uint8_t *after = receipt + SNAPSHOT_BYTES;
    uint32_t actual;
    bool ok = ffs_fsize(&image, &actual) == FR_OK && actual == length &&
        snapshot(0, before) && before[1] == STATE_IDLE && before[RUNNING] <= 1 &&
        before[CONFIGURED] == before[RUNNING] && target == 1 - before[RUNNING];
    if (ok) {
        static const char unlock[] = "\x17\x00\xa1\x00" "unlock";
        mos_puts(unlock, sizeof unlock - 1, 0);
        bind(before, transaction);
        body[12] = target;
        put32(body + 13, length);
        memcpy(body + 17, expected, SHA_BYTES);
        ok = request(BEGIN, 17 + SHA_BYTES, FLASH_REPLY_MS, NULL);
    }
    for (uint32_t sent = 0; ok && sent < length;) {
        unsigned count = (length - sent > CHUNK_BYTES) ? CHUNK_BYTES : (unsigned)(length - sent);
        bind(before, transaction);
        put32(body + 12, sent);
        put16(body + 16, (uint16_t)count);
        ok = ffs_fread(&image, (char *)body + 18, count) == count &&
            request(WRITE, 18 + count, REPLY_MS, NULL);
        if (ok) {
            sent += count;
            if (sent == length || (sent & 0xffff) == 0) {
                progress(sent, length);
                ok = progress_ok;
            }
        }
    }
    if (ffs_fclose(&image) != FR_OK) ok = false;
    if (!ok) return false;
    bind(before, transaction);
    return request(FINISH, 12, FLASH_REPLY_MS, NULL) &&
        snapshot(transaction, after) && verified(after) && same_boot(before, after) &&
        after[CONFIGURED] == before[CONFIGURED] && after[TARGET] == target &&
        get32(after + LENGTH) == length && !memcmp(after + DIGEST, expected, SHA_BYTES);
}

static bool activate(const char *path, uint8_t *receipt)
{
    uint8_t saved[SNAPSHOT_BYTES * 2];
    FIL file;
    if (ffs_fopen(&file, path, FA_READ | FA_OPEN_EXISTING) != FR_OK) return false;
    uint32_t size;
    bool read_ok = ffs_fsize(&file, &size) == FR_OK && size == sizeof saved &&
        ffs_fread(&file, (char *)saved, sizeof saved) == sizeof saved;
    if (ffs_fclose(&file) != FR_OK || !read_ok) return false;

    uint8_t *before = receipt;
    uint8_t *after = receipt + SNAPSHOT_BYTES;
    const uint8_t *expected = saved + SNAPSHOT_BYTES;
    if (!verified(expected)) return false;
    uint32_t transaction = get32(expected + TRANSACTION);
    if (!snapshot(transaction, before) || memcmp(before, expected, SNAPSHOT_BYTES)) return false;
    bind(before, transaction);
    if (!request(ACTIVATE, 12, FLASH_REPLY_MS, NULL) || !snapshot(transaction, after))
        return false;
    /* Only state and boot selector may change in a successful activation. */
    uint8_t selected = after[CONFIGURED], state = after[1];
    after[CONFIGURED] = before[CONFIGURED];
    after[1] = before[1];
    bool ok = state == STATE_ACTIVATED && selected == before[TARGET] &&
        !memcmp(before, after, SNAPSHOT_BYTES);
    after[CONFIGURED] = selected;
    after[1] = state;
    return ok;
}

int verified_ota(int argc, char **argv)
{
    bool writing = !strcmp(argv[1], "vdp-stage");
    bool activating = !strcmp(argv[1], "vdp-activate");
    if ((writing && argc != 8) || (activating && argc != 4) ||
        (!writing && !activating && argc != 3))
        return 19;

    uint8_t digest[SHA_BYTES], encoded_tx[4], slot = 0;
    uint32_t length = 0, transaction = 0;
    if (writing) {
        if (!read_hex(argv[4], encoded_tx, sizeof encoded_tx) ||
            strlen(argv[5]) != 1 || (argv[5][0] != '0' && argv[5][0] != '1') ||
            !read_length(argv[6], &length) || !read_hex(argv[7], digest, sizeof digest))
            return 19;
        for (unsigned i = 0; i < sizeof encoded_tx; ++i) transaction = transaction * 256 + encoded_tx[i];
        if (!transaction) return 19;
        slot = (uint8_t)(argv[5][0] - '0');
    }
    if (!ota_emos_compatible()) {
        mos_putstring("AGFLASH FAIL: requires production R06 EMOS, onboard route and idle callback\r\n");
        return 1;
    }

    FIL result;
    const char *result_path = argv[writing || activating ? 3 : 2];
    char log_path[128];
    if (strlen(result_path) + sizeof ".log" > sizeof log_path) return 19;
    snprintf(log_path, sizeof log_path, "%s.log", result_path);
    if (ffs_fopen(&result, result_path, FA_CREATE_NEW | FA_WRITE) != FR_OK) {
        mos_putstring("AGFLASH FAIL: cannot create fresh receipt\r\n");
        return 1;
    }
    if (ffs_fopen(&progress_file, log_path, FA_CREATE_NEW | FA_WRITE) != FR_OK) {
        ffs_fclose(&result);
        mos_putstring("AGFLASH FAIL: cannot create fresh log\r\n");
        return 1;
    }
    progress_ok = true;
    note("AGFLASH started\r\n");

    next_tag = (uint16_t)getsysvar_time();
    mos_setkbvector(ota_packet_callback, 0);
    uint16_t capability;
    uint8_t receipt[SNAPSHOT_BYTES * 2];
    bool ok = progress_ok && request(PROBE, 0, REPLY_MS, &capability) && capability == 0x0101;
    if (ok) {
        if (writing) ok = stage(argv[2], transaction, slot, length, digest, receipt);
        else if (activating) ok = activate(argv[2], receipt);
        else ok = snapshot(0, receipt);
    }
    mos_setkbvector(NULL, 0);
    if (ok && writing) {
        static const char hex[] = "0123456789abcdef";
        char line[sizeof "AGFLASH flash SHA-256 " + SHA_BYTES * 2 + 2] = "AGFLASH flash SHA-256 ";
        char *output = line + strlen(line);
        const uint8_t *hash = receipt + SNAPSHOT_BYTES + DIGEST;
        for (unsigned i = 0; i < SHA_BYTES; ++i) {
            *output++ = hex[hash[i] >> 4];
            *output++ = hex[hash[i] & 15];
        }
        memcpy(output, "\r\n", 3);
        note(line);
    }
    if (ok && progress_ok) note("AGFLASH result verified\r\n");
    else {
        char line[72];
        snprintf(line, sizeof line, "AGFLASH FAIL: last request %u, receiver error %u\r\n",
                 (unsigned)last_op, (unsigned)last_error);
        note(line);
    }
    if (ffs_fclose(&progress_file) != FR_OK || !progress_ok) ok = false;
    unsigned size = writing || activating ? sizeof receipt : SNAPSHOT_BYTES;
    if (ok) ok = ffs_fwrite(&result, (const char *)receipt, size) == size;
    if (ffs_fclose(&result) != FR_OK) ok = false;

    if (!ok) return 1;
    mos_putstring("AGFLASH OK\r\n");
    return 0;
}
