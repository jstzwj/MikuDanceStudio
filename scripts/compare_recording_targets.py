"""Trace offscreen target lifetimes and buffer passes on a common MMD host.

Each engine gets a clean runtime, a warm-up recording and N subsequent recordings.
The first draw of each clip is the pre-roll. Keep strict output comparison even
when one engine produces different results for the same observed inputs.
"""

import argparse
from collections import defaultdict
import csv
import json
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


def repeated_inputs(frames):
    """Group by observed draw inputs, ignoring texture identity across recreations."""
    seen = {}
    variations = {}
    for i, frame in enumerate(frames):
        for j, draw in enumerate(frame["passes"]):
            state = draw["pass"]
            if not draw["inputs"] or len(draw["inputs"]) != sum(t is not None for t in state["textures"]):
                continue
            inputs = [[slot, *values] for slot, _, *values in draw["inputs"]]
            targets = [t and t["desc"] for t in state["targets"]]
            key = json.dumps([draw["quad"], draw["viewport"], inputs, dict(state, targets=targets)],
                             sort_keys=True)
            output = [t and t["hash"] for t in state["targets"]]
            first = seen.setdefault(key, (i, j, output))
            if first[2] != output and key not in variations:
                variations[key] = dict(first=first, other=(i, j, output), shader=state["ps"])
    return list(variations.values())


def evaluate(root, size, rounds, fps):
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
            changes.append(dict(clip=clip, sample=sample - 1, difference=delta))
    pixels = [difference(a, b) for a, b in zip(clips["native"], clips["port"])]
    checks = dict(allocations_equal=allocation_diff is None,
                  initial_contents_equal=initial_diff is None, recording_equal=not changes,
                  reset_released=all(r["lost"] == 0 for r in runs.values()),
                  restored=all(r["before_reset"] == r["restored"] > 0 for r in runs.values()),
                  shutdown_equal=runs["native"]["shutdown"] == runs["port"]["shutdown"],
                  all_released=all(r["unload"] == 0 for r in runs.values()),
                  last_avi_equal=all(not item["pixels"] for item in pixels))
    return dict(runs=runs, checks=checks, allocation_difference=allocation_diff,
                initial_difference=initial_diff, frame_differences=changes, last_avi=pixels)


def main():
    from mmd_gui import prepare
    from run_gui_parity import machine

    parser = argparse.ArgumentParser(description=__doc__)
    for option in ("audit", "original", "data", "project", "output"):
        parser.add_argument("--" + option, type=Path, required=True)
    parser.add_argument("--rounds", type=int, default=2)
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
            with (folder / "runs.csv").open("wb") as log:
                subprocess.run(command, cwd=exe.parent, check=True, stdout=log,
                               timeout=300 + args.rounds * 120)
            shutil.move(exe.parent / "audit.avi", folder / "audit.avi")
        if inputs != hashes():
            raise RuntimeError(f"{side} inputs changed during capture")
    result = evaluate(root, size, args.rounds, args.fps)
    result.update(inputs=inputs, fps=args.fps, rounds=args.rounds, size=size)
    (root / "report.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    print(json.dumps(result["checks"]))
    return 0 if all(result["checks"].values()) else 1


if __name__ == "__main__":
    raise SystemExit(main())
