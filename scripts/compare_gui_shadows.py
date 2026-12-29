"""Check outline, ground shadow and self-shadow changes in two isolated MMD applications."""

import argparse
import json

import win32con as win
import win32gui as gui

from compare_gui_exports import compare, compare_layer, first_difference, load, peak_errors
from freeze_scene_compare import inspect_pmm
from gui_model_pair import SIDES, add_arguments, capture_pair
from mmd_gui import Application, choose, item, read, send, write
from run_gui_parity import FRAME, STILL, export_png, open_project, snapshot

# Width for both models, ground projection, projection blending, self-shadow mode and range.
VIEWS = {
    "base": (1, True, True, 1, 8875),
    "opaque_ground": (1, True, False, 1, 8875),
    "no_ground": (1, False, True, 1, 8875),
    "no_edges": (0, False, True, 1, 8875),
    "thin": (.5, False, True, 1, 8875),
    "thick": (2, False, True, 1, 8875),
    "mode2": (1, False, True, 2, 8875),
    "near": (1, False, True, 2, 6500),
    "fixed": (1, False, True, 0, 8875),
    "fixed_no_edges": (0, False, True, 0, 8875),
    "fixed_ground": (1, True, True, 0, 8875),
    "restored": (1, True, True, 1, 8875),
}

# Only change one control between the images used for each visible contribution.
LAYERS = {
    "ground": ("no_ground", "base"),
    "ground_blend": ("base", "opaque_ground"),
    "outline": ("no_edges", "no_ground"),
    "half_width": ("no_edges", "thin"),
    "double_width": ("no_edges", "thick"),
    "shadow_mode": ("no_ground", "mode2"),
    "shadow_range": ("mode2", "near"),
    "fixed_outline": ("fixed_no_edges", "fixed"),
    "fixed_ground": ("fixed", "fixed_ground"),
    "self_shadow": ("fixed", "no_ground"),
}


def set_edges(app, old, new):
    selector = item(app.main, 436)
    for index in (1, 2):
        choose(selector, index)
        app.command(253)
        dialog = app.wait("edge thickness", lambda: app.window("#32770"))
        field = app.wait("edge edit", lambda: gui.GetDlgItem(dialog, 646))
        if float(read(field)) != old:
            raise RuntimeError(f"model {index} expected thickness {old}, got {read(field)}")
        write(field, new)
        send(field, win.WM_KEYDOWN, win.VK_RETURN, 1)
        if send(item(dialog, 647), win.WM_USER) != int(100 * new):
            raise RuntimeError("edge slider did not follow edit")
        send(dialog, win.WM_COMMAND, win.IDCANCEL)
        app.wait("close edge dialog", lambda: not gui.IsWindow(dialog))
    choose(selector, 0)


def capture(exe, project, folder, repeats):
    folder.mkdir()
    trace = {}
    with Application(exe) as app:
        open_project(app, project)
        initial = snapshot(app)
        previous = 1
        for name, (edge, ground, blend, mode, distance) in VIEWS.items():
            print(folder.name, name, flush=True)
            if edge != previous:
                set_edges(app, previous, edge)
                previous = edge
            app.edit(FRAME, STILL)
            for command, value in [(277, False), (279, True), (221, ground), (254, blend)]:
                if app.menu(command) != value:
                    app.command(command)
                    app.wait("menu toggle", lambda: app.menu(command) == value)
            send(item(app.main, 562 + mode), win.BM_CLICK)
            app.edit(561, distance)

            def state():
                return dict(view=snapshot(app), mode=[send(item(app.main, c), win.BM_GETCHECK)
                                                      for c in (562, 563, 564)],
                            distance=float(read(item(app.main, 561))), blend=app.menu(254))

            before = trace[name] = state()
            view = before["view"]
            if (any(view[k] != initial[k] for k in ("window", "client", "camera", "fov"))
                    or view["frame"] != STILL or view["options"]["antialiasing"]
                    or not view["options"]["physics_disabled"] or not view["options"]["self_shadow"]
                    or view["options"]["ground_shadow"] != ground or before["blend"] != blend
                    or before["distance"] != distance or before["mode"] != [int(i == mode) for i in range(3)]):
                raise RuntimeError(f"unexpected {name} state: {before}")
            for i in range(repeats):
                export_png(app, folder / f"{name}_{i}.png")
                after = state()
                if after != before:
                    raise RuntimeError(f"view changed during {name} export: {after}")
        # Thickness edits dirty the project. Save a private copy before exiting.
        saved = folder / "restored.pmm"
        app.file(208, saved)
        app.wait("save edited project", lambda: saved.exists() and saved.stat().st_size)
    return trace


def evaluate(root, repeats):
    images = {(side, name): [load(root / side / f"{name}_{i}.png", require_alpha=True)
                             for i in range(repeats)] for name in VIEWS for side in SIDES}
    pairs = {name: compare(*(images[side, name] for side in SIDES)) for name in VIEWS}
    recovery = {side: compare(images[side, "base"], images[side, "restored"]) for side in SIDES}
    layers = {
        label: [compare_layer(*(images[side, name][i] for side in SIDES for name in views))
                for i in range(repeats)]
        for label, views in LAYERS.items()
    }
    verified = all(row["original_pixels"] and not row["delta_mismatch"]
                   for rows in layers.values() for row in rows)
    scene = inspect_pmm((root / "shared.pmm").read_bytes())
    restored = {side: first_difference(scene, inspect_pmm((root / side / "restored.pmm").read_bytes()))
                for side in SIDES}
    return dict(pairs=pairs, recovery=recovery, peak_errors=peak_errors(pairs.values()),
                layers=layers, layers_verified=verified, restored_difference=restored)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    add_arguments(parser)
    args = parser.parse_args()
    root, report = capture_pair(parser, args, capture)
    report.update(evaluate(root, args.repeats))
    (root / "report.json").write_text(json.dumps(report, indent=2) + "\n")
    print(report["peak_errors"])
    exact = all(pair["exact_equal"] for key in ("pairs", "recovery") for pair in report[key].values())
    print("layers verified", report["layers_verified"], "restored PMM", report["restored_difference"])
    restored = not any(report["restored_difference"].values())
    return 0 if report["gui_equal"] and exact and report["layers_verified"] and restored else 1


if __name__ == "__main__":
    raise SystemExit(main())
