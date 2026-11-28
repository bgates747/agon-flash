#ifndef MOCK_MOS_H
#define MOCK_MOS_H

#include <stdint.h>
#include <stdio.h>

typedef uintptr_t uint24_t;

typedef struct { FILE *stream; } FIL;
enum { FR_OK, FA_READ, FA_WRITE = 2, FA_CREATE_NEW = 4, FA_OPEN_EXISTING = 0 };
int ffs_fopen(FIL *, const char *, uint8_t);
int ffs_fsize(FIL *, uint32_t *);
unsigned ffs_fread(FIL *, char *, unsigned);
unsigned ffs_fwrite(FIL *, const char *, unsigned);
int ffs_fclose(FIL *);
void mos_setkbvector(void (*)(void), uint8_t);
uint32_t getsysvar_time(void);
void mos_puts(const char *, unsigned, char);
void mos_putstring(const char *);

#endif
