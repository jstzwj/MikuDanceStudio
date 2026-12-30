"""Compare MME assignment, recovery and PMM/EMM reloads in two isolated GUI runtimes.

Use a PMM v2 with absolute asset paths and its matching EMM. The control EMM must
change only explicit [Effect] assignments to none. Exit 1 preserves any RGBA
difference, including variation between repeated exports of the same scene.
Use --sequence-only instead of --control to isolate consecutive PNG exports
from one project load. Export indices start at zero, matching the filenames.
With --queue-next the next command is posted on a file write notification.
The host may still draw an editor frame before the command reaches its queue.
Use --avi FIRST LAST for short, repeated AVI Raw clips in a single session.
Each rate is decoded and checked independently, including fractional frames.
Use --stress FRAMES to compare longer 30 fps clips and partial recordings
without retaining decoded video in memory. This mode requires psutil and
the Windows GPU Process Memory performance counters.
"""

import argparse
from contextlib import contextmanager
from fractions import Fraction
from itertools import combinations
import json
from pathlib import Path
import re
import shutil
import tempfile
import time

from compare_gui_exports import (compare, compare_frames, compare_layer, first_difference, load,
                                 load_video, peak_errors, recording_samples)
from compare_project_saves import difference as project_difference
from freeze_scene_compare import inspect_emm, inspect_pmm, sha256


SIDES = ("original", "port")
INPUTS = ("assigned", "unassigned", "restored")
STAGES = (*INPUTS, "saved", "cross")
PLUGINS = ("d3d9.dll", "MMHack.dll", "MMEffect.dll")
VIDEO_RATES = (24, 30, 60)


@contextmanager
def runtime_directory(root):
    runtime = tempfile.TemporaryDirectory(dir=root)
    try:
        yield Path(runtime.name)
    finally:
        # Windows can briefly retain an image mapping for the original d3d9.dll
        # after the GUI process has signaled exit.
        for delay in (.05, .1, .2, .4, .8):
            try:
                runtime.cleanup()
                break
            except PermissionError:
                time.sleep(delay)
        else:
            runtime.cleanup()


def check_control(mapping, control):
    assigned = inspect_emm(mapping)
    disabled = inspect_emm(control)
    changed = []
    for key, value in assigned["Effect"].items():
        if (re.fullmatch(r"(?:Pmd|Acs)\d+(?:\[\d+\])?", key)
                and key.partition("[")[0] in assigned["Object"]
                and value.lower() != "none" and disabled["Effect"].get(key) == "none"):
            assigned["Effect"][key] = "none"
            changed.append(key)
    if not changed or assigned != disabled:
        raise ValueError("control must only disable explicit main effect assignments")
    return changed


def fixture(root, path, control):
    body = path.read_bytes()
    mapping = path.with_suffix(".emm").read_bytes()
    scene = inspect_pmm(body)
    if not scene["models"]:
        raise ValueError("expected a PMM with models")
    for obj in scene["models"] + scene["accessories"]:
        asset = Path(obj["path"])
        if not asset.is_absolute() or not asset.is_file():
            raise ValueError(f"expected an existing absolute asset path: {asset}")
    if control is not None:
        check_control(mapping, control)
    for name in (INPUTS if control is not None else ("assigned",)):
        pmm = root / (name + ".pmm")
        pmm.write_bytes(body)
        pmm.with_suffix(".emm").write_bytes(control if name == "unassigned" else mapping)
    return scene


def menu_state(app):
    return {str(i): app.menu(i) for i in (40001, 40005, 40022)}


