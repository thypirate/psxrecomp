#pragma once

#ifdef __cplusplus
#include <cstdint>
#include <filesystem>

enum class PsxFileHashResult { Ok, OpenError, ReadError, Stopped };

// Hash the file's exact bytes, including an empty file. Publish out only on
// success. A path that is not a regular file (missing, a directory, a device)
// is an OpenError on every host. Host crypto accelerates the calculation;
// unavailable/failed native hashing restarts with the maintained portable
// implementation. `stop`, when given, is asked after each chunk (1 MiB); once it
// returns nonzero the result is Stopped.
PsxFileHashResult psx_sha256_file(const std::filesystem::path& path,
                                uint8_t out[32], int (*stop)(void) = nullptr);

extern "C" {
#else
#include <stdint.h>
#endif

/* The same for C callers: 1 = hashed, 0 = cannot open or read, -1 = stopped. */
int psx_sha256_file_c(const char* path, uint8_t out[32], int (*stop)(void));

#ifdef __cplusplus
}
#endif
