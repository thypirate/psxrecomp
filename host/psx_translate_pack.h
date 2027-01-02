/* Translation pack mode of the setup host (included by psxrecomp_codegen_host.c only).
 *
 * A translation pack (psx-port-common, kit/build_translate_pack.py) holds the program as compiled parts without any
 * game code, a compiler and a Python. Its root holds this setup program, engine/pack.json, translate_game.py and
 * python/. When those lie beside the running exe, the wizard has one job instead of toolchain + generate + rebuild:
 * run translate_game.py on the player's disc (JSON progress, like the CLI), then start game/<exe>. Later starts go
 * straight to the game. The BIOS is no part of it: the finished game offers that in its own launcher.
 *
 * The job runs in a Windows job object, so Cancel, a closed window and a crash all end the compilers too. Packs exist
 * for Windows only; elsewhere pack_detect() says no.
 */
#ifndef PSX_TRANSLATE_PACK_H
#define PSX_TRANSLATE_PACK_H

#if defined(_WIN32) && defined(RECOMP_LAUNCHER_HAS_PREPARE_CANCEL)

static int g_pack_on;
static volatile LONG g_pack_stop;

/* Is this a pack? Then the paths of the normal setup name its folders: root, game/ and game/<exe>. */
static int pack_detect(const PsxrecompCodegenHostConfig* cfg) {
    char root[1024], path[1100];
    static const char* const need[] = {"engine\\pack.json", "translate_game.py", "python\\python.exe"};
    size_t i;
    g_pack_on = 0;
    if (!cfg || !cfg->exe_basename || !resolve_host_exe_dir(root, sizeof(root)))
        return 0;
    for (i = 0; i < sizeof(need) / sizeof(need[0]); ++i)
        if (!join_path(path, sizeof(path), root, need[i]) || !path_is_file(path))
            return 0;
    g_cfg = cfg;
    snprintf(g_display, sizeof(g_display), "%s", cfg_or(cfg->display_name, "Game"));
    snprintf(g_project_root, sizeof(g_project_root), "%s", root);
    snprintf(path, sizeof(path), "%s.exe", cfg->exe_basename);
    if (!join_path(g_build_dir, sizeof(g_build_dir), root, "game") ||
        !join_path(g_exe_path, sizeof(g_exe_path), g_build_dir, path))
        return 0;
    g_pack_on = 1;
    return 1;
}

/* The finished game is there and comes from this version of the pack. The translator puts the exe there last. */
static int pack_is_built(void) {
    char path[1200], have[64], want[64];
    if (!path_is_file(g_exe_path))
        return 0;
    if (join_path(path, sizeof(path), g_project_root, "psx_game_version.txt") &&
        read_first_line(path, want, sizeof(want)) &&
        join_path(path, sizeof(path), g_build_dir, "psx_game_version.txt") &&
        read_first_line(path, have, sizeof(have)))
        return strcmp(have, want) == 0;
    return 1;
}

static HANDLE pack_job(void) {
    if (!g_cli_job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit;
        memset(&limit, 0, sizeof(limit));
        limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        g_cli_job = CreateJobObjectA(NULL, NULL);
        if (g_cli_job)
            SetInformationJobObject(g_cli_job, JobObjectExtendedLimitInformation, &limit, sizeof(limit));
    }
    return g_cli_job;
}

/* UI thread. The flag covers a child that is just being started (run_cli_win reads it before the child runs). */
static void pack_cancel(void) {
    InterlockedExchange(&g_pack_stop, 1);
    if (g_cli_job)
        TerminateJobObject(g_cli_job, 1);
}

static int pack_translate(const char* source_path, char* out_path, size_t out_cap, char* err_msg, size_t err_cap,
                          RecompLauncherCPrepareProgressFn on_progress, void* progress_ctx) {
    char disc[1100], cmdline[4096];
    int ok, hide = g_hide_child_windows;
    InterlockedExchange(&g_pack_stop, 0);
    if (!source_path || !source_path[0] || !absolutize_existing_file(disc, sizeof(disc), source_path)) {
        snprintf(err_msg, err_cap, "That disc file was not found.");
        return 0;
    }
    snprintf(cmdline, sizeof(cmdline),
             "\"%s\\python\\python.exe\" \"%s\\translate_game.py\" --disc \"%s\" --json-progress", g_project_root,
             g_project_root, disc);
    pack_job();
    g_hide_child_windows = 1;
    g_cli_stop = &g_pack_stop;
    ok = run_cli_win(cmdline, on_progress, progress_ctx, err_msg, err_cap, "");
    g_cli_stop = NULL;
    g_hide_child_windows = hide;
    if (!ok && g_pack_stop) {
        snprintf(err_msg, err_cap, "Stopped. The finished part is kept: the next try goes on from there.");
        return 0;
    }
    if (ok && !path_is_file(g_exe_path)) {
        snprintf(err_msg, err_cap, "The translation ended, but the game is missing: %s", g_exe_path);
        return 0;
    }
    if (ok)
        snprintf(out_path, out_cap, "%s", source_path);
    return ok;
}

