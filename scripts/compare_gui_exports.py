"""Compare repeated GUI exports without hiding temporal or single-channel differences.

PNG loading requires Pillow. AVI loading requires ffprobe and ffmpeg.
Exit 0 means every original/port pair is byte-identical after RGBA decoding;
exit 1 retains any difference, even if the observed sample values overlap.
This tool does not establish that scene inputs or rendering states are equal.
"""

import argparse
from dataclasses import dataclass
from fractions import Fraction
import hashlib
from itertools import combinations
import json
from pathlib import Path
import subprocess


@dataclass(frozen=True)
class Sample:
    name: str
    width: int
    height: int
    rgba: bytes


def load(path, *, require_alpha=False):
    from PIL import Image

    with Image.open(path) as image:
        if require_alpha and (image.format != "PNG" or "A" not in image.getbands()):
            raise ValueError(f"{path}: expected a PNG with an alpha channel")
        rgba = image.convert("RGBA")
        return Sample(str(path.resolve()), *rgba.size, rgba.tobytes())


def recording_samples(first, last, fps):
    """MMD records sample n while floor(first + 30*n/fps) <= last."""
    if first < 0 or last < first or not isinstance(fps, int) or fps <= 0:
        raise ValueError("invalid recording range or frame rate")
    return ((last - first + 1) * fps + 29) // 30


def timeline_samples(first, last, fps):
    """Map exact integer timeline positions to AVI samples without rounding subframes."""
    return {first + n * 30 // fps: n for n in range(recording_samples(first, last, fps))
            if n * 30 % fps == 0}


def check_raw_stream(probe, width, height, frames, fps):
    streams = probe["streams"]
    if len(streams) != 1:
        raise ValueError("expected one video stream with audio disabled")
    stream = streams[0]
    if (stream["codec_name"], stream["pix_fmt"]) != ("rawvideo", "bgra"):
        raise ValueError("AVI Raw requires BGRA with the original alpha channel")
    if (stream["width"], stream["height"], int(stream["nb_frames"])) != (width, height, frames):
        raise ValueError(f"unexpected AVI dimensions or length: {stream}")
    # DirectShow timestamps count 100 ns ticks. 30 fps is stored as 333333 ticks.
    interval = Fraction(stream["time_base"])
    if abs(interval - Fraction(1, fps)) > Fraction(1, 10_000_000):
        raise ValueError(f"unexpected AVI time base: {interval}")
    if [(p["pts"], p["duration"]) for p in probe["packets"]] != [(i, 1) for i in range(frames)]:
        raise ValueError("dropped, duplicated or mistimed AVI frames")


def probe_video(path):
    return json.loads(subprocess.check_output([
        "ffprobe", "-v", "error", "-show_entries",
        "stream=codec_name,pix_fmt,width,height,time_base,nb_frames:packet=pts,duration",
        "-of", "json", str(path)]))


def load_video(path, width, height, frames, fps):
    probe = probe_video(path)
    check_raw_stream(probe, width, height, frames, fps)
    data = subprocess.check_output([
        "ffmpeg", "-v", "error", "-xerror", "-i", str(path), "-map", "0:v:0",
        "-fps_mode", "passthrough", "-pix_fmt", "rgba", "-f", "rawvideo", "-"])
    size = width * height * 4
    if len(data) != frames * size:
        raise ValueError(f"{path}: incomplete or extra decoded frames")
    return probe["streams"][0], [
        Sample(f"{path}#{i}", width, height, data[i * size:(i + 1) * size]) for i in range(frames)]


def differing_pixels(left, right):
    if left == right:
        return
    for offset in range(0, len(left), 4):
        a, b = left[offset:offset + 4], right[offset:offset + 4]
        if a != b:
            yield offset, a, b


