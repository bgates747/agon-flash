/* R06 bindings come from the retained production ROM and matching link map.
 * Verify that ROM before reading its private globals. Access is read-only.
 * MOS owns all VDU traffic and callback registration.
 */
#include <stdbool.h>
#include <stdint.h>

#define EMOS_ID ((const volatile char *)0x1f571UL)
#define EMOS_VECTOR (*(const volatile uint24_t *)0xbc38eUL)
#define EMOS_BACKEND (*(const volatile uint8_t *)0xbcb25UL)

bool ota_emos_compatible(void)
{
    static const char production_emos[] = "agon-emos-eirene-r06-b2026-11-18-02-44-46Z";
    for (unsigned i = 0; i < sizeof production_emos; ++i)
        if (EMOS_ID[i] != production_emos[i]) return false;
    return EMOS_BACKEND == 0 && EMOS_VECTOR == 0;
}
