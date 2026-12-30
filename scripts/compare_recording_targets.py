"""Trace offscreen target lifetimes and buffer passes on a common MMD host.

Each engine gets a clean runtime, a warm-up recording and N subsequent recordings.
The first draw of each clip is the pre-roll. Keep strict output comparison even
when one engine produces different results for the same observed inputs.
"""

import argparse
from collections import defaultdict
import csv
import json
import math
import struct
from pathlib import Path
import shutil
import subprocess
import tempfile

from compare_gui_exports import difference, first_difference, load_video, recording_samples
from compare_gui_mme import VIDEO_RATES, fixture, runtime_directory
from freeze_scene_compare import sha256


def read_trace(folder, expected_frames):
    passes = defaultdict(list)
    with (folder / "trace.jsonl").open() as stream:
        for line in stream:
            draw = json.loads(line)
            passes[draw.pop("frame")].append(draw)

    # Editor repaints can vary between clips. Compare all allocations, but align
    # rendering by recording frame, independently of the number of idle paints.
    allocations = []
    frames = []
    lifetime = {}
    transitions = []
    checkpoints = ("before_reset", "lost", "restored", "shutdown", "unload")
    with (folder / "trace.csv").open(newline="") as stream:
        for event in csv.DictReader(stream):
            frame = int(event.pop("frame"))
            operation = event.pop("operation")
            if operation == "create":
                allocations.append(event)
            elif operation == "leave":
                transitions.append(event)
            elif operation == "record":
                frames.append(dict(live=int(event["live"]), passes=passes.pop(frame, []),
                                   transitions=transitions, created=len(allocations)))
                transitions = []
            elif operation in checkpoints:
                if operation in lifetime:
                    raise ValueError(f"{folder}: duplicate {operation}")
                lifetime[operation] = int(event["live"])
            elif operation != "editor" or transitions:
                raise ValueError(f"unexpected trace event {operation} at frame {frame}")
    if len(frames) != expected_frames or passes or transitions or tuple(lifetime) != checkpoints:
        raise ValueError(f"{folder}: incomplete frame trace, expected {expected_frames}, got {len(frames)}")
    if not allocations or not any(frame["passes"] for frame in frames):
        raise ValueError(f"{folder}: no buffer passes targeting effect textures")
    return allocations, frames, lifetime


# D3DFMT_R16F through D3DFMT_A32B32G32R32F. Components in a locked
# surface run from R to A, independently of the driver's row alignment.
FLOAT_FORMATS = {111: (2, 1), 112: (2, 2), 113: (2, 4),
                 114: (4, 1), 115: (4, 2), 116: (4, 4)}


def float_difference(left, right, desc):
    width, height, fmt, _ = desc
    size, channels = FLOAT_FORMATS[fmt]
    row = width * channels * size
    if len(left) != row * height or len(right) != row * height:
        raise ValueError(f"unexpected raw surface length for {desc}")
    sign = 1 << (size * 8 - 1)
    word = struct.Struct("<H" if size == 2 else "<I")
    scalar = struct.Struct("<e" if size == 2 else "<f")

    def rank(word):
        # Distance in representable values, with both zeros at the origin.
        return sign - word if word & sign else word

    pixels = components = nonfinite = 0
    max_ulp = max_abs = first = None
    previous = None
    for y in range(height):
        offset = y * row
        a, b = left[offset:offset + row], right[offset:offset + row]
        if a == b:
            continue
        for i, (xword, yword) in enumerate(zip(word.iter_unpack(a), word.iter_unpack(b))):
            if xword == yword:
                continue
            x, channel = divmod(i, channels)
            if (x, y) != previous:
                pixels += 1
                previous = x, y
            components += 1
            if first is None:
                first = dict(x=x, y=y, channel="RGBA"[channel], bits=[hex(xword[0]), hex(yword[0])])
            u = scalar.unpack_from(a, i * size)[0]
            v = scalar.unpack_from(b, i * size)[0]
            if not math.isfinite(u) or not math.isfinite(v):
                nonfinite += 1
                continue
            max_abs = max(max_abs or 0, abs(u - v))
            max_ulp = max(max_ulp or 0, abs(rank(xword[0]) - rank(yword[0])))
    return dict(first=first, pixels=pixels, components=components, nonfinite=nonfinite,
                max_abs=max_abs, max_ulp=max_ulp)


