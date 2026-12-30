"""Replay the same MMD 9.32 desktop edits and exports in two isolated applications."""

import argparse
import json
from pathlib import Path
import shutil
import struct
import tempfile

import win32con as win
import win32gui as gui

from compare_gui_exports import (compare, compare_frames, difference, first_difference, load,
                                 load_video, peak_errors, recording_samples)
from compare_project_saves import difference as project_difference
from freeze_scene_compare import inspect_pmm, sha256
from gui_model_scene import check_models, describe_models, prepare_models, reload_project
from mmd_gui import Application, children, choose, combo_labels, item, prepare, read, send, write


WIDTH, HEIGHT = 320, 180
STILL, LAST, FPS = 3, 6, 30
# Two overlapping, double-sided triangles with distinct depths and opacity.
MESH = """xof 0303txt 0032
Mesh {
 6;
 -0.89;0.43;0.16;,0.18;0.50;0.01;,0.06;1.72;-0.21;,
 -0.21;0.63;-0.25;,0.93;0.43;0.00;,0.45;1.47;-0.42;;
 4;
 3;0,2,1;,3;0,1,2;,3;3,5,4;,3;3,4,5;;
 MeshNormals {
  1;0.0;0.0;-1.0;;
  4;3;0,0,0;,3;0,0,0;,3;0,0,0;,3;0,0,0;;
 }
 MeshMaterialList {
  2;4;0,0,1,1;;
  Material {1.0;0.2;0.05;1.0;;4.0;0.0;0.0;0.0;;0.2;0.06;0.03;;}
  Material {0.1;0.5;1.0;0.55;;8.0;0.0;0.0;0.0;;0.0;0.1;0.25;;}
 }
}
"""

# menu_commands.h and panel_controls.hpp
OPTIONS = {"physics_disabled": 272, "grid": 215, "ground_shadow": 221,
           "antialiasing": 277, "self_shadow": 279}
FRAME, FOV, YAW = 417, 448, 548


def machine(path):
    with path.open("rb") as file:
        file.seek(60)
        file.seek(struct.unpack("<I", file.read(4))[0])
        signature, cpu = struct.unpack("<4sH", file.read(6))
    if signature != b"PE\0\0" or cpu not in (0x14c, 0x8664):
        raise ValueError(f"unsupported executable: {path}")
    return "x64" if cpu == 0x8664 else "x86"


def snapshot(app):
    main = app.main
    return dict(window=gui.GetWindowRect(main), client=gui.GetClientRect(main),
                frame=int(read(item(main, FRAME))), fov=int(read(item(main, FOV))),
                camera=[read(item(main, i)) for i in range(544, 551)],
                accessory=read(item(main, 471)),
                options={name: app.menu(cmd) for name, cmd in OPTIONS.items()})


def load_models(app, models, trace):
    selector = item(app.main, 436)
    for index, (path, motion) in enumerate(models):
        app.file(435, path, button=True)
        dialog = app.wait("model information", lambda: app.window("#32770"))
        title = gui.GetWindowText(dialog)
        if "infomation" not in title.lower() or not gui.GetDlgItem(dialog, 2):
            raise RuntimeError(f"unexpected model dialog for {path}: {app.describe()}")
        gui.PostMessage(item(dialog, 1), win.BM_CLICK, 0, 0)
        app.wait("model selected", lambda: send(selector, win.CB_GETCURSEL) == index + 1)
        trace[f"model_{index}"] = dict(title=title, choices=combo_labels(selector),
                                       shadow=send(item(app.main, 440), win.BM_GETCHECK))
        app.file(209, motion)
        # Step through the timeline via posted button clicks. A synchronous
        # seek can overtake the end of the common dialog's import handler.
        for frame in range(1, STILL + 1):
            app.click(419)
            app.wait(f"advance to {frame}", lambda: read(item(app.main, FRAME)) == str(frame))
        trace[f"pose_{index}"] = dict(frame=read(item(app.main, FRAME)),
                                      morphs=[read(item(app.main, i)) for i in (506, 511, 516, 521)])
        app.edit(FRAME, 0)
    choose(selector, 0)


