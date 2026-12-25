/* Pack loading, exact matching and load on demand of gpu_hd_stills.c. */
#include "gpu_hd_stills.h"
#include "psx_sdl.h"
#define STB_IMAGE_IMPLEMENTATION
#include "../third_party/stb_image.h"
#include "../src/png_write.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

static unsigned failures;
static void check(bool ok, const char *why) {
    if (!ok) { std::cerr << why << '\n'; ++failures; }
}
static uint64_t fnv(const std::vector<uint16_t> &px) {
    uint64_t h = 0xcbf29ce484222325ull;
    for (uint16_t p : px) {
        h = (h ^ (p & 0xFFu)) * 0x100000001b3ull;
        h = (h ^ ((p >> 8) & 0x7Fu)) * 0x100000001b3ull;
    }
    return h;
}

int main() {
    namespace fs = std::filesystem;
    const auto root = fs::temp_directory_path() / ("psx-hd-stills-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(root);
#ifdef _WIN32
    _putenv_s("PSX_HD_STILLS_DIR", root.string().c_str());
#else
    setenv("PSX_HD_STILLS_DIR", root.string().c_str(), 1);
#endif
    constexpr int W = 16, H = 8;
    auto picture = [&](int n) {
        std::vector<uint16_t> px(W * H);
        for (int i = 0; i < W * H; i++) px[i] = uint16_t((i * 37 + n * 1001) & 0x7FFF);
        return px;
    };
    {
        std::ofstream index(root / "index.txt");
        index << "# comment\nnot a line\n";
        char line[128];
        for (int n = 0; n < 3; n++) {
            std::vector<uint8_t> rgba(W * 2 * H * 2 * 4, uint8_t(50 + n));
            const std::string name = std::to_string(n) + ".png";
            FILE *f = std::fopen((root / name).string().c_str(), "wb");
            check(f && png_write_rgba(f, rgba.data(), W * 2, H * 2), "write picture");
            if (f) std::fclose(f);
            std::snprintf(line, sizeof line, "%016llx %d %d %s\r\n", (unsigned long long)fnv(picture(n)), W, H, name.c_str());
            index << line;
        }
        std::snprintf(line, sizeof line, "%016llx %d %d missing.png\n", (unsigned long long)fnv(picture(3)), W, H);
        index << line;
        std::snprintf(line, sizeof line, "%016llx %d %d ../0.png\n", (unsigned long long)fnv(picture(4)), W, H);
        index << line;
    }
    gpu_hd_stills_init();
    for (int n = 0; n < 3; n++) {
        auto px = picture(n);
        check(gpu_hd_stills_match(px.data(), W, W, H) == n, "exact pixels match their entry");
        px[5] |= 0x8000;
        check(gpu_hd_stills_match(px.data(), W, W, H) == n, "the mask bit is ignored");
        px[5] ^= 1;
        check(gpu_hd_stills_match(px.data(), W, W, H) == -1, "one changed pixel does not match");
        HdStillImage im{};
        check(gpu_hd_stills_acquire(n, &im) && im.w == W * 2 && im.h == H * 2 && im.native_w == W &&
              im.native_h == H && im.rgba[0] == 50 + n, "acquire returns the right picture");
        gpu_hd_stills_release(n);
    }
    check(gpu_hd_stills_match(picture(0).data(), W, W, H - 1) == -1, "another size does not match");
    check(gpu_hd_stills_match(picture(4).data(), W, W, H) == -1, "a path outside the pack is refused");
    HdStillImage im{};
    check(!gpu_hd_stills_acquire(3, &im), "a missing file is not drawn");
    check(!gpu_hd_stills_acquire(-1, &im) && !gpu_hd_stills_acquire(99, &im), "bad entries are refused");

    std::vector<uint16_t> vram(1024 * 512);
    const auto px = picture(1);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) vram[size_t(240 + y) * 1024 + x] = px[size_t(y) * W + x];
    int next = 0, x = -1, y = -1;
    check(gpu_hd_stills_match_vram(vram.data(), 0, &next, &x, &y) == 1 && x == 0 && y == 240, "found in restored VRAM");
    check(gpu_hd_stills_match_vram(vram.data(), next, &next, &x, &y) == -1, "found only once");

    gpu_hd_stills_shutdown();
    check(gpu_hd_stills_match(px.data(), W, W, H) == -1, "nothing matches after shutdown");
    gpu_hd_stills_init();
    check(gpu_hd_stills_match(px.data(), W, W, H) == 1, "the pack loads again");
    gpu_hd_stills_shutdown();
    std::error_code ec;
    fs::remove_all(root, ec);
    if (!failures) std::cout << "gpu_hd_stills: ok\n";
    return failures ? 1 : 0;
}
