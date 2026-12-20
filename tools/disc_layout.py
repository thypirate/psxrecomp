"""Track layout of a disc image, as the runtime mounts it.

``[prepare_disc]`` digests identify the main data track only, so an image with
its CD audio files missing has the right digests. This module answers the rest
for the setup tools: are all files of the cue there, and is the track layout
the one the title requires (``[game] required_disc_fps``).

The reference is the runtime: ``recomp-image-core`` (cue_sheet.cpp,
image_reader.cpp) and ``runtime/include/disc_toc_fingerprint.h``. Keep the two
in step: tools/tests/test_disc_layout.py pins the canonical text and its hash.

Python 3.9 compatible on purpose: the kits run on whatever python3 the
player's distribution ships.
"""
from __future__ import annotations

import hashlib
import re
from dataclasses import dataclass, field
from pathlib import Path
from typing import Iterable, Optional, Sequence

RAW_SECTOR_SIZE = 2352
COOKED_SECTOR_SIZE = 2048


class DiscLayoutError(ValueError):
    """The image cannot be mounted as a whole; the text is for the player."""


@dataclass
class CueTrack:
    number: int
    is_audio: bool
    file_index: int
    sector_size: int
    index00: Optional[int]
    index01: int
    pregap: int = 0
    postgap: int = 0


@dataclass
class Cue:
    path: Path
    files: list[Path] = field(default_factory=list)
    names: list[str] = field(default_factory=list)
    tracks: list[CueTrack] = field(default_factory=list)

    def missing(self) -> list[str]:
        return [name for name, path in zip(self.names, self.files) if not path.is_file()]


@dataclass
class Track:
    number: int
    is_audio: bool
    start: int
    pregap: int  # first sector of the track, its pregap included


@dataclass
class Layout:
    tracks: list[Track]
    leadout: int

    def canonical(self) -> str:
        lines = ["psxrecomp-toc-v1", f"tracks={len(self.tracks)}", f"leadout={self.leadout}"]
        lines += [f"t={t.number},a={int(t.is_audio)},start={t.start},pregap={t.pregap}"
                  for t in self.tracks]
        return "\n".join(lines) + "\n"

    def fingerprint(self) -> str:
        return hashlib.sha256(self.canonical().encode("ascii")).hexdigest()


def _cue_file(directory: Path, name: str) -> Path:
    """The file a cue names; a name that differs only by case is found too."""
    named = Path(name.replace("\\", "/"))
    literal = named if named.is_absolute() else directory / named
    if literal.exists():
        return literal
    try:
        for entry in literal.parent.iterdir():
            if entry.name.lower() == literal.name.lower():
                return entry
    except OSError:
        pass
    return literal


def _frames(match: re.Match[str], first: int) -> int:
    minutes, seconds, frames = (int(match.group(first + i)) for i in range(3))
    return (minutes * 60 + seconds) * 75 + frames


_FILE = re.compile(r'\s*FILE\s+(?:"([^"]+)"|(\S+))', re.I)
_TRACK = re.compile(r"\s*TRACK\s+(\d+)\s+(\S+)", re.I)
_TIME = re.compile(r"\s*(PREGAP|POSTGAP|INDEX\s+(\d+))\s+(\d+):(\d+):(\d+)", re.I)


def parse_cue(path: Path) -> Cue:
    cue = Cue(path)
    number, audio, sector_size, index00, pregap = 0, False, 0, None, 0
    pushed: Optional[CueTrack] = None
    for line in path.read_text(encoding="utf-8", errors="replace").lstrip("\ufeff").splitlines():
        match = _FILE.match(line)
        if match:
            cue.names.append(match.group(1) or match.group(2))
            cue.files.append(_cue_file(path.parent, cue.names[-1]))
            number, index00, pregap, pushed = 0, None, 0, None
            continue
        match = _TRACK.match(line)
        if match:
            kind = match.group(2).upper()
            number, audio, index00, pregap, pushed = int(match.group(1)), "AUDIO" in kind, None, 0, None
            size = kind.partition("/")[2]
            sector_size = RAW_SECTOR_SIZE if audio else int(size) if size.isdigit() else 0
            continue
        match = _TIME.match(line)
        if not match:
            continue
        command, at = match.group(1).upper(), _frames(match, 3)
        if command == "PREGAP":
            pregap = at
        elif command == "POSTGAP":
            if pushed:
                pushed.postgap = at
        elif int(match.group(2)) == 0:
            index00 = at
        elif int(match.group(2)) == 1 and number and cue.files:
            pushed = CueTrack(number, audio, len(cue.files) - 1, sector_size, index00, at, pregap)
            cue.tracks.append(pushed)
            number = 0
    return cue