def edit_scene(app, models, scene, desired, trace):
    for width, height in [(1200, 760), (1280, 800)]:
        gui.SetWindowPos(app.main, 0, 32, 32, width, height, win.SWP_NOZORDER | win.SWP_NOACTIVATE)
        app.wait("resize", lambda: gui.GetWindowRect(app.main) == (32, 32, 32 + width, 32 + height))
        send(app.main, win.WM_NULL)
    if not models:
        mesh = scene.parent.parent / "color.x"
        app.file(472, mesh, button=True)
        app.wait("accessory", lambda: read(item(app.main, 471)) == mesh.name)
    trace["loaded"] = snapshot(app)
    for name, command in OPTIONS.items():
        if app.menu(command) != desired[name]:
            app.command(command)
            app.wait(name, lambda: app.menu(command) == desired[name])
    if models:
        load_models(app, models, trace)
    app.edit(FRAME, LAST)
    app.edit(YAW, 28)
    app.edit(FOV, 22)
    send(item(app.main, 452), win.BM_CLICK)
    trace["registered"] = snapshot(app)
    app.edit(FRAME, STILL)
    trace["interpolated"] = snapshot(app)
    app.file(208, scene)
    app.wait("save project", lambda: scene.is_file() and scene.name in gui.GetWindowText(app.main))
    send(app.main, win.WM_NULL)
    trace["saved"] = inspect_pmm(scene.read_bytes())


def configure_video(app, path, *, fps, first, last, size, switch_codec=False):
    width, height = size
    app.file(223, path)
    dialog = app.wait("AVI-out", lambda: app.window("#32770"))
    combo = app.wait("codec list", lambda: gui.GetDlgItem(dialog, 628))
    app.wait("AVI Raw", lambda: read(combo) == "AVI Raw")
    for control, value in [(609, first), (610, last), (611, fps)]:
        write(item(dialog, control), value)
    labels = combo_labels(combo)
    count = len(labels)
    settings = dict(fields=[int(read(item(dialog, i))) for i in range(609, 614)],
                    wave=send(item(dialog, 614), win.BM_GETCHECK),
                    stereo=send(item(dialog, 806), win.BM_GETCHECK),
                    labels=labels, selected=send(combo, win.CB_GETCURSEL),
                    item_data=[send(combo, win.CB_GETITEMDATA, i) for i in range(count)],
                    settings_enabled=bool(gui.IsWindowEnabled(item(dialog, 724))))
    if (settings["fields"] != [first, last, fps, width, height] or settings["wave"]
            or settings["stereo"] or count < 1 or settings["selected"] != count - 1):
        raise RuntimeError(f"unexpected AVI settings: {settings}")
    # Repeat the baseline before exercising CBN_SELCHANGE and graph teardown.
    if switch_codec:
        codec = next((c for c in ("Microsoft Video 1", "MJPEG Compressor") if c in labels), None)
        settings["switch"] = codec
        if codec:
            choose(combo, labels.index(codec))
            settings["codec_settings_enabled"] = bool(gui.IsWindowEnabled(item(dialog, 724)))
            choose(combo, count - 1)
            if read(combo) != "AVI Raw" or gui.IsWindowEnabled(item(dialog, 724)):
                raise RuntimeError("returning to AVI Raw did not reset codec settings")

    return dialog, settings


def recording_finished(app):
    return (not app.window("RecWindow") and gui.IsWindowVisible(app.main)
            and gui.IsWindowEnabled(app.main) and gui.IsWindowEnabled(item(app.main, 408)))


def export_video(app, path, switch_codec=False, *, fps=FPS, first=0, last=LAST,
                 size=(WIDTH, HEIGHT), timeout=60):
    width, height = size
    frames = recording_samples(first, last, fps)
    dialog, settings = configure_video(app, path, fps=fps, first=first, last=last,
                                       size=size, switch_codec=switch_codec)

    def finished():
        if error := app.window("#32770"):
            if error == dialog:
                return False
            raise ExportDialogError(error)
        return (path.is_file() and path.stat().st_size >= frames * width * height * 4
                and recording_finished(app))

    gui.PostMessage(item(dialog, 1), win.BM_CLICK, 0, 0)
    app.wait("finish recording", finished, timeout=timeout)
    send(app.main, win.WM_NULL)
    return settings


def open_project(app, path, *, timeout=60):
    app.file(205, path)
    app.wait("reopen project", lambda: path.name in gui.GetWindowText(app.main), timeout=timeout)
    send(app.main, win.WM_NULL)


class ExportDialogError(RuntimeError):
    def __init__(self, dialog):
        self.title = gui.GetWindowText(dialog)
        labels = (gui.GetWindowText(c) for c in children(dialog) if gui.GetClassName(c) == "Static")
        self.detail = "\n".join(filter(None, labels))
        super().__init__(f"{self.title} during export: {self.detail}")


