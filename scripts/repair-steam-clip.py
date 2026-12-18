#!/usr/bin/env python3
"""Export a Steam Game Recording clip as a frame-accurate, A/V-synchronized MP4.

Steam stores clips as DASH fragments. Its clip folder can omit the final source
fragment even though the ring recording still has it. This exporter reads the
clip's protobuf time range and source MPD, gathers the same interval for both
tracks, then resets both output timelines to zero.
"""

from __future__ import annotations

import argparse
import math
import re
import shutil
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET
from pathlib import Path


def read_varint(data: bytes, offset: int) -> tuple[int, int]:
    value = shift = 0
    while offset < len(data):
        byte = data[offset]
        offset += 1
        value |= (byte & 0x7F) << shift
        if byte < 0x80:
            return value, offset
        shift += 7
    raise ValueError("truncated protobuf varint")


def protobuf_fields(data: bytes) -> list[tuple[int, int, int | bytes]]:
    fields = []
    offset = 0
    while offset < len(data):
        tag, offset = read_varint(data, offset)
        number, wire = tag >> 3, tag & 7
        if wire == 0:
            value, offset = read_varint(data, offset)
        elif wire == 1:
            value, offset = data[offset : offset + 8], offset + 8
        elif wire == 2:
            length, offset = read_varint(data, offset)
            value, offset = data[offset : offset + length], offset + length
        elif wire == 5:
            value, offset = data[offset : offset + 4], offset + 4
        else:
            raise ValueError(f"unsupported protobuf wire type {wire}")
        fields.append((number, wire, value))
    return fields


def clip_range(clip_pb: Path) -> tuple[float, float]:
    fields = protobuf_fields(clip_pb.read_bytes())
    start_ms = next(
        (int(value) for number, wire, value in fields if number == 2 and wire == 0), None
    )
    details = next(
        (value for number, wire, value in fields if number == 1 and wire == 2), None
    )
    if start_ms is None or details is None:
        raise ValueError(f"unrecognized Steam clip metadata: {clip_pb}")
    duration_ms = next(
        (
            int(value)
            for number, wire, value in protobuf_fields(details)
            if number == 4 and wire == 0
        ),
        None,
    )
    if not duration_ms:
        raise ValueError(f"clip duration missing from {clip_pb}")
    return start_ms / 1000.0, duration_ms / 1000.0


def duration_seconds(value: str) -> float:
    match = re.fullmatch(
        r"PT(?:(\d+(?:\.\d+)?)H)?(?:(\d+(?:\.\d+)?)M)?(?:(\d+(?:\.\d+)?)S)?",
        value,
    )
    if not match:
        raise ValueError(f"unsupported MPD duration: {value}")
    hours, minutes, seconds = (float(part or 0) for part in match.groups())
    return hours * 3600 + minutes * 60 + seconds


def source_window(source_mpd: Path, start: float, duration: float) -> tuple[Path, int, int]:
    root = ET.parse(source_mpd).getroot()
    period = next(element for element in root.iter() if element.tag.endswith("Period"))
    period_start = duration_seconds(period.attrib.get("start", "PT0S"))
    template = next(
        element for element in period.iter() if element.tag.endswith("SegmentTemplate")
    )
    segment_duration = int(template.attrib["duration"]) / int(
        template.attrib.get("timescale", "1")
    )
    first_number = int(template.attrib["startNumber"])
    start_number = first_number + math.floor((start - period_start) / segment_duration)
    end_number = first_number + math.floor(
        (start + duration - period_start) / segment_duration
    )
    return source_mpd.parent, start_number, end_number