def difference(a, b):
    if (a.width, a.height) != (b.width, b.height) or len(a.rgba) != len(b.rgba):
        raise ValueError("cannot compare samples of different sizes")
    count = rgb = alpha = 0
    maximum = [0] * 4
    bounds = [a.width, a.height, -1, -1]
    first = None
    for offset, left, right in differing_pixels(a.rgba, b.rgba):
        count += 1
        rgb += left[:3] != right[:3]
        alpha += left[3] != right[3]
        for channel in range(4):
            maximum[channel] = max(maximum[channel], abs(left[channel] - right[channel]))
        y, x = divmod(offset // 4, a.width)
        if first is None:
            first = dict(x=x, y=y, left=list(left), right=list(right))
        bounds = [min(bounds[0], x), min(bounds[1], y), max(bounds[2], x), max(bounds[3], y)]
    return dict(left=a.name, right=b.name, first_difference=first,
                pixels=count, rgb_pixels=rgb, alpha_pixels=alpha,
                max_rgba=maximum, bounds=bounds if count else None)


def check_images(first, *others):
    if first.width <= 0 or first.height <= 0:
        raise ValueError("image dimensions must be positive")
    for sample in (first, *others):
        if (sample.width, sample.height) != (first.width, first.height):
            raise ValueError("all exports must have identical dimensions")
        if len(sample.rgba) != first.width * first.height * 4:
            raise ValueError("incomplete RGBA image")


def compare_layer(original_before, original_after, port_before, port_after):
    """Compare the signed RGBA change caused by one setting, including its visible contour."""
    check_images(original_before, original_after, port_before, port_after)
    width = original_before.width

    def changes(before, after):
        pixels = {}
        for offset in range(0, len(before.rgba), 4):
            a, b = before.rgba[offset:offset + 4], after.rgba[offset:offset + 4]
            if a != b:
                y, x = divmod(offset // 4, width)
                pixels[x, y] = tuple(right - left for left, right in zip(a, b))
        return pixels

    def contour(pixels):
        return {(x, y) for x, y in pixels if (x - 1, y) not in pixels or (x + 1, y) not in pixels
                or (x, y - 1) not in pixels or (x, y + 1) not in pixels}

    def first_pixel(points):
        return min(points, key=lambda p: (p[1], p[0]), default=None)

    left = changes(original_before, original_after)
    right = changes(port_before, port_after)
    left_edge, right_edge = contour(left), contour(right)
    mask_diff = left.keys() ^ right.keys()
    edge_diff = left_edge ^ right_edge
    changed = [p for p in left.keys() | right.keys() if left.get(p) != right.get(p)]
    first = None
    if changed:
        x, y = first_pixel(changed)
        first = dict(x=x, y=y, original=left.get((x, y)), port=right.get((x, y)))
    return dict(original_pixels=len(left), port_pixels=len(right),
                original_boundary=len(left_edge), port_boundary=len(right_edge),
                mask_mismatch=len(mask_diff), first_mask_mismatch=first_pixel(mask_diff),
                boundary_mismatch=len(edge_diff), first_boundary_mismatch=first_pixel(edge_diff),
                delta_mismatch=len(changed), first_difference=first)


def compare(original, port):
    if len(original) < 2 or len(port) < 2:
        raise ValueError("at least two independently exported images per application are required")
    first = original[0]
    check_images(*original, *port)
    pairs = [difference(a, b) for a in original for b in port]
    exact = all(pair["pixels"] == 0 for pair in pairs)
    changing = [0, 0]
    stable = disjoint = separated = 0
    first_stable = None
    examples = []
    offsets = () if exact else range(0, len(first.rgba), 4)
    for offset in offsets:
        values = [{sample.rgba[offset:offset + 4] for sample in group}
                  for group in (original, port)]
        a, b = values
        for group in range(2):
            changing[group] += len(values[group]) > 1
        stable_here = len(a) == len(b) == 1 and a != b
        stable += stable_here
        if stable_here and first_stable is None:
            y, x = divmod(offset // 4, first.width)
            first_stable = dict(x=x, y=y, original=list(next(iter(a))), port=list(next(iter(b))))
        if a & b:
            continue
        disjoint += 1
        # Overlapping per-channel ranges do not imply a shared RGBA value.
        gap = [max(0, min(v[c] for v in a) - max(v[c] for v in b),
                   min(v[c] for v in b) - max(v[c] for v in a)) for c in range(4)]
        separated += any(gap)
        if len(examples) < 20:
            y, x = divmod(offset // 4, first.width)
            examples.append(dict(x=x, y=y, stable=stable_here,
                                 original=[list(v) for v in sorted(a)],
                                 port=[list(v) for v in sorted(b)], channel_range_gap=gap))
    def metadata(sample):
        return dict(path=sample.name, rgba_sha256=hashlib.sha256(sample.rgba).hexdigest())

    return dict(width=first.width, height=first.height,
                exact_equal=exact,
                original=[metadata(s) for s in original], port=[metadata(s) for s in port],
                original_repeats=[difference(a, b) for a, b in combinations(original, 2)],
                port_repeats=[difference(a, b) for a, b in combinations(port, 2)],
                cross_pairs=pairs, changing_pixels=dict(original=changing[0], port=changing[1]),
                stable_mismatch_pixels=stable, first_stable_difference=first_stable,
                disjoint_observed_rgba_pixels=disjoint,
                disjoint_channel_range_pixels=separated, disjoint_examples=examples)


def compare_frames(original, port):
    lengths = {len(video) for video in [*original, *port]}
    if not original or not port or len(lengths) != 1 or 0 in lengths:
        raise ValueError("all videos must have the same nonzero frame count")
    reports = [compare([v[i] for v in original], [v[i] for v in port])
               for i in range(len(original[0]))]
    first = next((i for i, frame in enumerate(reports) if not frame["exact_equal"]), None)
    stable = next((i for i, frame in enumerate(reports) if frame["stable_mismatch_pixels"]), None)
    disjoint = next((i for i, frame in enumerate(reports) if frame["disjoint_observed_rgba_pixels"]), None)
    return dict(exact_equal=first is None, first_different_frame=first,
                first_stable_difference_frame=stable, first_disjoint_frame=disjoint, frames=reports)


def first_difference(left, right, path=""):
    if left == right:
        return None
    if isinstance(left, dict) and isinstance(right, dict) and left.keys() == right.keys():
        key = next(k for k in left if left[k] != right[k])
        return first_difference(left[key], right[key], f"{path}.{key}".lstrip("."))
    if isinstance(left, (list, tuple)) and isinstance(right, (list, tuple)) and len(left) == len(right):
        index = next(i for i, x in enumerate(left) if x != right[i])
        return first_difference(left[index], right[index], f"{path}[{index}]")
    return dict(field=path, original=left, port=right)


def peak_errors(reports):
    """Worst individual pair at a matching frame, never a sum across repeats."""
    peaks = {}
    for group in ("original_repeats", "port_repeats", "cross_pairs"):
        pairs = [pair for report in reports for pair in report[group]]
        peaks[group] = {field: max(p[field] for p in pairs)
                        for field in ("pixels", "rgb_pixels", "alpha_pixels")}
        peaks[group]["max_rgba"] = [max(p["max_rgba"][c] for p in pairs) for c in range(4)]
    return peaks


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--original", type=Path, nargs="+", required=True)
    parser.add_argument("--port", type=Path, nargs="+", required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    try:
        for paths in (args.original, args.port):
            if len({p.resolve() for p in paths}) != len(paths):
                raise ValueError("repeated paths are not independent export samples")
        report = compare([load(p) for p in args.original], [load(p) for p in args.port])
        for group, paths in (("original", args.original), ("port", args.port)):
            for entry, path in zip(report[group], paths):
                entry["file_sha256"] = hashlib.sha256(path.read_bytes()).hexdigest()
    except (ImportError, OSError, ValueError) as error:
        parser.exit(2, f"comparison failed: {error}\n")
    args.output.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(json.dumps({key: report[key] for key in (
        "exact_equal", "changing_pixels", "stable_mismatch_pixels",
        "disjoint_observed_rgba_pixels", "disjoint_channel_range_pixels")}))
    return 0 if report["exact_equal"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
