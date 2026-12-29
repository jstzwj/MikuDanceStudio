"""Compare MME assignment, recovery and PMM/EMM reloads in two isolated GUI runtimes.

Use a PMM v2 with absolute asset paths and its matching EMM. The control EMM must
change only explicit [Effect] assignments to none. Exit 1 preserves any RGBA
difference, including variation between repeated exports of the same scene.
Use --sequence-only instead of --control to isolate consecutive PNG exports
from one project load. Export indices start at zero, matching the filenames.
"""

import argparse
from itertools import combinations
import json
from pathlib import Path
import re
import shutil
import tempfile

from compare_gui_exports import compare, compare_layer, first_difference, load, peak_errors
from compare_project_saves import difference as project_difference
from freeze_scene_compare import inspect_emm, inspect_pmm, sha256


SIDES = ("original", "port")
INPUTS = ("assigned", "unassigned", "restored")
STAGES = (*INPUTS, "saved", "cross")
PLUGINS = ("d3d9.dll", "MMHack.dll", "MMEffect.dll")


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


def capture(exe, root, side, repeats, *, stages=STAGES, expect_error=None):
    import win32con as win
    import win32gui as gui
    from mmd_gui import Application, send
    from run_gui_parity import export_png, open_project, snapshot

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
            for i in range(repeats):
                export_png(app, folder / f"{name}_{i}.png")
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
    return dict(first_difference=first, steps=steps)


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


def main():
    from mmd_gui import prepare
    from run_gui_parity import ExportDialogError, machine

    parser = argparse.ArgumentParser(description=__doc__)
    for label in ("original", "mme", "port", "project", "output"):
        parser.add_argument("--" + label, type=Path, required=True)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--control", type=Path)
    mode.add_argument("--sequence-only", action="store_true")
    parser.add_argument("--repeats", type=int, default=2)
    parser.add_argument("--expect-error", help="compare the first export's MME error instead of pixels")
    args = parser.parse_args()
    original, port = args.original.resolve(), args.port.resolve()
    data = original.parent / "Data"
    arch = machine(original)
    if args.repeats < 2 or port.samefile(original) or machine(port) != arch:
        parser.error("use two programs of the same architecture and two or more captures")
    args.output.mkdir(parents=True, exist_ok=True)
    root = Path(tempfile.mkdtemp(prefix=arch + "-", dir=args.output)).resolve()
    print(root, flush=True)
    stages = ("assigned",) if args.sequence_only else STAGES
    inputs = ("assigned",) if args.sequence_only else INPUTS
    scene = fixture(root, args.project.resolve(), args.control.read_bytes() if args.control else None)
    hashes = input_hashes(original, port, args.mme, root, inputs)
    (root / "inputs.json").write_text(json.dumps(hashes, indent=2))
    errors = {}
    for side, binary in zip(SIDES, (original, port)):
        source = (data if side == "original" else port.parent) / "MMDxShow.dll"
        with tempfile.TemporaryDirectory(dir=root) as temp:
            exe = prepare(binary, data, source, Path(temp) / side, scene["render_size"])
            if side == "original":
                for plugin in PLUGINS:
                    path = args.mme / plugin
                    if machine(path) != arch:
                        parser.error("MME DLL architecture mismatch")
                    shutil.copyfile(path, exe.parent / plugin)
            try:
                capture(exe, root, side, args.repeats, stages=stages, expect_error=args.expect_error)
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
    else:
        result = evaluate(root, args.repeats, stages=stages)
        print(json.dumps(result["sequences"]["assigned"]["first_difference"]))
    (root / "report.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    print(json.dumps(result["checks"]))
    return 0 if all(result["checks"].values()) else 1


if __name__ == "__main__":
    raise SystemExit(main())
