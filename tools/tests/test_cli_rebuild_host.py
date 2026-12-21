"""psxrecomp_cli.py rebuild: host portability and configure-flag precedence.

No cmake, compiler or game runs: configure/build are replaced by recorders, so
these cases pin what the CLI asks CMake for, and that the pre-build mtime clamp
works on hosts without lutimes (Windows CPython).
"""
import os
from pathlib import Path
import re
import sys
import tempfile
import time
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT), str(ROOT / 'tools')]
import psxrecomp_cli as cli  # noqa: E402


class ClampFutureMtimesTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        self.future = time.time() + 3600

    def tearDown(self):
        self.tmp.cleanup()

    def touch_future(self, rel):
        path = self.root / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text('x')
        os.utime(path, (self.future, self.future))
        return path

    def test_clamps_without_lutimes(self):
        # Windows CPython: os.utime is absent from supports_follow_symlinks and
        # follow_symlinks=False raises NotImplementedError, not OSError.
        log = self.touch_future('build-release.log')
        with mock.patch.object(cli, '_UTIME_NOFOLLOW', False):
            self.assertEqual(cli.clamp_future_mtimes(self.root), 1)
        self.assertLessEqual(log.stat().st_mtime, time.time())

    def test_skips_build_dir(self):
        self.touch_future('build-release/out.o')
        src = self.touch_future('src/a.c')
        self.assertEqual(
            cli.clamp_future_mtimes(self.root, skip=self.root / 'build-release'), 1)
        self.assertLessEqual(src.stat().st_mtime, time.time())

    def test_never_retimes_symlink_target_without_lutimes(self):
        outside = tempfile.TemporaryDirectory()
        self.addCleanup(outside.cleanup)
        target = Path(outside.name) / 'target.txt'
        target.write_text('x')
        os.utime(target, (self.future, self.future))
        try:
            os.symlink(target, self.root / 'link.txt')
        except (OSError, NotImplementedError):
            self.skipTest('symlinks unavailable on this host')
        with mock.patch.object(cli, '_UTIME_NOFOLLOW', False):
            self.assertEqual(cli.clamp_future_mtimes(self.root), 0)
        self.assertGreater(target.stat().st_mtime, time.time())


class RebuildConfigureFlagsTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        (self.root / 'game.toml').write_text('[game]\nid = "TEST-00001"\n')
        self.configures = []

    def tearDown(self):
        self.tmp.cleanup()

    def rebuild(self, extra, pgo=False):
        args = cli.build_parser().parse_args(
            ['rebuild', '--config', str(self.root / 'game.toml'),
             '--project-root', str(self.root), '--build-dir', 'build-x',
             *(['--force-pgo', '--disc', str(self.root / 'game.toml')] if pgo
               else ['--no-pgo']),
             *[f'--cmake-extra={e}' for e in extra]])
        exe = self.root / 'build-x' / 'psx-runtime.exe'

        def configure(root, build_dir, pgo, extra, progress):
            self.configures.append((pgo, list(extra)))

        with mock.patch.object(cli, 'activate_embedded_toolchain', return_value=True), \
             mock.patch.object(cli, '_cmake_configure', side_effect=configure), \
             mock.patch.object(cli, '_cmake_build'), \
             mock.patch.object(cli, 'run_pgo_train'), \
             mock.patch.object(cli, '_resolve_runtime_exe', return_value=(exe, '')), \
             mock.patch.object(cli, 'stage_overlay_toolchain_for_product'):
            self.assertEqual(cli.cmd_rebuild(args, mock.Mock()), cli.EXIT_OK)

    @staticmethod
    def debug_tools(extra):
        values = [e.split('=', 1)[1] for e in extra if e.startswith('-DPSX_DEBUG_TOOLS=')]
        return values[-1]  # CMake applies the last -D for a name

    def test_shipping_build_defaults_debug_tools_off(self):
        self.rebuild([])
        self.assertEqual([self.debug_tools(e) for _, e in self.configures], ['OFF'])

    def test_cmake_extra_overrides_debug_tools(self):
        self.rebuild(['-DPSX_DEBUG_TOOLS=ON'])
        self.assertEqual([self.debug_tools(e) for _, e in self.configures], ['ON'])

    def test_pgo_instrument_stage_keeps_debug_tools_on(self):
        # PGO training drives the debug server; a user OFF must not break it,
        # while the optimized stage still honours the user's choice.
        self.rebuild(['-DPSX_DEBUG_TOOLS=OFF'], pgo=True)
        self.assertEqual([(p, self.debug_tools(e)) for p, e in self.configures],
                         [('generate', 'ON'), ('use', 'OFF')])