/* The wizard's "rebuild" step: nothing left to build, it only names the game to start. */
static int pack_name_game(const char* disc_path, char* out_exe_path, size_t out_cap, char* err_msg, size_t err_cap,
                          RecompLauncherCPrepareProgressFn on_progress, void* progress_ctx) {
    (void)disc_path; (void)err_msg; (void)err_cap; (void)on_progress; (void)progress_ctx;
    snprintf(out_exe_path, out_cap, "%s", g_exe_path);
    return 1;
}

static void pack_apply(RecompLauncherCGameInfo* gi) {
    gi->setup_wizard_supported = 1;
    gi->needs_setup = 1;
    gi->prepare_required_before_continue = 1;
    gi->prepare_without_bios = 1;
    gi->prepare_use_selected_rom = 1;
    gi->prepare_with_progress = pack_translate;
    gi->prepare_cancel = pack_cancel;
    gi->prepare_section_title = "Translate the game code";
    gi->prepare_disc_label = "Translate and play";
    gi->prepare_disc_note = "Translates the game code on your own disc for this PC. This happens once and takes a few "
                            "minutes. It needs no internet connection and no other tools.";
    gi->prepare_wait_note = "This happens once. Later starts go straight to the game.";
    gi->prepare_busy_status = "Checking the download…";
    gi->prepare_success_status = "The game is ready.";
    gi->rebuild_with_progress = pack_name_game;
    gi->rebuild_after_prepare = 1;
    gi->relaunch_after_rebuild = 1;
    gi->rebuild_busy_status = "Starting the game…";
    gi->rebuild_success_status = "Starting the game…";
}

#if !defined(PSX_HAS_GAME_DISPATCH)
/* --prepare in a pack: the same contract as host_prepare_cli_or_return. Does not return. */
static void pack_prepare_cli(const char* disc, const char* bios, const char* input_id) {
    char err[1024], out_path[1100], abs_bios[1100];
    PrepareSpan span = {0.0f, 1.0f, 0.0f};
    abs_bios[0] = '\0';
    if (bios && bios[0] && !absolutize_existing_file(abs_bios, sizeof(abs_bios), bios))
        prepare_fail(2, "The BIOS file given with --bios was not found.");
    if (!pack_is_built()) {
        if (!disc || !disc[0])
            prepare_fail(2, "No disc given. Pass --disc=<your .cue>.");
        if (!pack_translate(disc, out_path, sizeof(out_path), err, sizeof(err), prepare_progress, &span)) {
            if (g_cli_exit == 3) {
                printf("wrong-input %s ", input_id);
                prepare_line(NULL, 0.0f, err);
                exit(3);
            }
            prepare_fail(1, err);
        }
        if (absolutize_existing_file(out_path, sizeof(out_path), disc))
            write_sidecar_near_exe(g_exe_path, "disc.cfg", out_path);
    }
    if (abs_bios[0])
        write_sidecar_near_exe(g_exe_path, "bios.cfg", abs_bios);
    prepare_line("progress", 1.0f, "Built");
    exit(0);
}
#endif

#else /* no packs here */

static const int g_pack_on = 0;
static int pack_detect(const PsxrecompCodegenHostConfig* cfg) { (void)cfg; return 0; }
static int pack_is_built(void) { return 0; }
static void pack_apply(RecompLauncherCGameInfo* gi) { (void)gi; }
#if !defined(PSX_HAS_GAME_DISPATCH)
static void pack_prepare_cli(const char* disc, const char* bios, const char* input_id) {
    (void)disc; (void)bios; (void)input_id;
}
#endif

#endif
#endif /* PSX_TRANSLATE_PACK_H */