def export_series(app, paths, queue_next):
    """Yield completed exports for view checks, keeping those checks out of the queued interval."""
    from run_gui_parity import ExportDialogError, export_png

    if not queue_next:
        for index, path in enumerate(paths):
            export_png(app, path)
            yield index
        return

    import time
    import win32con as win
    import win32event
    import win32file
    import win32gui as gui

    def dialog():
        window = app.window("#32770")
        if window and gui.GetWindowText(window) == "MikuMikuEffect":
            raise ExportDialogError(window)
        return window

    changes = win.FILE_NOTIFY_CHANGE_LAST_WRITE | win.FILE_NOTIFY_CHANGE_SIZE
    watch = win32file.FindFirstChangeNotification(str(paths[0].parent), False, changes)
    try:
        app.command(276)
        for index, path in enumerate(paths):
            prompt = app.wait("PNG output dialog", dialog)
            if index:
                # The next modal dialog holds the render loop while the previous
                # view is checked. No synchronous queries between save and post.
                yield index - 1
            app.submit_path(prompt, path)
            deadline = time.monotonic() + 90
            while True:
                if win32event.WaitForSingleObject(watch, 250) == win32event.WAIT_OBJECT_0:
                    win32file.FindNextChangeNotification(watch)
                if path.is_file() and path.stat().st_size:
                    if index + 1 < len(paths):
                        app.command(276)
                    break
                if app.process.poll() is not None:
                    raise RuntimeError(f"application exited while writing {path}")
                if time.monotonic() > deadline:
                    raise TimeoutError(f"waiting for {path}: {app.describe()}")
                try:
                    window = dialog()
                    if window and window != prompt:
                        raise ExportDialogError(window)
                except gui.error as error:
                    if error.winerror != 1400:
                        raise
        app.wait("finish queued exports", lambda: not app.window("RecWindow")
                 and gui.IsWindowEnabled(app.main))
    finally:
        win32file.FindCloseChangeNotification(watch)
    yield len(paths) - 1


def record_clips(app, folder, repeats, size, first, last, frame_rates=VIDEO_RATES, *, expect_error=None):
    from compare_gui_motion import state
    from run_gui_parity import export_video

    trace = {"initial": state(app)}
    for fps in frame_rates:
        for i in range(repeats):
            name = f"record_{fps}_{i}"
            print(folder.name, name, flush=True)
            settings = export_video(app, folder / (name + ".avi"), fps=fps, first=first,
                                    last=last, size=size, timeout=240)
            if expect_error:
                raise RuntimeError(f"{folder.name} recorded {name} despite expected {expect_error}")
            restored = state(app)
            trace[name] = dict(settings=settings, restored=restored)
            if restored != trace["initial"]:
                raise RuntimeError(f"{name} restore: {first_difference(trace['initial'], restored)}")
    return trace


def capture(exe, root, side, repeats, *, stages=STAGES, expect_error=None, queue_next=False,
            video=None, stress=None):
    import win32con as win
    import win32gui as gui
    from mmd_gui import Application, send
    from run_gui_parity import open_project, snapshot

    folder = root / side
    folder.mkdir()
    trace = {}
    with Application(exe) as app:
        app.wait("MMEffect menu", lambda: gui.GetMenuState(gui.GetMenu(app.main), 40005,
                                                           win.MF_BYCOMMAND) not in (-1, 0xffffffff))
        print(side, "MMEffect", menu_state(app), flush=True)
        if not app.menu(40022):
            app.command(40022)
            app.wait("EMM auto-save", lambda: app.menu(40022))
        if app.menu(40001):
            app.command(40001)
            app.wait("disable auto-reload", lambda: not app.menu(40001))
        saved = folder / "saved.pmm"
        for name in stages:
            if name == "cross" and side == "original":
                continue
            print(side, name, flush=True)
            if name == "saved":
                app.file(208, saved)
                app.wait("save PMM / EMM", lambda: saved.is_file() and saved.with_suffix(".emm").is_file()
                         and saved.name in gui.GetWindowText(app.main))
                send(app.main, win.WM_NULL)
                project = folder / "reopen.pmm"
                copy_project(saved, project)
            elif name == "cross":
                project = root / "original" / "saved.pmm"
            else:
                project = root / (name + ".pmm")
            open_project(app, project, timeout=240)
            if not app.menu(272):
                app.command(272)
                app.wait("disable physics", lambda: app.menu(272))
            if app.menu(277):
                app.command(277)
                app.wait("disable antialiasing", lambda: not app.menu(277))
            before = trace[name] = dict(frame=snapshot(app), menu=menu_state(app))
            if stress:
                from mme_recording import record_session
                trace["recordings"] = record_session(app, folder, *stress, repeats)
                continue
            if video:
                trace["recordings"] = record_clips(app, folder, repeats, *video, expect_error=expect_error)
                continue
            paths = [folder / f"{name}_{i}.png" for i in range(repeats)]
            for i in export_series(app, paths, queue_next):
                if expect_error:
                    raise RuntimeError(f"{side} exported a PNG despite expected {expect_error}")
                if before != dict(frame=snapshot(app), menu=menu_state(app)):
                    raise RuntimeError(f"view changed during {side}/{name}/{i}")
    (folder / "trace.json").write_text(json.dumps(trace, indent=2))