class CmakeOptionsFileTest(unittest.TestCase):
    """rebuild --cmake-options-file: one flavor file for every build path."""

    FLAVOR = (
        '# The flavor of every player build.\n'
        '\n'
        '-DPSX_EXECUTION_PROFILE=ENHANCED\n'
        '   -DPSX_SDL_BACKEND=SDL3   \r\n'
        '#windows: -DPSX_COMMENTED=ON\n'
        'windows: -DPSX_RUNTIME_IPO=ON\n'
        'linux:-DPSX_LINUX_ONLY:BOOL=ON\n'
        'macos:   -DPSX_MAC_ONLY=1\n'
        '-DBUILD_TESTING=OFF\n'
    )

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        (self.root / 'game.toml').write_text('[game]\nid = "TEST-00001"\n')
        self.configures = []

    def tearDown(self):
        self.tmp.cleanup()

    def write(self, text, name='cmake_options.txt'):
        path = self.root / 'packaging' / 'kit' / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(text.encode('utf-8'))
        return path

    def read(self, text, platform):
        return cli.read_cmake_options_file(self.write(text), platform)

    def rebuild(self, *extra_args, pgo=False):
        args = cli.build_parser().parse_args(
            ['rebuild', '--config', str(self.root / 'game.toml'),
             '--project-root', str(self.root), '--build-dir', 'build-x',
             *(['--force-pgo', '--disc', str(self.root / 'game.toml')] if pgo
               else ['--no-pgo']),
             *extra_args])
        exe = self.root / 'build-x' / 'psx-runtime.exe'
        progress = mock.Mock()

        def configure(root, build_dir, pgo, extra, progress):
            self.configures.append((pgo, list(extra)))

        with mock.patch.object(cli, 'activate_embedded_toolchain', return_value=True), \
             mock.patch.object(cli, '_cmake_configure', side_effect=configure), \
             mock.patch.object(cli, '_cmake_build'), \
             mock.patch.object(cli, 'run_pgo_train'), \
             mock.patch.object(cli, '_resolve_runtime_exe', return_value=(exe, '')), \
             mock.patch.object(cli, 'stage_overlay_toolchain_for_product'):
            rc = cli.cmd_rebuild(args, progress)
        return rc, progress

    def test_comments_blank_lines_and_prefixes(self):
        common = ['-DPSX_EXECUTION_PROFILE=ENHANCED', '-DPSX_SDL_BACKEND=SDL3']
        self.assertEqual(self.read(self.FLAVOR, 'windows'),
                         common + ['-DPSX_RUNTIME_IPO=ON', '-DBUILD_TESTING=OFF'])
        self.assertEqual(self.read(self.FLAVOR, 'linux'),
                         common + ['-DPSX_LINUX_ONLY:BOOL=ON', '-DBUILD_TESTING=OFF'])
        self.assertEqual(self.read(self.FLAVOR, 'macos'),
                         common + ['-DPSX_MAC_ONLY=1', '-DBUILD_TESTING=OFF'])
        self.assertEqual(self.read(self.FLAVOR, ''), common + ['-DBUILD_TESTING=OFF'])

    def test_utf8_bom_is_ignored(self):
        self.assertEqual(self.read('\ufeff-DA=1\n', 'windows'), ['-DA=1'])

    def test_host_platform_names(self):
        for platform, expected in (('win32', 'windows'), ('darwin', 'macos'),
                                   ('linux', 'linux'), ('freebsd14', '')):
            with self.subTest(platform=platform), \
                 mock.patch.object(cli.sys, 'platform', platform):
                self.assertEqual(cli.host_cmake_options_platform(), expected)

    def test_malformed_lines_are_errors(self):
        cases = {
            'win: -DA=ON\n': "unknown platform prefix 'win'",
            'Windows: -DA=ON\n': "unknown platform prefix 'Windows'",
            'windows:\n': 'not a cmake option line',
            '-DA=ON -DB=ON\n': 'not a cmake option line',
            '-DA=ON # trailing comment\n': 'not a cmake option line',
            '-DA=\n': 'not a cmake option line',
            'DA=ON\n': 'not a cmake option line',
            '-G Ninja\n': 'not a cmake option line',
            '--cmake-extra=-DA=ON\n': 'not a cmake option line',
            '-D1A=ON\n': 'not a cmake option line',
            '-DA:bool=ON\n': 'not a cmake option line',
        }
        for text, message in cases.items():
            with self.subTest(text=text):
                with self.assertRaisesRegex(cli.CmakeOptionsFileError, re.escape(message)) as ctx:
                    self.read('-DOK=1\n' + text, 'windows')
                self.assertIn(':2:', str(ctx.exception))  # names the line

    def test_missing_or_optionless_file_is_an_error(self):
        with self.assertRaisesRegex(cli.CmakeOptionsFileError, 'cannot read'):
            cli.read_cmake_options_file(self.root / 'absent.txt', 'windows')
        with self.assertRaisesRegex(cli.CmakeOptionsFileError, 'holds no cmake options'):
            self.read('# only comments\n\n', 'windows')
        # Options only for another platform: a valid file, nothing applies here.
        self.assertEqual(self.read('macos: -DA=1\n', 'windows'), [])

    def test_file_options_come_before_cmake_extra(self):
        self.write('-DPSX_DEBUG_TOOLS=ON\n-DFLAVOR=FILE\nwindows: -DWIN=ON\nlinux: -DLIN=ON\n')
        rc, _ = self.rebuild('--cmake-extra=-DFLAVOR=CLI',
                             '--cmake-options-file', 'packaging/kit/cmake_options.txt',
                             '--cmake-options-platform', 'windows')
        self.assertEqual(rc, cli.EXIT_OK)
        (_, extra), = self.configures
        tail = extra[extra.index('-DPSX_DEBUG_TOOLS=OFF') + 1:]
        # The file overrides rebuild's shipping default; the command line overrides the file.
        self.assertEqual(tail, ['-DPSX_DEBUG_TOOLS=ON', '-DFLAVOR=FILE', '-DWIN=ON', '-DFLAVOR=CLI'])

    def test_same_configure_as_the_equivalent_cmake_extra(self):
        path = self.write(self.FLAVOR)
        for platform in cli.CMAKE_OPTIONS_PLATFORMS:
            for pgo in (False, True):
                with self.subTest(platform=platform, pgo=pgo):
                    self.configures = []
                    self.rebuild(f'--cmake-options-file={path}',
                                 f'--cmake-options-platform={platform}',
                                 '--cmake-extra=-DPSX_GAME_VERSION=1.2.3', pgo=pgo)
                    via_file = self.configures
                    self.configures = []
                    self.rebuild(*[f'--cmake-extra={o}'
                                   for o in cli.read_cmake_options_file(path, platform)],
                                 '--cmake-extra=-DPSX_GAME_VERSION=1.2.3', pgo=pgo)
                    self.assertEqual(via_file, self.configures)

    def test_default_platform_is_the_host(self):
        self.write('-DA=1\nwindows: -DW=1\nlinux: -DL=1\nmacos: -DM=1\n')
        for platform, want in (('windows', '-DW=1'), ('linux', '-DL=1'), ('macos', '-DM=1')):
            with self.subTest(platform=platform), \
                 mock.patch.object(cli, 'host_cmake_options_platform', return_value=platform):
                self.configures = []
                self.rebuild('--cmake-options-file=packaging/kit/cmake_options.txt')
                self.assertEqual(self.configures[0][1][-2:], ['-DA=1', want])

    def test_platform_none_keeps_only_unprefixed_lines(self):
        self.write('-DA=1\nwindows: -DW=1\n')
        self.rebuild('--cmake-options-file=packaging/kit/cmake_options.txt',
                     '--cmake-options-platform=none')
        self.assertEqual(self.configures[0][1][-1], '-DA=1')

    def test_files_apply_in_order(self):
        first = self.write('-DA=1\n-DB=1\n', 'first.txt')
        second = self.write('-DB=2\n', 'second.txt')
        self.rebuild(f'--cmake-options-file={first}', f'--cmake-options-file={second}')
        self.assertEqual(self.configures[0][1][-3:], ['-DA=1', '-DB=1', '-DB=2'])

    def test_bad_file_stops_before_configure(self):
        self.write('-DA=1\nnot an option\n')
        rc, progress = self.rebuild('--cmake-options-file=packaging/kit/cmake_options.txt')
        self.assertEqual(rc, cli.EXIT_USAGE)
        self.assertEqual(self.configures, [])
        message = progress.error.call_args.args[0]
        self.assertIn('cmake_options.txt:2: not a cmake option line', message)
        rc, _ = self.rebuild('--cmake-options-file=packaging/kit/missing.txt')
        self.assertEqual(rc, cli.EXIT_USAGE)
        self.assertEqual(self.configures, [])

    def test_unknown_platform_choice_is_a_usage_error(self):
        with self.assertRaises(SystemExit), \
             mock.patch('sys.stderr'):
            cli.build_parser().parse_args(
                ['rebuild', '--build-dir', 'b', '--cmake-options-platform', 'win32'])

    def test_pgo_train_takes_the_file_too(self):
        path = self.write('-DA=1\n')
        args = cli.build_parser().parse_args(
            ['pgo-train', '--build-dir', 'b', f'--cmake-options-file={path}',
             '--cmake-options-platform=linux'])
        self.assertEqual(args.cmake_options_file, [str(path)])
        self.assertEqual(args.cmake_options_platform, 'linux')