def draw_inputs(draw):
    state = draw["pass"]
    targets = [t and t["desc"] for t in state["targets"]]
    samples = [[slot, *values] for slot, _, *values in draw["inputs"]]
    return [draw.get("fvf"), draw["quad"], draw["viewport"], samples, dict(state, targets=targets)]


def sampled_content(trace, frame, draw_index, texture, digest):
    """Identify a matching earlier observation without inferring an unobserved write."""
    allocations, frames = trace
    current = frames[frame]
    for j in reversed(range(draw_index)):
        draw = current["passes"][j]
        if draw["id"] == texture:
            if draw["pass"]["targets"][0]["hash"] == digest:
                return f"pass {j}"
            break
    if frame:
        previous = frames[frame - 1]
        for event in reversed(previous["transitions"]):
            if int(event["id"]) == texture:
                if event["hash"] == digest:
                    return "previous_frame"
                break
    if allocations[texture - 1]["hash"] == digest:
        return "allocation"
    return "unknown"


def first_pass_difference(root, traces, index):
    """Ignore changing texture IDs here. The strict comparison still checks them."""
    left, right = [traces[side][1][index]["passes"] for side in ("native", "port")]

    def compare(desc, a, b):
        stats = dict(desc=desc, hashes=[a, b])
        if desc[2] in FLOAT_FORMATS:
            before = (root / "native" / "pixels" / (a + ".raw")).read_bytes()
            after = (root / "port" / "pixels" / (b + ".raw")).read_bytes()
            stats.update(float_difference(before, after, desc))
        return stats

    for j, (a, b) in enumerate(zip(left, right)):
        p, q = a["pass"], b["pass"]
        equal = draw_inputs(a) == draw_inputs(b)
        if equal and p["targets"] == q["targets"]:
            continue
        inputs, outputs = {}, {}
        other = {slot: (texture, digest) for slot, texture, digest, *_ in b["inputs"]}
        for slot, texture, digest, *_ in a["inputs"]:
            desc = p["textures"][slot]
            if slot not in other or desc != q["textures"][slot]:
                continue
            other_id, other_hash = other[slot]
            if digest != other_hash:
                inputs[slot] = compare(desc, digest, other_hash)
                inputs[slot]["matches"] = [
                    sampled_content(traces["native"], index, j, texture, digest),
                    sampled_content(traces["port"], index, j, other_id, other_hash)]
        for slot, (u, v) in enumerate(zip(p["targets"], q["targets"])):
            if u and v and u["desc"] == v["desc"] and u["hash"] != v["hash"]:
                outputs[slot] = compare(u["desc"], u["hash"], v["hash"])
        return dict(draw=j, shaders=[p["ps"], q["ps"]], observed_inputs_equal=equal,
                    inputs=inputs, outputs=outputs)
    if len(left) != len(right):
        return dict(pass_counts=[len(left), len(right)])
    return None


def repeated_inputs(frames):
    """Group by observed draw inputs, ignoring texture identity across recreations."""
    seen = {}
    variations = {}
    for i, frame in enumerate(frames):
        for j, draw in enumerate(frame["passes"]):
            state = draw["pass"]
            if not draw["inputs"] or len(draw["inputs"]) != sum(t is not None for t in state["textures"]):
                continue
            key = json.dumps(draw_inputs(draw), sort_keys=True)
            output = [t and t["hash"] for t in state["targets"]]
            first = seen.setdefault(key, (i, j, output))
            if first[2] != output and key not in variations:
                variations[key] = dict(first=first, other=(i, j, output), shader=state["ps"])
    return list(variations.values())