def copy_project(source, destination):
    for suffix in (".pmm", ".emm"):
        shutil.copyfile(source.with_suffix(suffix), destination.with_suffix(suffix))


def input_hashes(original, port, mme, root, inputs=INPUTS):
    data = original.parent / "Data"
    files = dict(original=original, port=port, original_xshow=data / "MMDxShow.dll",
                 port_xshow=port.parent / "MMDxShow.dll")
    files.update({name: mme / name for name in PLUGINS})
    for name in inputs:
        for suffix in (".pmm", ".emm"):
            files[name + suffix] = root / (name + suffix)
    return {name: sha256(path.read_bytes()) for name, path in files.items()}


def export_sequence(report):
    """Read the ordered pairs already measured by compare(), without matching by closest image."""
    count = len(report["original"])
    pairs = report["cross_pairs"]
    steps = [dict(index=i, cross=pairs[i * count + i],
                  matching_port_indices=[j for j in range(count) if not pairs[i * count + j]["pixels"]])
             for i in range(count)]
    first = {}
    for side in SIDES:
        for (i, j), pair in zip(combinations(range(count), 2), report[side + "_repeats"]):
            if j == i + 1:
                steps[j][side] = pair
        first[side] = next((step["index"] for step in steps[1:] if step[side]["pixels"]), None)
    first["cross"] = next((step["index"] for step in steps if step["cross"]["pixels"]), None)
    return dict(first_difference=first, steps=steps,
                same_index_max_pixels=max(step["cross"]["pixels"] for step in steps),
                same_index_max_rgba=[max(step["cross"]["max_rgba"][i] for step in steps)
                                     for i in range(4)])


def evaluate(root, repeats, *, stages=STAGES):
    traces = [json.loads((root / side / "trace.json").read_text()) for side in SIDES]
    captures = {}
    for side in SIDES:
        for name in stages:
            if side == "original" and name == "cross":
                continue
            captures[side, name] = [load(root / side / f"{name}_{i}.png", require_alpha=True)
                                    for i in range(repeats)]

    views = {}
    comparisons = {}
    for name in stages:
        source = "saved" if name == "cross" else name
        views[name] = first_difference(traces[0][source], traces[1][name])
        comparisons[name] = compare(captures["original", source], captures["port", name])
    sequences = {name: export_sequence(report) for name, report in comparisons.items()}
    peaks = peak_errors(comparisons.values())
    if stages == ("assigned",):
        report = comparisons["assigned"]
        checks = dict(views_equal=not any(views.values()),
                      first_exports_equal=report["cross_pairs"][0]["pixels"] == 0,
                      same_index_exports_equal=sequences["assigned"]["first_difference"]["cross"] is None,
                      all_exports_equal=report["exact_equal"])
        return dict(checks=checks, view_differences=views, sequences=sequences,
                    peaks=peaks, comparisons=comparisons)

    mapping = (root / "assigned.emm").read_bytes()
    changed = check_control(mapping, (root / "unassigned.emm").read_bytes())
    expected = inspect_emm(mapping)
    project_delta = project_difference(*(root / side / "saved.pmm" for side in SIDES))
    saved = [(root / side / "saved.emm").read_bytes() for side in SIDES]
    entries = [inspect_emm(data) for data in saved]
    for side, trace in zip(SIDES, traces):
        for name in ("unassigned", "restored", "saved"):
            views[f"{side}_{name}"] = first_difference(trace["assigned"], trace[name])
        for name in ("restored", "saved"):
            comparisons[f"{side}_{name}"] = compare(captures[side, "assigned"], captures[side, name])

    layers = [compare_layer(*(captures[side, stage][i] for side in SIDES
                              for stage in ("unassigned", "assigned"))) for i in range(repeats)]
    # A change between two individual exports can be caused by the effect's own animation.
    distinct = {}
    for side in SIDES:
        effect = compare(captures[side, "unassigned"], captures[side, "assigned"])
        distinct[side] = effect["disjoint_observed_rgba_pixels"]
    checks = dict(views_equal=not any(views.values()),
                  effect_visible=all(distinct.values()),
                  assignments_retained=all(doc.get("Effect", {}).get(key) == expected["Effect"][key]
                                           for doc in entries for key in changed),
                  saved_project_equal=project_delta is None,
                  saved_mapping_equal=entries[0] == entries[1],
                  saved_mapping_bytes_equal=saved[0] == saved[1],
                  first_exports_equal=all(item["cross_pairs"][0]["pixels"] == 0
                                          for item in comparisons.values()),
                  all_exports_equal=all(item["exact_equal"] for item in comparisons.values()))
    return dict(checks=checks, view_differences=views, assignments=changed, distinct_pixels=distinct,
                saved_project_difference=project_delta,
                saved_mapping_difference=first_difference(*entries), layers=layers,
                sequences=sequences, peaks=peaks, comparisons=comparisons)


