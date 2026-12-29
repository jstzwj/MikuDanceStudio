"""Compare time-dependent PMM rendering through the MMD 9.32 GUI."""

import argparse
import json
import shutil
import time

import win32con as win
import win32gui as gui

from compare_gui_exports import (compare_frames, difference, first_difference, load, load_video,
                                 peak_errors, recording_samples, timeline_samples)
from freeze_scene_compare import inspect_pmm, sha256
from gui_model_pair import SIDES, add_arguments, capture_pair
from mmd_gui import Application, item, read, send, write
from run_gui_parity import (FRAME, HEIGHT, LAST, STILL, WIDTH, export_png, export_video,
                            open_project, snapshot)


# name, first and last timeline frame, output rate, playback physics
CLIPS = (("normal", 0, LAST, 30, False), ("half_steps", 0, LAST, 60, False),
         ("subrange", 1, LAST, 24, False), ("physics", 0, LAST, 30, True))


def state(app):
    return dict(snapshot(app), light=[read(item(app.main, i)) for i in range(461, 467)],
                shadow=read(item(app.main, 561)))


def open_scene(app, path):
    open_project(app, path)
    if app.menu(277):
        app.command(277)
        app.wait("disable AA", lambda: not app.menu(277))
    if not app.menu(272) or not app.menu(279):
        raise RuntimeError("expected physics off and self-shadow enabled")


def register_lighting(app, folder):
    app.edit(FRAME, LAST)
    app.edit(461, 92)
    app.edit(464, 0.7)
    send(item(app.main, 468), win.BM_CLICK)
    send(item(app.main, 564), win.BM_CLICK)
    app.edit(561, 6500)
    send(item(app.main, 565), win.BM_CLICK)
    app.edit(FRAME, STILL)
    saved = folder / "animated.pmm"
    app.file(208, saved)
    app.wait("save lighting", lambda: saved.is_file() and saved.name in gui.GetWindowText(app.main))
    send(app.main, win.WM_NULL)
    scene = inspect_pmm(saved.read_bytes())
    for track in (scene["light_keys"], scene["self_shadow"]["keys"]):
        if track["additional_records"] != 1:
            raise RuntimeError(f"expected one new lighting key: {track}")
    return saved


def exercise_playback(app):
    def checked(control):
        return bool(send(item(app.main, control), win.BM_GETCHECK))

    for control, value in ((411, True), (413, False), (414, False)):
        if checked(control) != value:
            send(item(app.main, control), win.BM_CLICK)
    for control, value in ((409, 0), (410, LAST)):
        write(item(app.main, control), value)
    baseline = state(app)
    for _ in range(2):
        send(item(app.main, 408), win.BM_CLICK)
        app.wait("start playback", lambda: checked(408) and not gui.IsWindowEnabled(item(app.main, 409)))
        time.sleep(.55)
        if not checked(408):
            raise RuntimeError("playback ended with looping enabled")
        send(item(app.main, 408), win.BM_CLICK)
        app.wait("stop playback", lambda: not checked(408) and gui.IsWindowEnabled(item(app.main, 409)))
        if state(app) != baseline:
            raise RuntimeError(f"playback did not return to edit frame: {state(app)}")
    send(item(app.main, 411), win.BM_CLICK)


def capture(exe, project, folder, repeats):
    folder.mkdir()
    trace = {}
    with Application(exe) as app:
        open_scene(app, project)
        saved = register_lighting(app, folder)
        trace["registered"] = state(app)
        print(folder.name, "lighting", trace["registered"], flush=True)
        exercise_playback(app)
        trace["stopped"] = state(app)
        for i in range(repeats):
            print(folder.name, "sequence", i, flush=True)
            replay = folder / f"replay_{i}.pmm"
            shutil.copyfile(folder.parent / "original" / saved.name, replay)
            open_scene(app, replay)
            trace[f"reloaded_{i}"] = state(app)
            order = (0, 1, 2, 3, 4, 5, 6) if i % 2 == 0 else (6, 0, 5, 1, 4, 2, 3)
            for frame in order:
                app.edit(FRAME, frame)
                key = f"seek_{i}_{frame}"
                before = trace[key] = state(app)
                if before["frame"] != frame or not before["options"]["physics_disabled"]:
                    raise RuntimeError(f"unexpected seek: {before}")
                print(key, before["light"], before["shadow"], flush=True)
                export_png(app, folder / f"{key}.png")
                after = state(app)
                if after != before:
                    raise RuntimeError(f"PNG changed frame {frame}: {first_difference(before, after)}")
            app.edit(FRAME, STILL)
            for name, first, last, fps, physics in CLIPS:
                print(folder.name, name, i, flush=True)
                if physics:
                    app.command(269)
                    app.wait("playback physics", lambda: app.menu(269))
                before = state(app)
                key = f"{name}_{i}"
                trace[key] = export_video(app, folder / f"{key}.avi", first=first, last=last, fps=fps)
                after = trace[key + "_restored"] = state(app)
                if before != after:
                    raise RuntimeError(f"{key} restore: {first_difference(before, after)}")
                if physics:
                    app.command(272)
                    app.wait("disable physics", lambda: app.menu(272))
    return trace



