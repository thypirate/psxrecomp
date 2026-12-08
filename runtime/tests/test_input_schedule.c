#include "input_schedule.h"

#define CHECK(expr) do { \
    if (!(expr)) { fprintf(stderr, "line %d: %s\n", __LINE__, #expr); return 1; } \
} while (0)

int main(void)
{
    FILE *f = tmpfile();
    CHECK(f);
    fputs("# old lines still work\n"
          "0 BFFF # default hold\n"
          "3 0xFFFF 2 008 0x80 255 16 # lx ly rx ry\n"
          "5 FFEF 1\n"
          "7 FFFF 1 1 2 3 256\n", f);
    rewind(f);
    s_isched_count = 0;
    input_schedule_read(f);
    fclose(f);

    int steps;
    long long relative;
    unsigned applied;
    input_schedule_status(&steps, &relative, &applied);
    CHECK(steps == 3 && relative == -1 && applied == 0);
    CHECK(strstr(input_schedule_error(), "frame 7") != NULL);

    uint8_t axes[4];
    CHECK(input_schedule_next(0) == -1);
    CHECK(input_schedule_next(1) == 0xBFFF && !input_schedule_axes(axes));
    CHECK(input_schedule_next(1) == 0xBFFF);
    CHECK(input_schedule_next(1) == -1 && !input_schedule_axes(axes));
    for (int i = 0; i < 2; ++i) {
        CHECK(input_schedule_next(1) == 0xFFFF && input_schedule_axes(axes));
        CHECK(memcmp(axes, (uint8_t[]){8, 128, 255, 16}, 4) == 0);
    }
    CHECK(input_schedule_next(1) == 0xFFEF && !input_schedule_axes(axes));
    CHECK(input_schedule_next(1) == -1 && !input_schedule_axes(axes));
    CHECK(s_isched_analog_applied == 2);
    return 0;
}