def last_change(clip):
    """Index from which all remaining RGBA samples match the final image."""
    for i in range(len(clip) - 2, -1, -1):
        if clip[i].rgba != clip[-1].rgba:
            return i + 1
    return 0


def evaluate_clips(root, repeats, size, first, last, frame_rates=VIDEO_RATES):
    traces = [json.loads((root / side / "trace.json").read_text()) for side in SIDES]
    view = first_difference(*traces)
    rates = {}
    for fps in frame_rates:
        count = recording_samples(first, last, fps)
        streams = []
        clips = {side: [] for side in SIDES}
        for side in SIDES:
            for i in range(repeats):
                path = root / side / f"record_{fps}_{i}.avi"
                stream, frames = load_video(path, *size, count, fps)
                streams.append(stream)
                clips[side].append(frames)
        report = compare_frames(clips["original"], clips["port"])
        mismatches = []
        for n, frame in enumerate(report["frames"]):
            position = first + Fraction(30 * n, fps)
            frame["timeline_frame"] = str(position)
            frame["timeline_seconds"] = str(position / 30)
            frame["sequence"] = export_sequence(frame)
            for step in frame["sequence"]["steps"]:
                if step["cross"]["pixels"]:
                    mismatches.append(dict(sample=n, repeat=step["index"]))
        tails = {side: [last_change(c) for c in clips[side]] for side in SIDES}
        rates[fps] = dict(report, streams=streams, constant_tail_from=tails,
                          same_index_mismatches=mismatches, peaks=peak_errors(report["frames"]))
    checks = dict(views_equal=view is None,
                  streams_equal=all(s == r["streams"][0] for r in rates.values() for s in r["streams"]),
                  same_index_exports_equal=not any(r["same_index_mismatches"] for r in rates.values()),
                  all_exports_equal=all(r["exact_equal"] for r in rates.values()))
    return dict(checks=checks, view_difference=view, first=first, last=last, repeats=repeats, rates=rates)


