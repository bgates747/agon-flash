/* Host model of the MOS file and VDP reply boundary. No serial or hardware I/O. */
#include <agon/mos.h>
#include <assert.h>
#include <stdbool.h>
#include <string.h>
#include "verified_ota.h"

enum { PROBE = 3, SNAPSHOT, READ_WORD, BEGIN, WRITE, FINISH, ACTIVATE };
static uint8_t status[80], captured[80];
static unsigned calls[10], since_tag;
static const char *scenario;
static void (*callback)(void);
static const char sha[] = "abababababababababababababababababababababababababababababababab";
extern void ota_receive(const uint8_t *);

bool ota_emos_compatible(void) { return callback == NULL; }
void ota_packet_callback(void) {}
void delayms(int ms) { assert(ms == 1); }
uint32_t getsysvar_time(void) { return 0x100; }
void mos_putstring(const char *line) { fputs(line, stdout); }

int ffs_fopen(FIL *f, const char *path, uint8_t flags)
{
    f->stream = fopen(path, (flags & FA_CREATE_NEW) ? "wbx" : "rb");
    return f->stream ? 0 : 1;
}
int ffs_fsize(FIL *f, uint32_t *n)
{
    assert(fseek(f->stream, 0, SEEK_END) == 0);
    *n = ftell(f->stream);
    return fseek(f->stream, 0, SEEK_SET);
}
unsigned ffs_fread(FIL *f, char *b, unsigned n) { return fread(b, 1, n, f->stream); }
unsigned ffs_fwrite(FIL *f, const char *b, unsigned n) { return fwrite(b, 1, n, f->stream); }
int ffs_fclose(FIL *f) { return fclose(f->stream); }
void mos_setkbvector(void (*f)(void), uint8_t size) { assert(size == 0); callback = f; }

static unsigned word(const uint8_t *p) { return p[0] | p[1] << 8; }

void mos_puts(const char *data, unsigned size, char delimiter)
{
    const uint8_t *p = (const uint8_t *)data;
    assert(!delimiter && callback && size >= 4 && !memcmp(data, "\x17\x00\xa1", 3));
    unsigned op = p[3], value = 0, tag = 0;
    if (!op) {
        assert(size == 10 && !memcmp(p + 4, "unlock", 6));
        return;
    }
    assert(op >= PROBE && op <= ACTIVATE);
    ++calls[op];
    bool error = false;
    if (op == PROBE) {
        assert(size == 4);
        if (!strcmp(scenario, "missing-probe")) return;
        value = 0x0101;
        since_tag = 0;
    } else {
        tag = word(p + 4);
        assert(tag != 0 && tag > since_tag);
        since_tag = tag;
        p += 6;
        if (op == SNAPSHOT) {
            assert(size == 10 && (p[0] == 0 || p[0] == 0x7b));
            memcpy(captured, status, sizeof status);
        } else if (op == READ_WORD) {
            assert(size == 11 && p[4] < 40);
            value = word(captured + 2 * p[4]);
        } else {
            assert(p[0] == 0x7b && p[1] == 0 && p[2] == 0 && p[3] == 0);
            assert(p[4] == 0x34 && p[5] == 0x12 && !memcmp(p + 6, "\0\0\0\0\0\0", 6));
            if (op == BEGIN) {
                assert(size == 55 && p[12] == 1 && word(p + 13) == 1025 && p[17] == 0xab);
                status[1] = 1; status[4] = 0x7b; status[18] = 1;
                status[24] = 1; status[25] = 4;
            } else if (op == WRITE) {
                unsigned count = word(p + 16), offset = word(p + 12);
                assert(size == 24 + count);
                assert((offset == 0 && count == 1024) || (offset == 1024 && count == 1));
                for (unsigned i = 0; i < count; ++i) assert(p[18 + i] == (uint8_t)(offset + i));
            } else if (op == FINISH) {
                assert(size == 18 && calls[WRITE] == 2);
                status[1] = 3; status[19] = 1;
                status[20] = 1; status[21] = 4;
                memset(status + 28, !strcmp(scenario, "wrong-digest") ? 0xfe : 0xab, 32);
            } else {
                assert(size == 18 && status[1] == 3 && status[17] == 0);
                status[1] = 4; status[17] = 1;
                if (!strcmp(scenario, "lost-select-reply")) return;
            }
        }
    }
    uint8_t reply[10] = {'V', 'D', 'P', 'L', 1, (uint8_t)((error ? 0xe0 : 0xa0) + op),
                         (uint8_t)tag, (uint8_t)(tag >> 8), (uint8_t)value, (uint8_t)(value >> 8)};
    ota_receive(reply);
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    scenario = argv[1];
    status[0] = 1;
    status[8] = 0x34; status[9] = 0x12;
    status[18] = 255; status[60] = 0x12;
    FILE *image = fopen("image.bin", "wbx");
    assert(image);
    for (unsigned i = 0; i < 1025; ++i) assert(fputc((uint8_t)i, image) != EOF);
    assert(!fclose(image));

    char *stage[] = {"flash", "vdp-stage", "image.bin", "verified.dat", "0000007b",
                     "1", "1025", (char *)sha};
    int rc = verified_ota(8, stage);
    assert(!callback && !calls[ACTIVATE] && status[17] == 0);
    if (!strcmp(scenario, "missing-probe")) {
        assert(rc == 1 && !calls[BEGIN] && !calls[WRITE]);
        return 0;
    }
    if (!strcmp(scenario, "wrong-digest")) {
        assert(rc == 1 && calls[FINISH] == 1);
        return 0;
    }
    assert(rc == 0 && calls[WRITE] == 2);
    assert(verified_ota(8, stage) == 1 && calls[BEGIN] == 1);
    char *select[] = {"flash", "vdp-activate", "verified.dat", "selected.dat"};
    if (!strcmp(scenario, "boot-changed")) {
        status[8] = 0x55;
        assert(verified_ota(4, select) == 1 && !calls[ACTIVATE]);
    } else {
        rc = verified_ota(4, select);
        assert(calls[ACTIVATE] == 1 && status[8] == 0x34 && status[17] == 1);
        assert(rc == (!strcmp(scenario, "lost-select-reply") ? 1 : 0));
    }
    assert(!callback);
    return 0;
}
