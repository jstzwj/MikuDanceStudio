"""Repeat the same MMD project with the two GUI sampling switches isolated."""

import argparse
import json
from pathlib import Path
import shutil
import tempfile

from compare_gui_exports import compare, compare_frames, load, load_video, peak_errors
from freeze_scene_compare import inspect_pmm, sha256
from mmd_gui import Application, prepare
from run_gui_parity import (FPS, FRAME, HEIGHT, LAST, STILL, WIDTH, export_png, export_video,
                            machine, open_project, snapshot)


# Change one switch at a time, then sample the defaults again in a fresh process.
SWEEP = {"default": (True, True), "no_aa": (False, True), "linear": (False, False),
         "aa_linear": (True, False), "restored": (True, True)}
RESTART = {"reopened": SWEEP["default"]}
MODES = {**SWEEP, **RESTART}


def same_view(trace):
    baseline = trace["default"]
    for name, (aa, mip) in MODES.items():
        options = dict(baseline["options"], antialiasing=aa, physics_disabled=True)
        if trace[name] != dict(baseline, options=options, frame=STILL, mipmap=mip):
            return False
    return True


def capture(exe, project, folder, modes, repeats):
    trace = {}
    with Application(exe) as app:
        open_project(app, project)
        for name, (aa, mip) in modes.items():
            print(folder.name, name, flush=True)
            for command, enabled in [(277, aa), (298, mip)]:
                if app.menu(command) != enabled:
                    app.command(command)
                    app.wait("sampling switch", lambda: app.menu(command) == enabled)
            path = folder / name
            path.mkdir()
            for i in range(repeats):
                app.edit(FRAME, STILL)
                state = snapshot(app)
                state["mipmap"] = app.menu(298)
                if trace.setdefault(name, state) != state:
                    raise RuntimeError(f"view changed while repeating {name}")
                export_png(app, path / f"{i}.png")
                export_video(app, path / f"{i}.avi", False)
    return trace


def measure(root, modes, repeats):
    def paths(side, ext):
        return [root / side / mode / f"{i}.{ext}" for mode in modes for i in range(repeats)]

    sides = ("original", "port")
    png = compare(*[[load(p, require_alpha=True) for p in paths(side, "png")] for side in sides])
    avi = compare_frames(*[[load_video(p, WIDTH, HEIGHT, LAST + 1, FPS)[1]
                            for p in paths(side, "avi")] for side in sides])
    return dict(png=png, avi=avi, peak_errors=dict(png=peak_errors([png]),
                                                   avi=peak_errors(avi["frames"])))


def evaluate(root, trace, repeats):
    modes = {name: measure(root, [name], repeats) for name in MODES}
    modes["default_and_restored"] = measure(root, ["default", "restored"], repeats)
    modes["across_processes"] = measure(root, ["default", "restored", "reopened"], repeats)
    return dict(modes=modes, same_view=all(same_view(steps) for steps in trace.values()),
                gui_equal=trace["original"] == trace["port"])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--original", type=Path, required=True)
    parser.add_argument("--port", type=Path, required=True)
    parser.add_argument("--project", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--repeats", type=int, default=3)
    args = parser.parse_args()
    original, port = args.original.resolve(), args.port.resolve()
    arch = machine(original)
    data = original.parent / "Data"
    inputs = {"original": (original, data / "MMDxShow.dll"),
              "port": (port, port.parent / "MMDxShow.dll")}
    if args.repeats < 2 or original.samefile(port) or any(
            machine(p) != arch for pair in inputs.values() for p in pair):
        parser.error("use two distinct applications of the same architecture and at least two repeats")
    if not all(shutil.which(t) for t in ("ffmpeg", "ffprobe")):
        parser.error("install ffmpeg and ffprobe")
    raw = args.project.read_bytes()
    scene = inspect_pmm(raw)
    if (scene["render_size"] != [WIDTH, HEIGHT] or scene["physics_mode"] != 0
            or scene["current_frame"] != STILL or not scene["models"]):
        parser.error("expected a model scene saved by run_gui_parity.py at frame 3, physics off")
    args.output.mkdir(parents=True, exist_ok=True)
    root = Path(tempfile.mkdtemp(prefix=f"{arch}-", dir=args.output)).resolve()
    print(root, flush=True)
    project = root / "shared.pmm"
    project.write_bytes(raw)
    trace = {}
    hashes = {}
    for side, (binary, source) in inputs.items():
        folder = root / side
        folder.mkdir()
        hashes[side] = dict(exe=sha256(binary.read_bytes()), filter=sha256(source.read_bytes()))
        trace[side] = {}
        for modes in (SWEEP, RESTART):
            with tempfile.TemporaryDirectory(dir=root) as temp:
                exe = prepare(binary, data, source, Path(temp) / side, (WIDTH, HEIGHT))
                trace[side].update(capture(exe, project, folder, modes, args.repeats))
        (folder / "trace.json").write_text(json.dumps(trace[side], indent=2))
    report = dict(architecture=arch, inputs=hashes, shared_pmm=sha256(raw),
                  **evaluate(root, trace, args.repeats))
    (root / "report.json").write_text(json.dumps(report, indent=2) + "\n")
    for name, result in report["modes"].items():
        print(name, result["peak_errors"]["avi"])
    exact = all(result[k]["exact_equal"] for result in report["modes"].values()
                for k in ("png", "avi"))
    return 0 if report["same_view"] and report["gui_equal"] and exact else 1


if __name__ == "__main__":
    raise SystemExit(main())
