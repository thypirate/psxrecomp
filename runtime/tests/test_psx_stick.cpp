#include "psx_stick.h"

#include <cstdio>

int main() {
    uint8_t x = 0, y = 0;
    psx_stick_to_dualshock(0, 0, 4096, 0, &x, &y);
    if (x != 0x80 || y != 0x80) return 1;

    psx_stick_to_dualshock(4095, 0, 4096, 0, &x, &y);
    if (x != 0x80 || y != 0x80) return 2;

    psx_stick_to_dualshock(-32768, 0, 4096, 0, &x, &y);
    if (x != 0x00 || y != 0x80) return 3;

    psx_stick_to_dualshock(32767, 0, 4096, 0, &x, &y);
    if (x != 0xFF || y != 0x80) return 4;

    psx_stick_to_dualshock(16384, 0, 4096, 0, &x, &y);
    if (x <= 0x80 || x >= 0xFF || y != 0x80) return 5;

    std::printf("stick mapping: center/left/right/partial pass (partial x=%u)\n",
                (unsigned)x);
    /* Full diagonal (radius 32767): a real DualShock's full swing reaches
     * near a corner (Beetle measured 0x00/0x05), so the vector magnitude in
     * DualShock units is at least a full axis (0x80), unlike a radius-1
     * circle (~0x25/0xDA, 90 units per axis). */
    psx_stick_to_dualshock(23170, -23170, 4096, 0, &x, &y);
    {
        const int dx = (int)x - 0x80, dy = (int)y - 0x80;
        if (x < 0xF0 || y > 0x10 || dx * dx + dy * dy < 0x80 * 0x80) return 6;
    }
    return 0;
}
