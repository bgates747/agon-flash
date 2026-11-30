#ifndef FLASH_PROOF_H
#define FLASH_PROOF_H

#include <stdbool.h>
#include <stdint.h>

bool flashproof_begin(const char *operation, bool needs_vdp);
bool flashproof_end(void);
bool flashproof_snapshot(const char *length);
void flashproof_receive(const uint8_t *reply);
bool flashproof_ready(bool vdp, uint32_t bytes, uint32_t crc);
bool flashproof_arm_vdp(uint32_t bytes);
bool flashproof_finish_vdp(void);
bool flashproof_vdp_error(uint16_t error);
bool flashproof_host_capability(void);
void flashproof_paint_stack(void);
void flashproof_switch_stack(void);
bool flashproof_host_arm(uint8_t slot, uint32_t bytes);
bool flashproof_host_finish(uint8_t slot);
bool flashproof_host_select(uint8_t slot, uint32_t bytes, const char *digest);
void flashproof_finish_mos(uint32_t bytes, uint32_t actual_crc, uint8_t status);

#endif
