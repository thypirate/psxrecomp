#include "psx_stick.h"

#include <math.h>

static int clamp_axis_setting(int value)
{
    if (value < 0)
        return 0;
    if (value > 32767)
        return 32767;
    return value;
}

static uint8_t signed_axis_to_byte(int value)
{
    int byte = (value + 32768) >> 8;
    if (byte < 0)
        byte = 0;
    if (byte > 255)
        byte = 255;
    return (uint8_t)byte;
}

/* A DualShock stick's full swing is wider than one axis: its pots reach the
 * byte limits before the circular gate does, so a full diagonal push reads
 * near a corner of the byte square. Beetle PSX (input.c, DUALSHOCK_RADIUS_Q16)
 * measures (0x00, 0x05) on a real DualShock's left stick at full diagonal:
 * radius sqrt(0x80^2 + 0x7B^2) / 0x80 = 1.387 axis full scales. DuckStation's
 * AnalogSensitivity default (1.33, "130% to 140% for recent controllers, e.g.
 * DualShock 4, Xbox One Controller") models the same range. A host stick is
 * a circle of radius 1, so full travel maps to this radius and each axis
 * then clips at the byte limit, as the pots do. */
#define PSX_DUALSHOCK_FULL_SWING 1.38687

void psx_stick_to_dualshock(int16_t x, int16_t y,
                            int deadzone, int anti_deadzone,
                            uint8_t *out_x, uint8_t *out_y)
{
    const double raw_x = (double)x;
    const double raw_y = (double)y;
    const double magnitude = sqrt(raw_x * raw_x + raw_y * raw_y);
    double source_magnitude;
    double travel;
    double output_magnitude;
    double scale;
    int scaled_x;
    int scaled_y;

    deadzone = clamp_axis_setting(deadzone);
    anti_deadzone = clamp_axis_setting(anti_deadzone);

    if (deadzone == 32767 ||
        magnitude <= (double)deadzone || magnitude <= 0.0) {
        *out_x = 0x80;
        *out_y = 0x80;
        return;
    }

    source_magnitude = magnitude > 32767.0 ? 32767.0 : magnitude;
    travel = (source_magnitude - (double)deadzone) /
             (32767.0 - (double)deadzone);
    if (travel < 0.0)
        travel = 0.0;
    if (travel > 1.0)
        travel = 1.0;

    output_magnitude = (double)anti_deadzone +
                       travel * (PSX_DUALSHOCK_FULL_SWING * 32767.0 -
                                 (double)anti_deadzone);
    scale = output_magnitude / magnitude;
    scaled_x = (int)lround(raw_x * scale);
    scaled_y = (int)lround(raw_y * scale);

    if (scaled_x < -32768)
        scaled_x = -32768;
    if (scaled_x > 32767)
        scaled_x = 32767;
    if (scaled_y < -32768)
        scaled_y = -32768;
    if (scaled_y > 32767)
        scaled_y = 32767;

    *out_x = signed_axis_to_byte(scaled_x);
    *out_y = signed_axis_to_byte(scaled_y);
}