def probe_start(ffprobe: str, media: Path) -> float:
    result = subprocess.run(
        [
            ffprobe,
            "-v",
            "error",
            "-select_streams",
            "v:0" if "video" in media.name else "a:0",
            "-show_entries",
            "stream=start_time",
            "-of",
            "default=nw=1:nk=1",
            str(media),
        ],
        check=True,
        capture_output=True,
        text=True,
    )
    return float(result.stdout.strip())


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("clip", type=Path, help="Steam clip directory containing clip.pb and video/")
    parser.add_argument("--output", type=Path, help="MP4 path (default: gamerecordings/repaired-clips/)")
    parser.add_argument(
        "--audio-advance",
        type=float,
        default=0.0,
        metavar="SECONDS",
        help="advance late audio and pad the end with silence (for example, 4.0)",
    )
    parser.add_argument("--dry-run", action="store_true", help="print the resolved source time range")
    parser.add_argument("--force", action="store_true", help="replace an existing output file")
    args = parser.parse_args()

    clip = args.clip.resolve()
    mpds = sorted((clip / "video").glob("*/session.mpd"))
    if len(mpds) != 1:
        parser.error(f"expected exactly one video session MPD in {clip / 'video'}")
    source_mpd = clip.parent.parent / "video" / mpds[0].parent.name / "session.mpd"
    if not source_mpd.is_file():
        parser.error(f"source ring recording no longer exists: {source_mpd}")
    start, duration = clip_range(clip / "clip.pb")
    if args.audio_advance < 0 or args.audio_advance >= duration:
        parser.error("--audio-advance must be non-negative and shorter than the clip")
    source_dir, first, last = source_window(source_mpd, start, duration)
    suffix = "_av-synced"
    if args.audio_advance:
        suffix += f"_audio-advance-{args.audio_advance:g}s"
    output = args.output or (
        clip.parent.parent
        / "repaired-clips"
        / f"{clip.name}{suffix}.mp4"
    )
    if output.exists() and not args.force and not args.dry_run:
        parser.error(f"output exists (pass --force to replace): {output}")
    print(f"Source: {source_dir}, chunks {first}..{last}")
    print(f"Clip range: {start:.3f}..{start + duration:.3f} seconds ({duration:.3f}s)")
    print(f"Output: {output}")
    if args.dry_run:
        return 0

    ffmpeg = shutil.which("ffmpeg")
    ffprobe = shutil.which("ffprobe")
    if not ffmpeg or not ffprobe:
        parser.error("ffmpeg and ffprobe must be installed (run inside the KDE container)")
    output.parent.mkdir(parents=True, exist_ok=True)

    with tempfile.TemporaryDirectory(prefix="steam-clip-") as temp_name:
        temp = Path(temp_name)
        inputs = {}
        for stream in (0, 1):
            media = temp / ("video.mp4" if stream == 0 else "audio.mp4")
            with media.open("wb") as destination:
                for path in [source_dir / f"init-stream{stream}.m4s"] + [
                    source_dir / f"chunk-stream{stream}-{number:05d}.m4s"
                    for number in range(first, last + 1)
                ]:
                    if not path.is_file():
                        raise FileNotFoundError(f"missing source segment: {path}")
                    with path.open("rb") as source:
                        shutil.copyfileobj(source, destination)
            inputs[stream] = media

        video_start = probe_start(ffprobe, inputs[0])
        audio_start = probe_start(ffprobe, inputs[1])
        video_trim = max(0.0, start - video_start)
        audio_trim = max(0.0, start + args.audio_advance - audio_start)
        audio_duration = duration - args.audio_advance
        encoders = subprocess.run(
            [ffmpeg, "-hide_banner", "-encoders"], capture_output=True, text=True, check=True
        ).stdout
        use_nvenc = "h264_nvenc" in encoders
        video_encoder = (
            [
                "-c:v",
                "h264_nvenc",
                "-preset",
                "p5",
                "-tune",
                "hq",
                "-rc",
                "vbr",
                "-cq",
                "18",
                "-b:v",
                "0",
                "-maxrate",
                "35M",
                "-bufsize",
                "70M",
            ]
            if use_nvenc
            else ["-c:v", "libx264", "-preset", "medium", "-crf", "18"]
        )
        filters = (
            f"[0:v:0]setpts=PTS-STARTPTS,trim=start={video_trim:.9f}:duration={duration:.9f},setpts=PTS-STARTPTS[v];"
            f"[1:a:0]asetpts=PTS-STARTPTS,atrim=start={audio_trim:.9f}:duration={audio_duration:.9f},"
            f"asetpts=PTS-STARTPTS,apad=pad_dur={args.audio_advance:.9f},"
            f"atrim=duration={duration:.9f},asetpts=PTS-STARTPTS[a]"
        )
        command = [
            ffmpeg,
            "-hide_banner",
            "-i",
            str(inputs[0]),
            "-i",
            str(inputs[1]),
            "-filter_complex",
            filters,
            "-map",
            "[v]",
            "-map",
            "[a]",
            *video_encoder,
            "-pix_fmt",
            "yuv420p",
            "-color_range",
            "pc",
            "-color_primaries",
            "bt709",
            "-color_trc",
            "bt709",
            "-colorspace",
            "bt709",
            "-c:a",
            "aac",
            "-b:a",
            "192k",
            "-movflags",
            "+faststart",
            "-n" if not args.force else "-y",
            str(output),
        ]
        subprocess.run(command, check=True)
    print(f"Wrote synchronized MP4: {output}")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (OSError, ValueError, ET.ParseError, subprocess.CalledProcessError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        raise SystemExit(1)
