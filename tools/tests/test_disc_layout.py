"""Track layout gate of the setup tools. Synthetic images only, no disc data."""
import contextlib
import hashlib
import io
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT), str(ROOT / "tools")]
import disc_layout as dl
import psx_chd
import psxrecomp_cli as cli
from sdk_progress import ProgressReporter

SECTOR = 2352
SYNC = b"\x00" + b"\xff" * 10 + b"\x00"

CUE = '''FILE "Game (Track 1).bin" BINARY
  TRACK 01 MODE2/2352
    INDEX 01 00:00:00
FILE "Game (Track 2).bin" BINARY
  TRACK 02 AUDIO
    INDEX 00 00:00:00
    INDEX 01 00:02:00
FILE "Game (Track 3).bin" BINARY
  TRACK 03 AUDIO
    INDEX 00 00:00:00
    INDEX 01 00:02:00
'''

# What runtime/include/disc_toc_fingerprint.h writes for this layout: 20 data
# sectors, then two audio files of 200 and 300 sectors with 150 pregap sectors.
CANONICAL = ("psxrecomp-toc-v1\ntracks=3\nleadout=520\n"
             "t=1,a=0,start=0,pregap=0\n"
             "t=2,a=1,start=170,pregap=20\n"
             "t=3,a=1,start=370,pregap=220\n")


class LayoutTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.cue = self.root / "Game.cue"
        self.cue.write_text(CUE, encoding="utf-8")
        self.bins = [self.root / f"Game (Track {n}).bin" for n in (1, 2, 3)]
        self.bins[0].write_bytes((SYNC + bytes(SECTOR - 12)) * 20)
        self.bins[1].write_bytes(bytes(SECTOR * 200))
        self.bins[2].write_bytes(bytes(SECTOR * 300))
        self.fp = hashlib.sha256(CANONICAL.encode()).hexdigest()
        self.prep = {"known_sha1": [hashlib.sha1(self.bins[0].read_bytes()).hexdigest()]}

    def verify(self, disc, fps=(), skip_hash=False):
        with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
            return cli.verify_disc_path(disc, self.prep, skip_hash=skip_hash,
                                        progress=ProgressReporter(), required_fps=fps)

    def refused(self, disc, fps=(), skip_hash=False):
        with self.assertRaises(cli.DiscVerifyError) as caught:
            self.verify(disc, fps, skip_hash)
        return str(caught.exception)

    def test_canonical_text(self):
        layout = dl.image_layout(self.cue)
        self.assertEqual(layout.canonical(), CANONICAL)
        self.assertEqual(layout.fingerprint(), self.fp)

    def test_one_file_with_gaps(self):
        # INDEX 00 is stored in the file, PREGAP and POSTGAP are inserted.
        one = self.root / "one.bin"
        one.write_bytes((SYNC + bytes(SECTOR - 12)) * 500)
        cue = self.root / "one.cue"
        cue.write_text('FILE one.bin BINARY\nTRACK 01 MODE2/2352\nINDEX 01 00:00:00\nPOSTGAP 00:00:10\n'
                       'TRACK 02 AUDIO\nPREGAP 00:02:00\nINDEX 01 00:02:00\n'
                       'TRACK 03 AUDIO\nINDEX 00 00:04:00\nINDEX 01 00:05:00\n', encoding="utf-8")
        self.assertEqual(dl.image_layout(cue).canonical(),
                         "psxrecomp-toc-v1\ntracks=3\nleadout=660\nt=1,a=0,start=0,pregap=0\n"
                         "t=2,a=1,start=310,pregap=160\nt=3,a=1,start=535,pregap=460\n")

    def test_complete_dump(self):
        self.assertTrue(self.verify(self.cue)["verified"])
        self.assertTrue(self.verify(self.cue, [self.fp.upper()])["verified"])
        # A track file stands for the cue that names it, as in the runtime.
        self.assertTrue(self.verify(self.bins[0], [self.fp])["verified"])

    def test_missing_files_are_named(self):
        self.bins[2].unlink()
        for fps in ((), [self.fp]):
            for skip_hash in (False, True):
                text = self.refused(self.cue, fps, skip_hash)
                self.assertIn("Game (Track 3).bin", text)
                self.assertNotIn("Game (Track 2).bin", text)
        self.assertIn("Game (Track 3).bin", self.refused(self.bins[0], [self.fp]))

    def test_other_layouts(self):
        self.bins[2].write_bytes(bytes(SECTOR * 299))
        self.assertTrue(self.verify(self.cue)["verified"])  # the data digest alone
        self.assertIn("does not have the tracks", self.refused(self.cue, [self.fp]))
        self.bins[2].write_bytes(bytes(SECTOR * 100))
        self.assertIn("cut short", self.refused(self.cue, [self.fp]))
        self.bins[2].write_bytes(b"")
        self.assertIn("is empty", self.refused(self.cue, [self.fp]))

    def test_data_track_alone(self):
        self.cue.unlink()
        self.assertTrue(self.verify(self.bins[0])["verified"])
        self.assertIn("1 track(s), 0 of them audio", self.refused(self.bins[0], [self.fp]))

    def test_chd_tracks(self):
        # The same disc in a CHD, with its pregaps stored as chdman does.
        tracks = [psx_chd.ChdTrack(1, "MODE2_RAW", "NONE", 20),
                  psx_chd.ChdTrack(2, "AUDIO", "NONE", 200, stored_pregap=150),
                  psx_chd.ChdTrack(3, "AUDIO", "NONE", 300, stored_pregap=150)]
        self.assertEqual(dl.chd_layout(tracks).canonical(), CANONICAL)
        dl.check_layout(dl.chd_layout(tracks), [self.fp])
        with self.assertRaises(dl.DiscLayoutError):
            dl.check_layout(dl.chd_layout(tracks[:2]), [self.fp])

    def test_verify_disc_reads_the_list_of_the_title(self):
        config = self.root / "game.toml"
        config.write_text(f'[game]\nname = "Fixture"\nrequired_disc_fps = ["{self.fp}"]\n'
                          f'[prepare_disc]\nknown_sha1 = ["{self.prep["known_sha1"][0]}"]\n', encoding="utf-8")

        def run():
            out = io.StringIO()
            with contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
                with patch.object(sys, "argv", ["psxrecomp_cli.py", "verify-disc", "--config",
                                                str(config), "--disc", str(self.cue)]):
                    code = cli.main()
            return code, out.getvalue()
        code, text = run()
        self.assertEqual(code, 0, text)
        self.bins[1].write_bytes(bytes(SECTOR * 199))
        code, text = run()
        self.assertEqual(code, cli.EXIT_VERIFY, text)
        self.assertIn("does not have the tracks", text)


if __name__ == "__main__":
    unittest.main()