def export_png(app, path):
    app.file(276, path)

    def finished():
        if dialog := app.window("#32770"):
            raise ExportDialogError(dialog)
        return (path.is_file() and path.stat().st_size and not app.window("RecWindow")
                and gui.IsWindowEnabled(app.main))

    app.wait("save PNG", finished)


def swap_model_order(app):
    app.command(288)
    dialog = app.wait("model draw order", lambda: app.window("#32770"))
    rows = app.wait("model list", lambda: gui.GetDlgItem(dialog, 628))
    if send(rows, win.LB_GETCOUNT) != 2 or send(rows, win.LB_SETCURSEL, 0) != 0:
        raise RuntimeError("expected two models in the draw-order dialog")
    send(item(dialog, 631), win.BM_CLICK)
    if send(rows, win.LB_GETCURSEL) != 1:
        raise RuntimeError("could not move the first model down")
    gui.PostMessage(item(dialog, 632), win.BM_CLICK, 0, 0)
    app.wait("apply draw order", lambda: not gui.IsWindow(dialog) and gui.IsWindowEnabled(app.main))


def capture_draw_order(app, folder, trace):
    # Look along the line between the two models so the translucent surfaces
    # overlap. Move a row in the draw-order dialog without reloading either model.
    selector = item(app.main, 436)

    def capture_view(order):
        app.edit(FRAME, STILL)
        app.edit(YAW, 75)
        state = snapshot(app)
        if not app.menu(214) or state["frame"] != STILL or float(state["camera"][4]) != 75:
            raise RuntimeError("expected a translucent view at 75 degrees")
        trace[order] = dict(state=state, labels=combo_labels(selector))
        export_png(app, folder / f"{order}.png")
        if snapshot(app) != state:
            raise RuntimeError("view changed during draw-order capture")

    app.command(214)
    app.wait("model transparency", lambda: app.menu(214))
    capture_view("forward")
    swap_model_order(app)
    capture_view("reverse")
    labels = trace["forward"]["labels"]
    if trace["reverse"]["labels"] != [labels[0], labels[2], labels[1]]:
        raise RuntimeError("model selection list did not follow draw order")
    if trace["forward"]["state"] != trace["reverse"]["state"]:
        raise RuntimeError("draw-order views differ")


RELOAD_PHASES = ("before", "missing", "recovered")


def capture_reload(app, folder, models, shared, relative, trace):
    with tempfile.TemporaryDirectory(dir=folder) as temp:
        project, texture = reload_project(shared, models, relative, Path(temp) / "private")
        open_project(app, project)
        backup = Path(temp) / "backup"
        for phase in RELOAD_PHASES:
            if phase == "missing":
                texture.rename(backup)
            elif phase == "recovered":
                backup.rename(texture)
            if phase != "before":
                send(app.main, win.WM_COMMAND, 278, 0)
            app.edit(FRAME, STILL)
            trace[phase] = snapshot(app)
            export_png(app, folder / f"{phase}.png")


def capture(exe, folder, models, shared, repeats, desired, reload_texture):
    trace = {}
    folder.mkdir()
    with Application(exe) as app:
        scene = folder / "scene.pmm"
        edit_scene(app, models, scene, desired, trace)
        if not shared.exists():
            shutil.copyfile(scene, shared)
        open_project(app, shared)
        trace["reopened"] = snapshot(app)
        for button, name in [(419, "next"), (418, "previous")]:
            send(item(app.main, button), win.BM_CLICK)
            trace[name] = snapshot(app)
        for index in range(repeats):
            print(f"{folder.name}: export {index + 1}/{repeats}", flush=True)
            app.edit(FRAME, STILL)
            trace[f"png_{index}"] = snapshot(app)
            export_png(app, folder / f"{index}.png")
            trace[f"avi_{index}"] = export_video(app, folder / f"{index}.avi", index >= 2)
            trace[f"restored_{index}"] = snapshot(app)
        if reload_texture:
            capture_reload(app, folder, models, shared, reload_texture, trace)
        if len(models) == 2:
            capture_draw_order(app, folder, trace)
    return trace