class EmitterHostToolsTest(unittest.TestCase):
    """A successful native-tools check must reach the emitter build on POSIX."""

    def build(self, platform, *, download=True, ensured=True):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            cmake = root / 'cmake'
            ninja = root / 'ninja'
            cmake.touch()
            ninja.touch()
            tools = {'cmake': cmake, 'ninja': ninja}
            with mock.patch.object(cli.sys, 'platform', platform), \
                 mock.patch.object(cli, 'activate_embedded_toolchain', return_value=False) as activate, \
                 mock.patch.object(cli, 'ensure_toolchain_for_rebuild', return_value=ensured) as ensure, \
                 mock.patch.object(cli, 'resolve_embedded_toolchain_bin', return_value=None), \
                 mock.patch.object(cli, 'recompiler_source_dir', return_value=ROOT / 'recompiler'), \
                 mock.patch.object(cli, 'find_psxrecomp_game', side_effect=FileNotFoundError), \
                 mock.patch.object(cli, '_which_tool', side_effect=tools.get), \
                 mock.patch.object(cli.subprocess, 'run', return_value=mock.Mock(
                     returncode=0, stdout='', stderr='')) as run:
                built = cli._build_recompiler_targets(
                    root, mock.Mock(), ('psxrecomp-game', 'psxrecomp-bios'),
                    download_toolchain=download, build_dir_override=root / 'build')
                self.assertEqual(built, root / 'build')
                self.assertEqual(run.call_count, 2)
                configure, compile = [call.args[0] for call in run.call_args_list]
                self.assertEqual(configure[0], str(cmake))
                self.assertIn(str(ROOT / 'recompiler'), configure)
                self.assertEqual(compile[0], str(cmake))
                for target in ('psxrecomp-game', 'psxrecomp-bios'):
                    self.assertIn(target, compile)
                if download:
                    ensure.assert_called_once_with(root, mock.ANY, download=True)
                else:
                    ensure.assert_not_called()
                return activate.call_count

    def test_successful_native_ensure_builds_emitters(self):
        for platform in ('linux', 'darwin'):
            with self.subTest(platform=platform):
                self.assertEqual(self.build(platform), 1)

    def test_explicit_no_download_keeps_system_tool_fallback(self):
        for platform in ('linux', 'darwin', 'win32'):
            with self.subTest(platform=platform):
                self.build(platform, download=False)

    def test_windows_successful_ensure_still_requires_usable_pack(self):
        with self.assertRaisesRegex(RuntimeError, 'bin/ is not usable'):
            self.build('win32')