def evaluate(root, repeats):
    traces = {side: json.loads((root / side / "trace.json").read_text()) for side in SIDES}
    registered = [inspect_pmm((root / side / "animated.pmm").read_bytes()) for side in SIDES]
    checks = dict(gui=traces["original"] == traces["port"],
                  lighting=all(registered[0][key] == registered[1][key]
                               for key in ("light_keys", "self_shadow", "camera_keys")))
    videos = {"seek": {}}
    streams = {}
    alignment = {}
    for side, trace in traces.items():
        states = [trace[f"seek_0_{frame}"] for frame in range(LAST + 1)]
        checks[side + "_motion"] = (len({s["camera"][4] for s in states}) == LAST + 1
                                    and states[0]["light"] != states[-1]["light"]
                                    and states[0]["shadow"] != states[-1]["shadow"]
                                    and all(not s["options"]["antialiasing"] for s in states))
        checks[side + "_restore"] = all(
            trace[f"reloaded_{i}"] == trace["registered"] == trace["stopped"] == states[STILL]
            and all(trace[f"seek_{i}_{frame}"] == state for frame, state in enumerate(states))
            for i in range(repeats))
        videos["seek"][side] = [
            [load(root / side / f"seek_{i}_{frame}.png", require_alpha=True)
             for frame in range(LAST + 1)] for i in range(repeats)]
        for name, first, last, fps, physics in CLIPS:
            clips = videos.setdefault(name, {})[side] = []
            for i in range(repeats):
                stream, frames = load_video(root / side / f"{name}_{i}.avi", WIDTH, HEIGHT,
                                            recording_samples(first, last, fps), fps)
                if streams.setdefault(name, stream) != stream:
                    raise RuntimeError(f"inconsistent stream metadata for {side}/{name}/{i}")
                clips.append(frames)
            checks[f"{side}_{name}_moving"] = all(len({f.rgba for f in frames}) > 1 for frames in clips)
            # Integer seeks, continuous AVI and a physics-enabled replay are distinct paths.
            for baseline in (("normal",) if physics else ("seek", "normal")):
                if baseline == name:
                    continue
                pairs = []
                for frame, sample in timeline_samples(first, last, fps).items():
                    for i, frames in enumerate(clips):
                        delta = difference(videos[baseline][side][i][frame], frames[sample])
                        pairs.append(dict(frame=frame, sample=sample, repeat=i, **delta))
                alignment[f"{side}_{baseline}_vs_{name}"] = pairs
                if physics:
                    checks[side + "_physics_visible"] = all(
                        any(pair["pixels"] for pair in pairs if pair["repeat"] == i)
                        for i in range(repeats))
    results = {}
    for name, sides in videos.items():
        row = results[name] = compare_frames(*(sides[side] for side in SIDES))
        row["peak_errors"] = peak_errors(row["frames"])
        checks[name + "_exact"] = row["exact_equal"]
        print(name, row["first_different_frame"], row["first_stable_difference_frame"],
              row["first_disjoint_frame"], row["peak_errors"]["cross_pairs"], flush=True)
    return dict(checks=checks, animated_pmm=sha256((root / "original/animated.pmm").read_bytes()),
                first_gui_difference=first_difference(*traces.values()),
                comparisons=results, streams=streams, alignment=alignment)


def capture_probe(exe, project, folder, repeats):
    """Start each run in a fresh process and reset the rigid bodies at frame zero."""
    folder.mkdir()
    trace = {}
    for i in range(repeats):
        with Application(exe) as app:
            open_scene(app, project)
            app.edit(FRAME, 0)
            for name, fps in (("half_steps", 60), ("physics", 30)):
                print(folder.name, name, i, flush=True)
                if name == "physics":
                    app.command(269)
                    app.wait("playback physics", lambda: app.menu(269))
                    send(app.main, win.WM_COMMAND, 268)
                key = f"{name}_{i}"
                before = trace[key] = state(app)
                export_video(app, folder / f"{key}.avi", fps=fps)
                if state(app) != before:
                    raise RuntimeError(f"probe failed to restore {key}")
    return trace


def evaluate_probe(root, repeats):
    results = {}
    for name, fps in (("half_steps", 60), ("physics", 30)):
        count = recording_samples(0, LAST, fps)
        result = compare_frames(*(
            [load_video(root / side / f"{name}_{i}.avi", WIDTH, HEIGHT, count, fps)[1]
             for i in range(repeats)] for side in SIDES))
        result["peak_errors"] = peak_errors(result["frames"])
        print(name, result["peak_errors"])
        results[name] = result
    return dict(comparisons=results, checks={k: v["exact_equal"] for k, v in results.items()})


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    add_arguments(parser)
    parser.add_argument("--probe", action="store_true",
                        help="use original/animated.pmm from a previous run and reset physics at frame 0")
    args = parser.parse_args()
    root, report = capture_pair(parser, args, capture_probe if args.probe else capture)
    report.update((evaluate_probe if args.probe else evaluate)(root, args.repeats))
    report["checks"]["gui"] = report["gui_equal"]
    (root / "report.json").write_text(json.dumps(report, indent=2) + "\n")
    print(report["checks"])
    return 0 if all(report["checks"].values()) else 1


if __name__ == "__main__":
    raise SystemExit(main())