def evaluate(root, size, rounds, fps, *, pixels=False):
    count = recording_samples(0, 6, fps)
    expected = (rounds + 1) * (count + 1)
    runs = {}
    clips = {}
    traces = {}
    for side in ("native", "port"):
        folder = root / side
        allocations, frames, lifetime = read_trace(folder, expected)
        _, clips[side] = load_video(folder / "audit.avi", *size, count, fps)
        traces[side] = allocations, frames
        runs[side] = dict(allocations=len(allocations), recording_frames=len(frames),
                          passes=sum(len(f["passes"]) for f in frames),
                          live=sorted({f["live"] for f in frames}), **lifetime,
                          repeated_input_variations=repeated_inputs(frames))

    allocations, original = traces["native"]
    replacements, port = traces["port"]

    def split_allocations(events):
        layout, content = [], []
        for event in events:
            layout.append({k: v for k, v in event.items() if k != "hash"})
            content.append(event["hash"])
        return layout, content

    layout, initial = split_allocations(allocations)
    other_layout, other_initial = split_allocations(replacements)
    allocation_diff = first_difference(layout, other_layout)
    initial_diff = first_difference(initial, other_initial)
    changes = []
    for index, (left, right) in enumerate(zip(original, port)):
        delta = first_difference(left, right)
        if delta:
            clip, sample = divmod(index, count + 1)
            change = dict(clip=clip, sample=sample - 1, difference=delta)
            if pixels:
                change["first_pass"] = first_pass_difference(root, traces, index)
            changes.append(change)
    avi = [difference(a, b) for a, b in zip(clips["native"], clips["port"])]
    checks = dict(allocations_equal=allocation_diff is None,
                  initial_contents_equal=initial_diff is None, recording_equal=not changes,
                  reset_released=all(r["lost"] == 0 for r in runs.values()),
                  restored=all(r["before_reset"] == r["restored"] > 0 for r in runs.values()),
                  shutdown_equal=runs["native"]["shutdown"] == runs["port"]["shutdown"],
                  all_released=all(r["unload"] == 0 for r in runs.values()),
                  last_avi_equal=all(not item["pixels"] for item in avi))
    return dict(runs=runs, checks=checks, allocation_difference=allocation_diff,
                initial_difference=initial_diff, frame_differences=changes, last_avi=avi)


def main():
    from mmd_gui import prepare
    from run_gui_parity import machine

    parser = argparse.ArgumentParser(description=__doc__)
    for option in ("audit", "original", "data", "project", "output"):
        parser.add_argument("--" + option, type=Path, required=True)
    parser.add_argument("--rounds", type=int, default=2)
    parser.add_argument("--pixels", action="store_true",
                        help="save shaders, quads and raw level-zero surfaces for float comparison")
    parser.add_argument("--fps", type=int, choices=VIDEO_RATES, default=60)
    args = parser.parse_args()
    if not 2 <= args.rounds <= 1000:
        parser.error("choose 2 to 1000 rounds")
    audit = args.audit.resolve()
    engine = args.original.resolve()
    source = audit.with_name("MMDxShow.dll")
    arch = machine(audit)
    if machine(engine) != arch or machine(source) != arch:
        parser.error("expected matching audit, MMEffect and MMDxShow architectures")
    args.output.mkdir(parents=True, exist_ok=True)
    root = Path(tempfile.mkdtemp(prefix=arch + "-", dir=args.output)).resolve()
    print(root, flush=True)
    project = root / "assigned.pmm"
    size = fixture(root, args.project.resolve(), None)["render_size"]

    def hashes():
        return {p.name: sha256(p.read_bytes()) for p in
                (audit, engine, source, project, project.with_suffix(".emm"))}

    inputs = hashes()
    for side in ("native", "port"):
        folder = root / side
        folder.mkdir()
        with runtime_directory(root) as temp:
            exe = prepare(audit, args.data, source, temp / "app", size)
            command = [exe, project, str(args.rounds), "record", str(args.fps), folder / "trace.csv"]
            if side == "native":
                command.append(engine)
            if args.pixels:
                command.append("--pixels")
            with (folder / "runs.csv").open("wb") as log:
                subprocess.run(command, cwd=exe.parent, check=True, stdout=log,
                               timeout=300 + args.rounds * 120)
            shutil.move(exe.parent / "audit.avi", folder / "audit.avi")
        if inputs != hashes():
            raise RuntimeError(f"{side} inputs changed during capture")
    result = evaluate(root, size, args.rounds, args.fps, pixels=args.pixels)
    result.update(inputs=inputs, fps=args.fps, rounds=args.rounds, size=size)
    (root / "report.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    print(json.dumps(result["checks"]))
    return 0 if all(result["checks"].values()) else 1


if __name__ == "__main__":
    raise SystemExit(main())