class CmakeBuildToolTest(unittest.TestCase):
    """Build must run the cmake that configured the tree, never a PATH cmake.

    On Windows a PATH ``cmake`` is often MSYS2's, which rewrites the Windows
    build directory as ``/f/.../F:/...`` and fails.
    """

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.build = Path(self.tmp.name) / 'build-release'
        self.build.mkdir()
        self.configured = Path(self.tmp.name) / 'toolchain' / 'bin' / 'cmake.exe'
        self.configured.parent.mkdir(parents=True)
        self.configured.write_text('')

    def tearDown(self):
        self.tmp.cleanup()

    def build_cmd(self):
        calls = []

        def run(cmd, **_):
            calls.append(cmd)
            return mock.Mock(returncode=0, stdout='', stderr='')

        with mock.patch.object(cli.subprocess, 'run', side_effect=run):
            cli._cmake_build(self.build, 'psx-runtime', mock.Mock())
        return calls[0]

    def test_uses_cmake_command_from_cache(self):
        (self.build / 'CMakeCache.txt').write_text(
            'CMAKE_GENERATOR:INTERNAL=Ninja\n'
            f'CMAKE_COMMAND:INTERNAL={self.configured}\n')
        with mock.patch.object(cli, '_which_tool', return_value=Path('/msys/usr/bin/cmake')):
            self.assertEqual(self.build_cmd()[0], str(self.configured))

    def test_falls_back_to_path_without_cache(self):
        with mock.patch.object(cli, '_which_tool', return_value=Path('/usr/bin/cmake')):
            self.assertEqual(self.build_cmd()[0], str(Path('/usr/bin/cmake')))

    def test_stale_cache_entry_falls_back_to_path(self):
        (self.build / 'CMakeCache.txt').write_text(
            f'CMAKE_COMMAND:INTERNAL={self.configured.parent / "gone.exe"}\n')
        with mock.patch.object(cli, '_which_tool', return_value=Path('/usr/bin/cmake')):
            self.assertEqual(self.build_cmd()[0], str(Path('/usr/bin/cmake')))

    def test_no_cmake_anywhere_is_an_error(self):
        with mock.patch.object(cli, '_which_tool', return_value=None):
            with self.assertRaises(RuntimeError):
                cli._cmake_build(self.build, 'psx-runtime', mock.Mock())


if __name__ == '__main__':
    unittest.main()
