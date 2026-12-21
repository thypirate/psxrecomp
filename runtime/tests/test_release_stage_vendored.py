#!/usr/bin/env python3
"""Pinning test: tools/release_stage.py stages the overlay toolchain from a
vendored archive before it tries the network.

The bug: a Windows build kit vendored SDL3, zlib and libwebp, but the last
step of `psxrecomp_cli.py rebuild` (stage_overlay_toolchain_for_product)
still downloaded python-3.13.1-embed-amd64.zip (and, after it,
tcc-0.9.27-win64-bin.zip). With no network the build printed "overlay
toolchain staging failed; overlays will run interpreted", exited 0, and the
player's game never compiled an overlay outside the shipped cache.

Pinned here:
  * third_party/deps.manifest's psx_python_embed_win64 / psx_tcc_win64 rows
    name exactly the file, SHA256 and URL of TOOLCHAIN_PINS['win'], so
    vendor_deps.sh stages what get_pinned_archive looks for
  * a vendored copy with the right SHA256 is used with no network access
  * a vendored copy with the wrong SHA256 is ignored (downloaded instead)
  * the download cache still wins over the vendored copy

Hermetic: synthetic archives, urlopen replaced; no network.
"""

import hashlib
import io
import os
import shutil
import sys
import tempfile
import unittest
import urllib.request

_HERE = os.path.dirname(os.path.abspath(__file__))
_TOOLS = os.path.abspath(os.path.join(_HERE, '..', '..', 'tools'))
sys.path.insert(0, _TOOLS)

import release_stage as rs  # noqa: E402

MANIFEST = os.path.join(os.path.dirname(_TOOLS), 'third_party', 'deps.manifest')


def manifest_rows():
    rows = {}
    with open(MANIFEST, encoding='utf-8') as f:
        for line in f:
            line = line.strip()
            if not line or line.startswith('#'):
                continue
            name, file, sha, url = line.split()
            rows[name] = (file, sha, url)
    return rows


class ManifestMatchesPins(unittest.TestCase):
    def test_windows_toolchain_rows_match_pins(self):
        rows = manifest_rows()
        pins = rs.TOOLCHAIN_PINS['win']
        for name, key in (('psx_python_embed_win64', 'python'),
                          ('psx_tcc_win64', 'tcc')):
            self.assertIn(name, rows, 'no %s row in %s' % (name, MANIFEST))
            file, sha, url = rows[name]
            self.assertEqual(url, pins[key + '_url'], name)
            self.assertEqual(sha, pins[key + '_sha256'], name)
            # get_pinned_archive looks for the download-cache name.
            self.assertEqual(file, rs._url_basename(pins[key + '_url']), name)

    def test_vendored_dir_is_the_manifest_dir(self):
        self.assertEqual(os.path.normcase(os.path.abspath(rs.VENDORED_DIR)),
                         os.path.normcase(os.path.dirname(MANIFEST)))


class VendoredArchive(unittest.TestCase):
    URL = 'https://example.invalid/pkg/toolchain-1.0.zip'

    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix='rs_vendored_')
        self.vendored = os.path.join(self.tmp, 'third_party')
        self.cache = os.path.join(self.tmp, 'cache')
        os.makedirs(self.vendored)
        os.makedirs(self.cache)  # stage_toolchain creates dl_cache first
        self.body = b'pinned archive bytes\n' * 64
        self.sha = hashlib.sha256(self.body).hexdigest()
        self.orig_dir = rs.VENDORED_DIR
        self.orig_urlopen = urllib.request.urlopen
        self.orig_sleep = rs.time.sleep
        rs.VENDORED_DIR = self.vendored
        rs.time.sleep = lambda _s: None
        self.fetches = []

    def tearDown(self):
        rs.VENDORED_DIR = self.orig_dir
        urllib.request.urlopen = self.orig_urlopen
        rs.time.sleep = self.orig_sleep
        shutil.rmtree(self.tmp, ignore_errors=True)

    def offline(self):
        def urlopen(url, timeout=None):
            self.fetches.append(url)
            raise OSError('network is off in this test')
        urllib.request.urlopen = urlopen

    def online(self, body):
        def urlopen(url, timeout=None):
            self.fetches.append(url)
            return io.BytesIO(body)
        urllib.request.urlopen = urlopen

    def dest(self):
        return os.path.join(self.cache, 'toolchain-1.0.zip')

    def put_vendored(self, body):
        with open(os.path.join(self.vendored, 'toolchain-1.0.zip'), 'wb') as f:
            f.write(body)

    def test_vendored_copy_is_used_offline(self):
        self.put_vendored(self.body)
        self.offline()
        got = rs.get_pinned_archive(self.URL, self.sha, self.dest(),
                                    log=lambda _m: None)
        self.assertEqual(got, self.dest())
        with open(got, 'rb') as f:
            self.assertEqual(f.read(), self.body)
        self.assertEqual(self.fetches, [])

    def test_bad_vendored_copy_is_ignored(self):
        self.put_vendored(b'tampered')
        self.online(self.body)
        logs = []
        got = rs.get_pinned_archive(self.URL, self.sha, self.dest(),
                                    log=logs.append)
        with open(got, 'rb') as f:
            self.assertEqual(f.read(), self.body)
        self.assertEqual(self.fetches, [self.URL])
        self.assertTrue(any('ignoring' in m for m in logs), logs)

    def test_bad_vendored_copy_offline_still_fails(self):
        self.put_vendored(b'tampered')
        self.offline()
        with self.assertRaises(rs.StageError):
            rs.get_pinned_archive(self.URL, self.sha, self.dest(), retries=2,
                                  log=lambda _m: None)

    def test_download_cache_wins(self):
        with open(self.dest(), 'wb') as f:
            f.write(self.body)
        self.put_vendored(b'never read')
        self.offline()
        rs.get_pinned_archive(self.URL, self.sha, self.dest(),
                              log=lambda _m: None)
        self.assertEqual(self.fetches, [])

    def test_no_vendored_copy_downloads(self):
        self.online(self.body)
        rs.get_pinned_archive(self.URL, self.sha, self.dest(),
                              log=lambda _m: None)
        self.assertEqual(self.fetches, [self.URL])


if __name__ == '__main__':
    unittest.main(verbosity=2)
