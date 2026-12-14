#!/usr/bin/env python3
"""Regression: tools/toolchain_pack.py keeps a toolchain pack that may be in use.

The setup host's deferred rebuild runs ``psxrecomp_cli.py ensure-toolchain``.
With a cached pack that ran ``register_toolchain_user_env`` and so
``_set_latest_pointer``, which removed a real ``latest`` folder with
``shutil.rmtree(ignore_errors=True)`` before it made the new pointer. On
Windows it looked for that ``latest`` in ~/.local/share/retcomm first, while
the C host installs into and hands over a pack from %LOCALAPPDATA%/retcomm.
So every Generate & rebuild replaced ~/.local/share/…/latest, a folder that
is not the host's, with the %LOCALAPPDATA% pack. A developer's pack there
(15,700 files, other shells and builds using it) was emptied down to the two
DLLs a running program held open, and the copy that should have followed
failed on the folder that was left.

This test runs the module on a made-up cache: every data, cache and home
folder it reads points inside the test's temporary folder, and the writers of
the user's PATH (registry, shell profiles) are replaced by recorders. The
cases:

  * on Windows the install root is %LOCALAPPDATA%/retcomm, as in the C host;
  * a cached pack handed over from %LOCALAPPDATA% leaves a real
    ~/.local/share/…/latest folder as it was;
  * a real ``latest`` folder in use is not removed when the pointer moves
    (on Windows with a file really held open), and an unused one is replaced
    only after the new pointer is there, with nothing left aside;
  * heal removes a ``latest`` link that points at nothing, and keeps a real
    ``latest`` folder, with or without a pack that passes its check;
  * an install over an installed tag in use keeps the installed pack;
  * with PSXRECOMP_TOOLCHAIN_READONLY=1 the pointer, heal, install and prune
    change nothing.

RegisterLatest runs the real registry writer against an in-memory
HKCU\\Environment: the user PATH and RETCOMM_TOOLCHAIN_DIR name ``latest``
when a versioned pack is handed over, an entry an earlier registration made
for a <tag>/bin of this pack is replaced, every other entry stays in its
place, and each value keeps its kind.
"""

from pathlib import Path
import importlib.util
import json
import os
import shutil
import sys
import tempfile
import unittest
import zipfile
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location("toolchain_pack", ROOT / "tools/toolchain_pack.py")
tp = importlib.util.module_from_spec(spec)
spec.loader.exec_module(tp)

WINDOWS = os.name == "nt"
CMAKE = "cmake.exe" if WINDOWS else "cmake"


def make_pack(root: Path, version: str, marker: str, files: int = 5) -> Path:
    """A pack whose cmake is not a program: every check of it fails."""
    (root / "bin").mkdir(parents=True, exist_ok=True)
    (root / "bin" / CMAKE).write_text("not a program\n", encoding="utf-8")
    (root / "retcomm-toolchain.json").write_text(
        json.dumps({"id": "cmake-clang-v1", "version": version}), encoding="utf-8")
    (root / marker).write_text(marker, encoding="utf-8")
    for i in range(files):
        (root / "bin" / f"lib{i}.dll").write_text("x" * 64, encoding="utf-8")
    return root


def tree(root: Path) -> list:
    if not root.exists():
        return []
    return sorted(str(p.relative_to(root)) for p in root.rglob("*") if p.is_file())


