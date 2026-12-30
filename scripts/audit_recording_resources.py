"""Measure process and heap usage in a private copy of the recording audit build."""

import argparse
import csv
import json
from pathlib import Path
import subprocess
import tempfile

from compare_gui_mme import fixture, runtime_directory
from freeze_scene_compare import sha256
from mme_recording import frame_hashes


PHASES = ("editor", "window", "codecs", "graph", "readback", "record", "save")
COUNTERS = ("private", "heap_bytes", "heap_blocks", "handles", "gdi", "user", "cached_surface",
            "instances", "targets", "log_bytes")


def summarize(stream, rounds):
    """Keep startup cost separate from growth after the first use of each subsystem."""
    rows = csv.DictReader(stream)
    if rows.fieldnames != ["phase", "iteration", *COUNTERS]:
        raise ValueError("unexpected resource counters")
    result = {}
    previous = None
    for phase in (*PHASES, "settled"):
        samples = {}
        for index in ((1, 5, 15) if phase == "settled" else range(rounds + 1)):
            row = next(rows, None)
            if not row or row["phase"] != phase or row["iteration"] != str(index):
                raise ValueError(f"missing or out-of-order sample {phase} {index}")
            samples[index] = {key: int(row[key]) for key in COUNTERS}
        first = next(iter(samples.values()))
        last = samples[next(reversed(samples))]
        summary = result[phase] = {}
        for key in COUNTERS:
            summary[key] = dict(first=first[key], last=last[key],
                                peak=max(s[key] for s in samples.values()),
                                change=last[key] - first[key],
                                entry_change=first[key] - previous[key] if previous else None)
        previous = last
    if next(rows, None) is not None:
        raise ValueError("unexpected trailing resource sample")
    return result


def main():
    from mmd_gui import prepare
    from run_gui_parity import machine

    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--audit", type=Path, required=True, help="recording_resource_audit.exe")
    parser.add_argument("--data", type=Path, required=True, help="MMD Data directory")
    parser.add_argument("--project", type=Path, required=True, help="PMM with matching EMM")
    parser.add_argument("--control", type=Path, help="same EMM with explicit effects disabled")
    parser.add_argument("--rounds", type=int, default=24)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    if not 2 <= args.rounds <= 1000:
        parser.error("choose 2 to 1000 rounds")
    binary = args.audit.resolve()
    source = binary.with_name("MMDxShow.dll")
    arch = machine(binary)
    if machine(source) != arch:
        parser.error("MMDxShow architecture mismatch")

    args.output.mkdir(parents=True, exist_ok=True)
    root = Path(tempfile.mkdtemp(prefix=arch + "-", dir=args.output)).resolve()
    print(root, flush=True)
    scene = fixture(root, args.project.resolve(), args.control.read_bytes() if args.control else None)
    size = scene["render_size"]
    report = dict(architecture=arch, size=size, rounds=args.rounds, runs={})
    inputs = [binary, source]
    cases = ("unassigned", "assigned") if args.control else ("assigned",)
    for name in cases:
        inputs.extend(root / (name + suffix) for suffix in (".pmm", ".emm"))

    def hashes():
        return {p.name: sha256(p.read_bytes()) for p in inputs}

    report["inputs"] = hashes()
    for name in cases:
        samples = root / (name + ".csv")
        with runtime_directory(root) as temp:
            exe = prepare(binary, args.data, source, temp / "app", size)
            with samples.open("wb") as stream:
                subprocess.run([exe, root / (name + ".pmm"), str(args.rounds)], cwd=exe.parent,
                               check=True, stdout=stream, timeout=300 + args.rounds * 60)
            frames = frame_hashes(exe.parent / "audit.avi", size, 7, False)
        if hashes() != report["inputs"]:
            raise RuntimeError("audit inputs changed during measurement")
        with samples.open(newline="", encoding="ascii") as stream:
            phases = summarize(stream, args.rounds)
        report["runs"][name] = dict(phases=phases, last_clip_bgra=frames)
        for phase, counters in phases.items():
            print(name, phase, *(f"{k}={counters[k]['change']:+}" for k in
                                 ("private", "heap_bytes", "handles")), flush=True)
        (root / "report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")


if __name__ == "__main__":
    main()
