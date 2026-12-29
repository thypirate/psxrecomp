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

    /* Optional first-run rows when game.toml has no multi-disc roster yet.
     * Borrowed, in disc order; NULL/0 keeps the normal one-disc setup. */
    const RecompLauncherCDisc* disc_setup_roster;
    int disc_setup_roster_count;

    /* Optional script, relative to the project root, that validates and
     * records a disc set before Generate. The host calls it with -I, --disc1
     * and, when picked, --disc2. With no Disc 2 pick it first calls the same
     * command plus --find-disc2 and reads a DISC2=<path> output line. A missing
     * script leaves the normal one-disc Generate path unchanged. --prepare runs
     * the same step. */
    const char* disc_setup_script_relpath;

    /* Optional script log name under the project root (default:
     * "setup_discs.log") and output prefix used to extract its error line. */
    const char* disc_setup_log_name;
    const char* disc_setup_error_prefix;

    /* Optional Windows Yes/No prompt when Disc 2 cannot be found, and the
     * error shown when the player answers No. Other systems, and --prepare
     * everywhere, continue with Disc 1 only without a prompt. */
    const char* disc_setup_missing_prompt;
    const char* disc_setup_missing_title;
    const char* disc_setup_missing_error;

    /* A marker in the script's prefixed error line that identifies a wrong
     * Disc 2 dump, and the corresponding player error. The error is a printf
     * format with two %s slots: the Disc 2 file name, then the log path.
     * --prepare reports it as wrong-input (exit 3). */
    const char* disc_setup_wrong_dump_marker;
    const char* disc_setup_wrong_dump_error;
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