class KeepPack(unittest.TestCase):
    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp(prefix="tc-keep-pack-")).resolve()
        self.home = self.tmp / "home"
        self.local = self.tmp / "localappdata"
        self.home.mkdir()
        self.local.mkdir()
        env = {k: v for k, v in os.environ.items()
               if not k.startswith(("RETCOMM_", "PSXRECOMP_", "XDG_"))
               and k not in ("TOOLCHAIN_DIR", "BPE_TOOLCHAIN_DIR")}
        env.update(USERPROFILE=str(self.home), HOME=str(self.home),
                   LOCALAPPDATA=str(self.local))
        self.patches = [
            mock.patch.dict(os.environ, env, clear=True),
            # Never write the real user PATH, registry or shell profiles.
            mock.patch.object(tp, "_register_user_path_windows",
                              side_effect=lambda *a, **k: self.writes.append(a)),
            mock.patch.object(tp, "_register_user_path_unix",
                              side_effect=lambda *a, **k: self.writes.append(a)),
            mock.patch.object(tp.Path, "home", return_value=self.home),
        ]
        self.writes = []
        for p in self.patches:
            p.start()
        self.win_cache = self.local / "retcomm/toolchains/cmake-clang-v1"
        self.home_cache = self.home / ".local/share/retcomm/toolchains/cmake-clang-v1"

    def tearDown(self):
        for p in reversed(self.patches):
            p.stop()
        shutil.rmtree(self.tmp, ignore_errors=True)

    def no_aside_left(self, cache: Path):
        left = [p.name for p in cache.iterdir() if p.name.startswith(tp._ASIDE_PREFIX)]
        self.assertEqual(left, [], "a folder set aside was left behind")

    def test_windows_install_root_is_localappdata(self):
        with mock.patch.object(tp, "sys_platform_is_windows", return_value=True):
            self.assertEqual(tp.preferred_install_root(), self.win_cache)
            roots = tp.shared_cache_roots()
            self.assertLess(roots.index(self.win_cache), roots.index(self.home_cache))

    def test_handed_over_pack_leaves_home_latest(self):
        """The reported wipe: host hands over the %LOCALAPPDATA% pack."""
        home_latest = make_pack(self.home_cache / "latest", "1.0.14", "home.txt")
        before = tree(home_latest)
        host_pack = make_pack(self.win_cache / "1.0.14", "1.0.14", "host.txt")
        with mock.patch.object(tp, "sys_platform_is_windows", return_value=True):
            tp.register_toolchain_user_env(host_pack)
        self.assertEqual(tree(home_latest), before)
        self.assertTrue((self.win_cache / "latest" / "host.txt").is_file())
        self.assertEqual(len(self.writes), 1)

    def test_latest_in_use_is_kept(self):
        latest = make_pack(self.win_cache / "latest", "1.0.13", "old.txt")
        before = tree(latest)
        new = make_pack(self.win_cache / "1.0.14", "1.0.14", "new.txt")
        with mock.patch.object(tp, "_set_dir_aside", return_value=None):
            with self.assertRaises(OSError):
                tp._set_latest_pointer(self.win_cache, new)
        self.assertEqual(tree(latest), before)

    @unittest.skipUnless(WINDOWS, "an open file blocks a folder rename on Windows only")
    def test_latest_with_open_file_is_kept(self):
        latest = make_pack(self.win_cache / "latest", "1.0.13", "old.txt")
        before = tree(latest)
        new = make_pack(self.win_cache / "1.0.14", "1.0.14", "new.txt")
        with open(latest / "bin" / "lib0.dll", "rb"):
            with mock.patch.object(tp, "sys_platform_is_windows", return_value=True):
                result = tp.register_toolchain_user_env(new)
            self.assertEqual(tree(latest), before)
        self.assertEqual(result, new)   # falls back to the pack itself
        self.no_aside_left(self.win_cache)

    def test_unused_latest_is_replaced_after_pointer(self):
        latest = make_pack(self.win_cache / "latest", "1.0.13", "old.txt")
        new = make_pack(self.win_cache / "1.0.14", "1.0.14", "new.txt")
        out = tp._set_latest_pointer(self.win_cache, new)
        self.assertEqual(out, latest)
        self.assertTrue((latest / "new.txt").is_file())
        self.assertFalse((latest / "old.txt").exists())
        self.assertEqual(tree(new), tree(latest))
        self.no_aside_left(self.win_cache)

    def test_failed_pointer_puts_folder_back(self):
        latest = make_pack(self.win_cache / "latest", "1.0.13", "old.txt")
        before = tree(latest)
        new = make_pack(self.win_cache / "1.0.14", "1.0.14", "new.txt")
        with mock.patch.object(tp, "_make_dir_link", return_value=False), \
             mock.patch.object(tp.shutil, "copytree", side_effect=OSError("disk full")):
            with self.assertRaises(OSError):
                tp._set_latest_pointer(self.win_cache, new)
        self.assertEqual(tree(latest), before)
        self.no_aside_left(self.win_cache)

    def test_heal_keeps_real_folders_and_removes_dangling_link(self):
        with mock.patch.object(tp, "sys_platform_is_windows", return_value=True):
            # A real latest with a pack that fails its check: kept.
            failing = make_pack(self.win_cache / "latest", "1.0.14", "pack.txt")
            failing_before = tree(failing)
            # A real latest without a pack (a half-removed one): kept.
            half = self.home_cache / "latest" / "bin"
            half.mkdir(parents=True)
            (half / "libc++.dll").write_text("x", encoding="utf-8")
            # A latest link whose pack is gone: removed, only the link.
            legacy = self.local / "psxrecomp/toolchains/cmake-clang-v1"
            target = make_pack(legacy / "1.0.9", "1.0.9", "gone.txt")
            link = legacy / "latest"
            if not tp._make_dir_link(link, target):
                self.skipTest("cannot make a directory link here")
            keep_beside = make_pack(legacy / "keep", "1.0.9", "keep.txt")
            shutil.rmtree(target)
            tp.heal_broken_toolchain_pointers()
        self.assertEqual(tree(failing), failing_before)
        self.assertTrue((half / "libc++.dll").is_file())
        self.assertFalse(link.exists() or tp._is_link(link))
        self.assertTrue((keep_beside / "keep.txt").is_file())

    def zip_pack(self, version: str) -> Path:
        src = make_pack(self.tmp / "zipsrc" / "pack", version, "zipped.txt")
        z = self.tmp / f"cmake-clang-v1-{version}.zip"
        with zipfile.ZipFile(z, "w") as zf:
            for p in src.rglob("*"):
                if p.is_file():
                    zf.write(p, p.relative_to(src.parent))
        return z

    def test_install_over_tag_in_use_keeps_it(self):
        with mock.patch.object(tp, "sys_platform_is_windows", return_value=True):
            installed = make_pack(self.win_cache / "1.0.14", "1.0.14", "installed.txt")
            before = tree(installed)
            z = self.zip_pack("1.0.14")
            with mock.patch.object(tp, "_set_dir_aside", return_value=None):
                root = tp.install_from_zip(z)
        self.assertEqual(root, installed)
        self.assertEqual(tree(installed), before)
        self.assertFalse((self.win_cache / ".staging-offline").exists())

    def test_readonly_changes_nothing(self):
        with mock.patch.object(tp, "sys_platform_is_windows", return_value=True), \
             mock.patch.dict(os.environ, {"PSXRECOMP_TOOLCHAIN_READONLY": "1"}):
            latest = make_pack(self.win_cache / "latest", "1.0.13", "old.txt")
            old = make_pack(self.win_cache / "1.0.13", "1.0.13", "old-tag.txt")
            new = make_pack(self.win_cache / "1.0.14", "1.0.14", "new.txt")
            snapshot = tree(self.win_cache)
            tp.register_toolchain_user_env(new)
            tp.heal_broken_toolchain_pointers()
            self.assertEqual(tp.prune_old_toolchain_tags(new), 0)
            with self.assertRaises(RuntimeError):
                tp.install_from_zip(self.zip_pack("1.0.15"))
            self.assertEqual(tree(self.win_cache), snapshot)
            self.assertTrue(old.is_dir() and latest.is_dir())
        self.assertEqual(self.writes, [])


