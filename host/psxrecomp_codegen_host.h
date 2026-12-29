/* Portable recomp-ui setup host: disc → generate → cmake/PGO rebuild → relaunch.
 *
 * Games compile psxrecomp_codegen_host.c, fill PsxrecompCodegenHostConfig,
 * and call psxrecomp_codegen_host_apply() when building RecompLauncherCGameInfo.
 *
 * Requires recomp_launcher.h on the include path (recomp-ui submodule).
 */
#ifndef PSXRECOMP_CODEGEN_HOST_H
#define PSXRECOMP_CODEGEN_HOST_H

#include "recomp_launcher.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct PsxrecompCodegenHostConfig {
    const char* display_name;

    /* Env vars (optional). Defaults: PSXRECOMP_PROJECT_ROOT / PSXRECOMP_BUILD_DIR /
     * PSXRECOMP_FORCE_SETUP when NULL. */
    const char* project_root_env;
    const char* build_dir_env;
    const char* force_setup_env;

    /* Paths relative to project root. NULL → defaults below. */
    const char* psxrecomp_cli_relpath; /* default: psxrecomp/psxrecomp_cli.py */
    const char* seed_cfg_relpath;      /* default: game.toml (root probe) */
    const char* game_toml_relpath;     /* default: game.toml */
    const char* gen_marker_relpath;    /* default: generated/SLUS_011.89_dispatch.c */
    const char* build_dir_name;        /* default: build */

    /* CMake / binary identity (required for auto-rebuild). */
    const char* cmake_target;  /* e.g. psx-runtime */
    const char* exe_basename;  /* no .exe */

    /* Optional UI copy overrides (NULL → generic defaults). */
    const char* prepare_note;
    const char* prepare_note_windows;
    const char* prepare_note_no_cmake;

    /* Optional NULL-terminated list of CMake cache arguments (e.g.
     * "-DMY_FLAVOR=ON") that every rebuild passes as --cmake-extra, so the
     * product the wizard builds has the title's shipped flavor. NULL → none. */
    const char* const* rebuild_cmake_extra;

    /* Optional options file relative to the project root (e.g.
     * "packaging/kit/cmake_options.txt") that every rebuild passes as
     * --cmake-options-file, so the wizard reads the same flavor file as the
     * kit scripts (see `psxrecomp_cli.py rebuild --help`). Its options go
     * before rebuild_cmake_extra's. NULL → none. */
    const char* rebuild_cmake_options_file;

    /* Optional, for a title with more discs than the one generate reads.
     * --prepare calls it when the build tools are ready (RETCOMM_PYTHON names
     * the Python) and before generate, with the absolute path of --disc, so
     * the title can find, check and record the other discs in game.toml. The
     * wizard does not call it: there a title wraps prepare_with_progress. It
     * must not ask anything. Returns 1 to go on, -1 for a disc the player has
     * to replace (reported as wrong-input, exit 3), 0 for any other failure
     * (exit 1); err_msg holds the reason. NULL → none. */
    int (*prepare_discs)(const char* disc_path, char* err_msg, size_t err_cap,
                         RecompLauncherCPrepareProgressFn on_progress,
                         void* progress_ctx);
} PsxrecompCodegenHostConfig;

void psxrecomp_codegen_host_apply(RecompLauncherCGameInfo* gi,
                                  const PsxrecompCodegenHostConfig* cfg);

int psxrecomp_codegen_host_sources_missing(
    const PsxrecompCodegenHostConfig* cfg);

void psxrecomp_codegen_host_relaunch_or_exit(const char* disc_path);

/* Setup-host only (no PSX_HAS_GAME_DISPATCH): if generated/ is present and
 * build-<dir>/<exe> exists, exec that binary (product tree with bios/, mods/,
 * assets/, settings) and do not return. Full builds are a no-op.
 * Skip with PSXRECOMP_NO_FORWARD=1 or the title force-setup env (=1). */
void psxrecomp_codegen_host_forward_if_built(
    const PsxrecompCodegenHostConfig* cfg, int argc, char** argv);

#ifdef __cplusplus
}
#endif

#endif /* PSXRECOMP_CODEGEN_HOST_H */