def missing_files_message(cue: Cue) -> str:
    missing = cue.missing()
    return (f"The disc image is not complete. {cue.path.name} needs {len(cue.files)} file(s) and "
            f"{len(missing)} of them are missing: {', '.join(missing)}. "
            "Keep the .cue and all its track files together in one folder.")


def require_cue_files(path: Path) -> Cue:
    """Parse a cue and refuse it when a file it names is not there."""
    try:
        cue = parse_cue(path)
    except OSError as exc:
        raise DiscLayoutError(f"cannot read {path}: {exc}") from exc
    if not cue.files:
        raise DiscLayoutError(f"{path.name} names no disc image file")
    if cue.missing():
        raise DiscLayoutError(missing_files_message(cue))
    return cue


def owning_cue(image: Path) -> Optional[Path]:
    """The cue that names this image: same stem first, then its whole folder."""
    same = image.with_suffix(".cue")
    try:
        others = sorted(p for p in image.parent.iterdir() if p.suffix.lower() == ".cue" and p != same)
    except OSError:
        others = []
    for cue_path in ([same] if same.is_file() else []) + others:
        try:
            cue = parse_cue(cue_path)
        except OSError:
            continue
        if any(f.is_file() and f.resolve() == image.resolve() for f in cue.files):
            return cue_path
    return None


def _sector_size(path: Path, declared: int) -> int:
    """Stored sector size: the cue's mode, else whether the file starts with a sync mark."""
    if declared:
        return declared
    with path.open("rb") as handle:
        raw = handle.read(12) == b"\x00" + b"\xff" * 10 + b"\x00"
    return RAW_SECTOR_SIZE if raw else COOKED_SECTOR_SIZE


def _file_layout(files: Sequence[Path], cue_tracks: Sequence[CueTrack]) -> Layout:
    tracks: list[Track] = []
    disc = 0
    for index, path in enumerate(files):
        here = [t for t in cue_tracks if t.file_index == index]
        size = path.stat().st_size
        sectors = size // _sector_size(path, here[0].sector_size if here else 0)
        if not sectors:
            raise DiscLayoutError(f"{path.name} is empty")
        begins = [t.index01 if t.index00 is None else t.index00 for t in here]
        cursor = 0
        for i, (t, begin) in enumerate(zip(here, begins)):
            if t.index01 >= sectors:
                raise DiscLayoutError(f"{path.name} is cut short: track {t.number} starts after its end")
            region = min(max(begin, cursor), sectors)
            disc += region - cursor
            cursor = region
            first = disc
            disc += t.pregap
            tracks.append(Track(t.number, t.is_audio, disc + max(t.index01 - region, 0), first))
            if t.postgap:
                end = min(max(begins[i + 1], cursor), sectors) if i + 1 < len(here) else sectors
                disc += end - cursor + t.postgap
                cursor = end
        disc += sectors - cursor
    if [t.number for t in tracks] != list(range(1, len(tracks) + 1)):
        raise DiscLayoutError("the cue lists its tracks out of order")
    return Layout(tracks or [Track(1, False, 0, 0)], disc)


def image_layout(path: Path) -> Layout:
    """Layout of a .cue, or of a raw image through the cue that names it."""
    if path.suffix.lower() != ".cue":
        cue_path = owning_cue(path)
        if cue_path is None:
            return _file_layout([path], [])
        path = cue_path
    cue = require_cue_files(path)
    return _file_layout(cue.files, cue.tracks)


def chd_layout(chd_tracks: Iterable) -> Layout:
    """Layout of psx_chd.ChdDisc.tracks."""
    tracks, disc = [], 0
    for t in chd_tracks:
        tracks.append(Track(t.number, t.is_audio, disc + t.virtual_pregap + t.stored_pregap, disc))
        disc += t.virtual_pregap + t.frames + t.postgap
    return Layout(tracks, disc)


def check_layout(layout: Layout, required: Sequence[str]) -> None:
    """Refuse a layout that is not in the title's required_disc_fps."""
    if not required or layout.fingerprint() in [str(x).lower() for x in required]:
        return
    audio = sum(t.is_audio for t in layout.tracks)
    raise DiscLayoutError(
        f"The disc image does not have the tracks of the original disc: it has {len(layout.tracks)} "
        f"track(s), {audio} of them audio, and {layout.leadout} sectors. Use a complete dump: select "
        "the .cue file and keep all its track files beside it. "
        f"(layout {layout.fingerprint()})")