REG_SZ, REG_EXPAND_SZ = 1, 2   # the values of winreg's constants


class FakeWinreg:
    """HKCU\\Environment in memory; SetValueEx calls are recorded."""

    HKEY_CURRENT_USER = object()
    KEY_READ, KEY_SET_VALUE = 0x20019, 0x0002
    REG_SZ, REG_EXPAND_SZ = REG_SZ, REG_EXPAND_SZ

    def __init__(self, values):
        self.values = dict(values)   # name -> (value, kind)
        self.sets = []

    class _Key:
        def __enter__(self):
            return self

        def __exit__(self, *exc):
            return False

    def OpenKey(self, root, sub, reserved=0, access=0):
        assert root is self.HKEY_CURRENT_USER and sub == "Environment"
        return self._Key()

    def QueryValueEx(self, key, name):
        if name not in self.values:
            raise FileNotFoundError(name)
        return self.values[name]

    def SetValueEx(self, key, name, reserved, kind, value):
        self.sets.append((name, kind, value))
        self.values[name] = (value, kind)


class RegisterLatest(unittest.TestCase):
    """The user-level registration names ``latest``, never a <tag> folder.

    The setup host's project stamp names …/cmake-clang-v1/<tag>/bin, so the
    deferred rebuild's ``ensure-toolchain`` hands the versioned folder to
    register_toolchain_user_env while ``latest`` is a junction to it. The
    registration then wrote HKCU RETCOMM_TOOLCHAIN_DIR = …/<tag> and added a
    second user PATH entry …/<tag>/bin beside …/latest/bin. Here the real
    _register_user_path_windows runs against an in-memory registry.
    """

    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp(prefix="tc-register-latest-")).resolve()
        self.home = self.tmp / "home"
        self.local = self.tmp / "localappdata"
        self.home.mkdir()
        self.local.mkdir()
        env = {k: v for k, v in os.environ.items()
               if not k.startswith(("RETCOMM_", "PSXRECOMP_", "XDG_"))
               and k not in ("TOOLCHAIN_DIR", "BPE_TOOLCHAIN_DIR")}
        env.update(USERPROFILE=str(self.home), HOME=str(self.home),
                   LOCALAPPDATA=str(self.local))
        self.cache = self.local / "retcomm" / "toolchains" / "cmake-clang-v1"
        self.latest_bin = str(self.cache / "latest" / "bin")
        self.tag_bin = str(self.cache / "1.0.14" / "bin")
        self.reg = FakeWinreg({})
        self.broadcasts = []
        self.patches = [
            mock.patch.dict(os.environ, env, clear=True),
            mock.patch.dict(sys.modules, {"winreg": self.reg}),
            mock.patch.object(tp, "sys_platform_is_windows", return_value=True),
            mock.patch.object(tp, "_broadcast_environment_change",
                              side_effect=lambda: self.broadcasts.append(1)),
            mock.patch.object(tp, "_register_user_path_unix",
                              side_effect=AssertionError("unix writer on Windows")),
            mock.patch.object(tp, "activate_toolchain_bin", return_value=None),
            mock.patch.object(tp.Path, "home", return_value=self.home),
        ]
        for p in self.patches:
            p.start()
        self.pack = make_pack(self.cache / "1.0.14", "1.0.14", "pack.txt")

    def tearDown(self):
        for p in reversed(self.patches):
            p.stop()
        shutil.rmtree(self.tmp, ignore_errors=True)

    def link_latest(self):
        if not tp._make_dir_link(self.cache / "latest", self.pack):
            self.skipTest("cannot make a directory link here")

    def path_entries(self):
        return self.reg.values["Path"][0].split(";")

    def test_versioned_start_pack_registers_latest(self):
        """The reported case: latest is a junction to the folder handed over."""
        self.link_latest()
        self.reg.values["Path"] = ("C:\\Windows\\a;" + self.latest_bin, REG_EXPAND_SZ)
        self.reg.values["RETCOMM_TOOLCHAIN_DIR"] = (str(self.cache / "latest"), REG_SZ)
        tp.register_toolchain_user_env(self.pack)
        self.assertEqual(self.reg.sets, [], "nothing to change, nothing written")
        self.assertEqual(self.path_entries(), ["C:\\Windows\\a", self.latest_bin])
        self.assertEqual(self.reg.values["RETCOMM_TOOLCHAIN_DIR"],
                         (str(self.cache / "latest"), REG_SZ))
        self.assertEqual(self.broadcasts, [])

    def test_first_registration_names_latest(self):
        """No latest yet, empty registry: the pointer is made and named."""
        tp.register_toolchain_user_env(self.pack)
        self.assertTrue(tp.pack_root_looks_usable(self.cache / "latest"))
        self.assertEqual(self.path_entries(), [self.latest_bin])
        self.assertEqual(self.reg.values["RETCOMM_TOOLCHAIN_DIR"],
                         (str(self.cache / "latest"), REG_EXPAND_SZ))
        self.assertNotIn("1.0.14", " ".join(v for _, _, v in self.reg.sets))
        self.assertEqual(self.broadcasts, [1])

    def test_existing_versioned_entry_is_replaced(self):
        """What the bug left: <tag>/bin beside latest/bin, RETCOMM at <tag>."""
        self.link_latest()
        self.reg.values["Path"] = (
            "C:\\Windows\\a;" + self.latest_bin + ";C:\\b;" + self.tag_bin, REG_EXPAND_SZ)
        self.reg.values["RETCOMM_TOOLCHAIN_DIR"] = (str(self.pack), REG_SZ)
        tp.register_toolchain_user_env(self.pack)
        self.assertEqual(self.path_entries(), ["C:\\Windows\\a", self.latest_bin, "C:\\b"])
        self.assertEqual(self.reg.values["RETCOMM_TOOLCHAIN_DIR"],
                         (str(self.cache / "latest"), REG_SZ))
        # Only the <tag> entry: latest/bin takes its place when it was missing,
        # and an entry written with %LOCALAPPDATA% or / is the same entry.
        self.reg.values["Path"] = (
            "C:\\a;%LOCALAPPDATA%\\retcomm\\toolchains\\cmake-clang-v1\\1.0.13\\bin\\;"
            "C:\\b;" + self.tag_bin.replace("\\", "/").upper(), REG_EXPAND_SZ)
        tp.register_toolchain_user_env(self.pack)
        self.assertEqual(self.path_entries(), ["C:\\a", self.latest_bin, "C:\\b"])
        # Run again: nothing more is written.
        before = list(self.reg.sets)
        tp.register_toolchain_user_env(self.pack)
        self.assertEqual(self.reg.sets, before)

    def test_unrelated_entries_kept_in_order(self):
        self.link_latest()
        others = [
            "%SystemRoot%\\system32",
            "C:\\Tools\\trailing\\",
            # The same flavor outside the retcomm cache: not this registration's.
            "D:\\toolchains\\cmake-clang-v1\\1.0.14\\bin",
            # Another flavor under the retcomm cache.
            str(self.local / "retcomm" / "toolchains" / "other-v2" / "1.0" / "bin"),
            # Not a bin folder of a tag.
            str(self.cache / "1.0.14" / "python"),
            str(self.cache / "1.0.14"),
            # The legacy psxrecomp cache.
            str(self.local / "psxrecomp" / "toolchains" / "cmake-clang-v1" / "1.0.9" / "bin"),
            str(self.home / ".local" / "share" / "retcomm" / "toolchains" /
                "cmake-clang-v1" / "latest" / "bin"),
        ]
        stale = str(self.home / ".local" / "share" / "retcomm" / "toolchains" /
                    "cmake-clang-v1" / "1.0.12" / "bin")
        raw = ";".join(others[:3] + [stale] + others[3:])
        self.reg.values["Path"] = (raw, REG_EXPAND_SZ)
        tp.register_toolchain_user_env(self.pack)
        self.assertEqual(self.path_entries(), others[:3] + [self.latest_bin] + others[3:])

    def test_value_kind_is_kept(self):
        self.link_latest()
        self.reg.values["Path"] = ("C:\\a;" + self.tag_bin, REG_EXPAND_SZ)
        tp.register_toolchain_user_env(self.pack)
        self.assertEqual([k for n, k, _ in self.reg.sets if n == "Path"], [REG_EXPAND_SZ])
        self.assertEqual(self.reg.values["Path"][1], REG_EXPAND_SZ)
        # A REG_SZ Path stays REG_SZ.
        self.reg.values["Path"] = ("C:\\a;" + self.tag_bin, REG_SZ)
        tp.register_toolchain_user_env(self.pack)
        self.assertEqual(self.reg.values["Path"], ("C:\\a;" + self.latest_bin, REG_SZ))

    def test_readonly_writes_nothing(self):
        self.link_latest()
        self.reg.values["Path"] = ("C:\\a;" + self.tag_bin, REG_EXPAND_SZ)
        with mock.patch.dict(os.environ, {"PSXRECOMP_TOOLCHAIN_READONLY": "1"}):
            tp.register_toolchain_user_env(self.pack)
        self.assertEqual(self.reg.sets, [])
        self.assertEqual(self.broadcasts, [])


if __name__ == "__main__":
    unittest.main()
