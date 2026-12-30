"""Trace offscreen target lifetimes and buffer passes on a common MMD host.

Each engine gets a clean runtime and a sequence of recordings. By default the
first recording warms up the device and the next N repeat the same frame rate.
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
    extra_losses = []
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
            elif operation == "lost" and "before_reset" not in lifetime:
                extra_losses.append(dict(frame=frame, live=int(event["live"])))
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
    if extra_losses:
        lifetime["unexpected_device_losses"] = extra_losses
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


def clip_timeline(rates):
    return [(clip, sample) for clip, fps in enumerate(rates)
            for sample in range(-1, recording_samples(0, 6, fps))]


def recreated_inputs(folder, allocations, frames, timeline):
    """Compare content and interface reuse independently at clip boundaries."""
    path = folder / "trace.objects.csv"
    with path.open(newline="") as stream:
        objects = list(csv.DictReader(stream))
    if len(objects) != len(allocations):
        raise ValueError(f"{path}: incomplete object trace")
    for i, (obj, event) in enumerate(zip(objects, allocations), 1):
        if obj["id"] != event["id"] or int(obj["id"]) != i or not (
                0 <= int(obj["previous_texture"]) < i and 0 <= int(obj["previous_surface"]) < i):
            raise ValueError(f"{path}: invalid object history at allocation {i}")

    result = []
    for index, (clip, sample) in enumerate(timeline):
        if not clip or sample != -1:
            continue
        previous = frames[index - 1]
        outputs = defaultdict(list)
        for j, draw in enumerate(previous["passes"]):
            target = draw["pass"]["targets"][0]
            outputs[tuple(target["desc"][:3]), target["hash"]].append(dict(draw=j, id=draw["id"]))

        seen = set()
        for j, draw in enumerate(frames[index]["passes"]):
            for slot, texture, digest, *_ in draw["inputs"]:
                if texture <= previous["created"] or texture in seen:
                    continue
                seen.add(texture)
                event = allocations[texture - 1]
                if digest != event["hash"]:
                    continue
                obj = objects[texture - 1]
                desc = tuple(int(event[k]) for k in ("width", "height", "format"))
                result.append(dict(clip=clip, draw=j, slot=slot, id=texture, hash=digest,
                                   previous_texture=int(obj["previous_texture"]),
                                   previous_surface=int(obj["previous_surface"]),
                                   matching_outputs=outputs.get((desc, digest), [])))
            seen.add(draw["id"])
    return result


def read_writers(folder, frames):
    # Keep instance serials local to the device. Compare bytecode across processes.
    with (folder / "trace.csv").open(newline="") as stream:
        order = [row["frame"] for row in csv.DictReader(stream) if row["operation"] == "record"]
    indexed = defaultdict(list)
    fullscreen = defaultdict(list)
    instances = defaultdict(set)
    with (folder / "trace.writers.csv").open(newline="") as stream:
        for row in csv.DictReader(stream):
            frame = row.pop("frame")
            instances[row["shader"]].add(int(row.pop("instance")))
            if row["start"]:
                indexed[frame].append(row)
            else:
                fullscreen[frame].append(row["shader"])
    if list(fullscreen) != order or not set(indexed).issubset(order):
        raise ValueError(f"{folder}: incomplete writer trace")
    for key, frame in zip(order, frames):
        if fullscreen[key] != [draw["pass"]["ps"] for draw in frame["passes"]]:
            raise ValueError(f"{folder}: inconsistent shaders at frame {key}")
    return [indexed[key] for key in order], {k: sorted(v) for k, v in instances.items()}


def compare_writers(root, traces, timeline, runs):
    writers = {}
    for side, (_, frames) in traces.items():
        writers[side], runs[side]["shader_instances"] = read_writers(root / side, frames)
    changes = []
    for (clip, sample), left, right in zip(timeline, writers["native"], writers["port"]):
        if len(left) != len(right):
            changes.append(dict(clip=clip, sample=sample, counts=[len(left), len(right)]))
            continue
        for i, (a, b) in enumerate(zip(left, right)):
            if a == b:
                continue
            change = dict(clip=clip, sample=sample, draw=i, native=a, port=b)
            # The first unequal draw may itself be reading different scene color.
            if a["before"] == b["before"] and a["after"] != b["after"]:
                targets = [traces[side][0][int(row["id"]) - 1]
                           for side, row in (("native", a), ("port", b))]
                desc = [[int(t[k]) for k in ("width", "height", "format")] for t in targets]
                if desc[0] == desc[1]:
                    images = [(root / side / "pixels" / (row["after"] + ".raw")).read_bytes()
                              for side, row in (("native", a), ("port", b))]
                    change["output"] = float_difference(*images, desc[0] + [0])
            changes.append(change)
            break
    return changes


def evaluate(root, size, rounds, fps, *, pixels=False, sequence=None, writers=False):
    rates = sequence or [fps] * (rounds + 1)
    timeline = clip_timeline(rates)
    runs = {}
    traces = {}
    for side in ("native", "port"):
        folder = root / side
        allocations, frames, lifetime = read_trace(folder, len(timeline))
        traces[side] = allocations, frames
        runs[side] = dict(allocations=len(allocations), recording_frames=len(frames),
                          passes=sum(len(f["passes"]) for f in frames),
                          live=sorted({f["live"] for f in frames}), **lifetime,
                          repeated_input_variations=repeated_inputs(frames))
        if pixels and (folder / "trace.objects.csv").exists():
            runs[side]["recreated_inputs"] = recreated_inputs(folder, allocations, frames, timeline)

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
            clip, sample = timeline[index]
            change = dict(clip=clip, sample=sample, difference=delta)
            if pixels:
                change["first_pass"] = first_pass_difference(root, traces, index)
            changes.append(change)
    def compare_clip(name, rate):
        count = recording_samples(0, 6, rate)
        left, right = [load_video(root / side / name, *size, count, rate)[1]
                       for side in ("native", "port")]
        return [difference(a, b) for a, b in zip(left, right)]

    avi = compare_clip("audit.avi", rates[-1])
    checks = dict(allocations_equal=allocation_diff is None,
                  initial_contents_equal=initial_diff is None, recording_equal=not changes,
                  reset_released=all(r["lost"] == 0 for r in runs.values()),
                  restored=all(r["before_reset"] == r["restored"] > 0 for r in runs.values()),
                  shutdown_equal=runs["native"]["shutdown"] == runs["port"]["shutdown"],
                  all_released=all(r["unload"] == 0 for r in runs.values()),
                  last_avi_equal=all(not item["pixels"] for item in avi))
    result = dict(runs=runs, checks=checks, allocation_difference=allocation_diff,
                  initial_difference=initial_diff, frame_differences=changes, last_avi=avi)
    if any(r.get("unexpected_device_losses") for r in runs.values()):
        checks["uninterrupted"] = False
    if writers:
        result["writer_differences"] = compare_writers(root, traces, timeline, runs)
        checks["writers_equal"] = not result["writer_differences"]
    if sequence:
        earlier = [compare_clip(f"audit-{i}.avi", rate) for i, rate in enumerate(rates[:-1])]
        result.update(sequence=rates, earlier_avis=earlier)
        checks["all_avis_equal"] = checks["last_avi_equal"] and all(
            not item["pixels"] for clip in earlier for item in clip)
    return result


def main():
    from mmd_gui import prepare
    from run_gui_parity import machine

    parser = argparse.ArgumentParser(description=__doc__)
    for option in ("audit", "original", "data", "project", "output"):
        parser.add_argument("--" + option, type=Path, required=True)
    parser.add_argument("--rounds", type=int, help="repetitions after warm-up (default 2)")
    parser.add_argument("--pixels", action="store_true",
                        help="save shaders, quads and raw level-zero surfaces for float comparison")
    parser.add_argument("--writers", action="store_true",
                        help="also trace FP16 indexed draws and pixel shader instances (requires --pixels)")
    parser.add_argument("--fps", type=int, choices=VIDEO_RATES, help="fixed rate (default 60)")
    parser.add_argument("--sequence", type=int, nargs="+", choices=VIDEO_RATES,
                        help="record these rates in order, including the first clip, and compare every AVI")
    args = parser.parse_args()
    if args.writers and not args.pixels:
        parser.error("--writers requires --pixels")
    if args.sequence:
        if args.rounds is not None or args.fps is not None:
            parser.error("--sequence replaces --rounds and --fps")
        args.rounds = len(args.sequence) - 1
        if not 3 <= len(args.sequence) <= 1001:
            parser.error("choose 3 to 1001 rates")
        rates = ",".join(map(str, args.sequence))
    else:
        if args.rounds is None:
            args.rounds = 2
        if not 2 <= args.rounds <= 1000:
            parser.error("choose 2 to 1000 rounds")
        args.fps = args.fps or 60
        rates = str(args.fps)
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
            command = [exe, project, str(args.rounds), "record", rates, folder / "trace.csv"]
            if side == "native":
                command.append(engine)
            if args.writers:
                command.append("--writers")
            if args.pixels:
                command.append("--pixels")
            with (folder / "runs.csv").open("wb") as log:
                subprocess.run(command, cwd=exe.parent, check=True, stdout=log,
                               timeout=300 + args.rounds * 120)
            shutil.move(exe.parent / "audit.avi", folder / "audit.avi")
            if args.sequence:
                for i in range(args.rounds):
                    shutil.move(exe.parent / f"audit-{i}.avi", folder)
        if inputs != hashes():
            raise RuntimeError(f"{side} inputs changed during capture")
    result = evaluate(root, size, args.rounds, args.fps, pixels=args.pixels, sequence=args.sequence,
                      writers=args.writers)
    result.update(inputs=inputs, size=size)
    if not args.sequence:
        result.update(fps=args.fps, rounds=args.rounds)
    (root / "report.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    print(json.dumps(result["checks"]))
    return 0 if all(result["checks"].values()) else 1


if __name__ == "__main__":
    raise SystemExit(main())