def main():
    from mmd_gui import prepare
    from run_gui_parity import ExportDialogError, machine

    parser = argparse.ArgumentParser(description=__doc__)
    for label in ("original", "mme", "port", "project", "output"):
        parser.add_argument("--" + label, type=Path, required=True)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--control", type=Path)
    mode.add_argument("--sequence-only", action="store_true")
    mode.add_argument("--avi", nargs=2, type=int, metavar=("FIRST", "LAST"),
                      help="repeat an inclusive range at 24, 30 and 60 fps using AVI Raw")
    parser.add_argument("--avi-rates", type=int, choices=VIDEO_RATES, nargs="+",
                        help="select AVI frame rates in capture order (default 24 30 60)")
    mode.add_argument("--stress", type=int, metavar="FRAMES",
                      help="record long 30 fps clips, interrupt, resume and sample Windows GPU memory")
    parser.add_argument("--queue-next", action="store_true",
                        help="post the next PNG command on the previous file's write notification")
    parser.add_argument("--repeats", type=int, default=2)
    parser.add_argument("--expect-error", help="compare the first export's MME error instead of pixels")
    args = parser.parse_args()
    if args.stress is not None and (args.stress <= 4 or args.expect_error):
        parser.error("--stress requires frames after the stop request and successful exports")
    if args.avi_rates and (not args.avi or len(set(args.avi_rates)) != len(args.avi_rates)):
        parser.error("--avi-rates requires --avi and distinct rates")
    if args.avi and not 0 <= args.avi[0] <= args.avi[1]:
        parser.error("expected 0 <= FIRST <= LAST")
    if args.queue_next and (not args.sequence_only or args.expect_error):
        parser.error("--queue-next requires --sequence-only and successful PNG exports")
    original, port = args.original.resolve(), args.port.resolve()
    data = original.parent / "Data"
    arch = machine(original)
    if args.repeats < 2 or port.samefile(original) or machine(port) != arch:
        parser.error("use two programs of the same architecture and two or more captures")
    args.output.mkdir(parents=True, exist_ok=True)
    root = Path(tempfile.mkdtemp(prefix=arch + "-", dir=args.output)).resolve()
    print(root, flush=True)
    stages = STAGES if args.control else ("assigned",)
    inputs = INPUTS if args.control else ("assigned",)
    scene = fixture(root, args.project.resolve(), args.control.read_bytes() if args.control else None)
    video = (scene["render_size"], *args.avi, args.avi_rates or VIDEO_RATES) if args.avi else None
    stress = (scene["render_size"], args.stress) if args.stress else None
    hashes = input_hashes(original, port, args.mme, root, inputs)
    (root / "inputs.json").write_text(json.dumps(hashes, indent=2))
    errors = {}
    for side, binary in zip(SIDES, (original, port)):
        source = (data if side == "original" else port.parent) / "MMDxShow.dll"
        with runtime_directory(root) as temp:
            exe = prepare(binary, data, source, temp / side, scene["render_size"])
            if side == "original":
                for plugin in PLUGINS:
                    path = args.mme / plugin
                    if machine(path) != arch:
                        parser.error("MME DLL architecture mismatch")
                    shutil.copyfile(path, exe.parent / plugin)
            try:
                capture(exe, root, side, args.repeats, stages=stages, expect_error=args.expect_error,
                        queue_next=args.queue_next, video=video, stress=stress)
            except ExportDialogError as error:
                (root / side / "error.txt").write_text(error.detail, encoding="utf-8")
                if (not args.expect_error or error.title != "MikuMikuEffect"
                        or args.expect_error not in error.detail):
                    raise
                errors[side] = error.detail
            if input_hashes(original, port, args.mme, root, inputs) != hashes:
                raise RuntimeError(f"{side} inputs changed during capture")
    if args.expect_error:
        result = dict(checks=dict(error_equal=errors["original"] == errors["port"]), errors=errors)
    elif stress:
        from mme_recording import evaluate_session
        result = evaluate_session(root, *stress, args.repeats)
    elif video:
        result = evaluate_clips(root, args.repeats, *video)
        for fps, rate in result["rates"].items():
            print(fps, "fps", len(rate["frames"]), "samples per clip,",
                  len(rate["same_index_mismatches"]), "same-index mismatches")
    else:
        result = evaluate(root, args.repeats, stages=stages)
        print(json.dumps(result["sequences"]["assigned"]["first_difference"]))
    result["queue_next"] = args.queue_next
    (root / "report.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    print(json.dumps(result["checks"]))
    return 0 if all(result["checks"].values()) else 1


if __name__ == "__main__":
    raise SystemExit(main())