def scene_valid(trace, desired, models):
    still = trace["interpolated"]
    scene = trace["saved"]
    return (trace["registered"]["frame"] == LAST and trace["next"]["frame"] == STILL + 1
            and still["frame"] == scene["current_frame"] == STILL
            and still["fov"] == scene["camera_fov"] == 26 and float(still["camera"][4]) == 14
            and still["options"] == desired
            and scene["render_size"] == [WIDTH, HEIGHT] and scene["physics_mode"] == 0
            and scene["ground_shadow"] == desired["ground_shadow"] and not scene["ground_grid"]
            and scene["self_shadow"]["enabled"] == desired["self_shadow"]
            and scene["last_registered_frame"] == LAST
            and scene["camera_keys"]["additional_records"] == 1
            and scene["accessory_list"] == ([] if models else ["color.x"])
            and check_models(scene, models)
            and trace["reopened"] == trace["previous"] == still
            and all(state == still for key, state in trace.items()
                    if key in RELOAD_PHASES or key.startswith(("png_", "restored_"))))


def compare_states(root, phases):
    images = {phase: [load(root / name / f"{phase}.png", require_alpha=True)
                      for name in ("original", "port")] for phase in phases}
    pairs = {phase: difference(*values) for phase, values in images.items()}
    first = next((phase for phase in phases if pairs[phase]["pixels"]), None)
    baseline = images[phases[0]]
    changed = [difference(a, b) for a, b in zip(baseline, images[phases[1]])]
    result = dict(first_difference=first, pairs=pairs, changed=changed)
    if "recovered" in images:
        result["restored"] = [difference(a, b) for a, b in zip(baseline, images["recovered"])]
    return result


def analyze(root, repeats):
    images, videos, streams, stills = [], [], [], []
    for name in ["original", "port"]:
        images.append([])
        videos.append([])
        for i in range(repeats):
            png = load(root / name / f"{i}.png", require_alpha=True)
            stream, frames = load_video(root / name / f"{i}.avi", WIDTH, HEIGHT, LAST + 1, FPS)
            streams.append(stream)
            images[-1].append(png)
            videos[-1].append(frames)
            stills.append(difference(png, frames[STILL]))
    png = compare(*images)
    avi = compare_frames(*videos)
    project = project_difference(root / "original/scene.pmm", root / "port/scene.pmm")
    checks = dict(project_equal=project is None, streams_equal=all(s == streams[0] for s in streams),
                  motion=len({f.rgba for f in videos[0][0]}) == LAST + 1,
                  transparency=len(set(images[0][0].rgba[3::4])) > 2,
                  still_matches_video=not any(s["pixels"] for s in stills),
                  png_equal=png["exact_equal"], avi_equal=avi["exact_equal"])
    return dict(checks=checks, first_project_difference=project, png=png, avi=avi,
                peak_errors=dict(png=peak_errors([png]), avi=peak_errors(avi["frames"])),
                streams=streams, still_vs_frame=stills)


def control_states(exe):
    stages = {}
    with Application(exe) as app:
        for stage, width, height in (("startup", 1280, 800), ("compact", 1024, 768),
                                     ("wide", 1580, 920), ("japanese", 1240, 780),
                                     ("english", 1320, 810)):
            if stage in ("japanese", "english"):
                send(app.main, win.WM_COMMAND, 260)
            gui.MoveWindow(app.main, 10, 10, width, height, True)
            send(app.main, win.WM_NULL)
            controls = {}
            for hwnd in children(app.main):
                if gui.GetParent(hwnd) != app.main:
                    continue
                identifier = gui.GetDlgCtrlID(hwnd)
                kind = gui.GetClassName(hwnd).lower()
                left, top, right, bottom = gui.GetWindowRect(hwnd)
                x, y = gui.ScreenToClient(app.main, (left, top))
                state = dict(kind=kind, rect=[x, y, right - left, bottom - top],
                             visible=bool(gui.IsWindowVisible(hwnd)),
                             enabled=bool(gui.IsWindowEnabled(hwnd)))
                if stage not in ("compact", "wide"):
                    state["text"] = read(hwnd)
                    if kind == "button":
                        state["checked"] = send(hwnd, win.BM_GETCHECK)
                    elif kind == "combobox":
                        state["selection"] = send(hwnd, win.CB_GETCURSEL)
                if identifier in controls:
                    raise ValueError(f"duplicate main control {identifier}")
                controls[identifier] = state
            stages[stage] = controls
    return stages


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--original", type=Path, required=True)
    parser.add_argument("--port", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--repeats", type=int, default=3,
                        help="exports per app, with codec switching from the third export onward")
    parser.add_argument("--controls-only", action="store_true",
                        help="compare startup, resize and language changes without exporting")
    parser.add_argument("--no-aa", action="store_true")
    parser.add_argument("--models", type=Path, nargs="+", default=[],
                        help="one or two local PMD/PMX models with standard bone and blink names")
    parser.add_argument("--no-self-shadow", action="store_true")
    parser.add_argument("--no-ground-shadow", action="store_true")
    parser.add_argument("--reload-texture", type=Path, metavar="RELATIVE_PATH",
                        help="temporarily remove and restore a diffuse map in a private PMX copy")
    args = parser.parse_args()
    if args.repeats < 2:
        parser.error("at least two exports per application required")
    if len(args.models) > 2:
        parser.error("supply at most two models")
    if args.reload_texture and sum(p.suffix.lower() == ".pmx" for p in args.models) != 1:
        parser.error("--reload-texture requires exactly one PMX")
    original, port = args.original.resolve(), args.port.resolve()
    data = original.parent / "Data"
    inputs = {"original": (original, data / "MMDxShow.dll"),
              "port": (port, port.parent / "MMDxShow.dll")}
    arch = machine(original)
    if any(machine(p) != arch for pair in inputs.values() for p in pair):
        parser.error("both applications and filters must have the same architecture")
    if original.samefile(port):
        parser.error("use distinct executables")
    if not args.controls_only and not all(shutil.which(t) for t in ("ffmpeg", "ffprobe")):
        parser.error("install ffmpeg and ffprobe")
    args.output.mkdir(parents=True, exist_ok=True)
    root = Path(tempfile.mkdtemp(prefix=f"{arch}-", dir=args.output)).resolve()
    print(root, flush=True)
    if args.controls_only:
        states = {}
        with tempfile.TemporaryDirectory(dir=root) as temp:
            for name, (binary, source) in inputs.items():
                exe = prepare(binary, data, source, Path(temp) / name, (640, 360))
                states[name] = control_states(exe)
        mismatch = first_difference(states["original"], states["port"])
        report = dict(architecture=arch, first_gui_difference=mismatch, controls=states)
        (root / "report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
        print(mismatch or "Control states match")
        return int(mismatch is not None)
    mesh, shared = root / "color.x", root / "shared.pmm"
    models = prepare_models(args.models, root, STILL, LAST)
    if not models:
        mesh.write_text(MESH, encoding="ascii")
    desired = dict(physics_disabled=True, grid=False, antialiasing=not args.no_aa,
                   ground_shadow=bool(models) and not args.no_ground_shadow,
                   self_shadow=not args.no_self_shadow)
    traces, hashes = {}, {}
    with tempfile.TemporaryDirectory(dir=root) as temp:
        for name, (binary, source) in inputs.items():
            exe = prepare(binary, data, source, Path(temp) / name, (WIDTH, HEIGHT))
            config = exe.parent / "Data" / "mmconfig.ini"
            hashes[name] = dict(exe=sha256(binary.read_bytes()), filter=sha256(source.read_bytes()),
                                config=sha256(config.read_bytes()))
            traces[name] = capture(exe, root / name, models, shared, args.repeats, desired,
                                   args.reload_texture)
            (root / name / "trace.json").write_text(json.dumps(traces[name], indent=2), encoding="utf-8")
    mismatch = first_difference(traces["original"], traces["port"])
    report = analyze(root, args.repeats)
    if args.reload_texture:
        reload = compare_states(root, RELOAD_PHASES)
        report["texture_reload"] = dict(texture=str(args.reload_texture), **reload)
        report["checks"].update(
            reload_visible=all(pair["pixels"] for pair in reload["changed"]),
            reload_equal=reload["first_difference"] is None,
            reload_restored=all(not pair["pixels"] for pair in reload["restored"]))
    if len(models) == 2:
        order = compare_states(root, ("forward", "reverse"))
        report["draw_order"] = order
        report["checks"].update(order_visible=all(pair["pixels"] for pair in order["changed"]),
                                order_equal=order["first_difference"] is None)
    report["checks"].update(
        gui_equal=mismatch is None,
        same_config=hashes["original"]["config"] == hashes["port"]["config"],
        scene_valid=all(scene_valid(trace, desired, models) for trace in traces.values()))
    report.update(architecture=arch, inputs=hashes, shared_pmm=sha256(shared.read_bytes()),
                  options=desired, models=describe_models(models),
                  mesh=None if models else sha256(mesh.read_bytes()), first_gui_difference=mismatch)
    (root / "report.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(dict(checks=report["checks"], peak_errors=report["peak_errors"],
                          first_gui_difference=mismatch,
                          first_avi_difference=report["avi"]["first_different_frame"])))
    return 0 if all(report["checks"].values()) else 1


if __name__ == "__main__":
    raise SystemExit(main())
