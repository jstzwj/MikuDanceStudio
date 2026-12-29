"""Compare repeated PMD/PMX overlap captures before and after exchanging their draw order."""

import argparse
import json
from pathlib import Path
import tempfile

from compare_gui_exports import compare, load, peak_errors
from freeze_scene_compare import inspect_pmm, sha256
from mmd_gui import Application, combo_labels, item, prepare
from run_gui_parity import (FRAME, HEIGHT, STILL, WIDTH, YAW, export_png, machine, open_project,
                            snapshot, swap_model_order)


VIEWS = {"effect": (True, False), "effect_half": (True, True),
         "fixed_half": (False, True), "fixed": (False, False)}
ORDERS = ("forward", "reverse", "restored")
SIDES = ("original", "port")


def capture(exe, project, folder, repeats):
    folder.mkdir()
    trace = {}
    with Application(exe) as app:
        open_project(app, project)
        selector = item(app.main, 436)
        labels = combo_labels(selector)
        if len(labels) != 3 or labels[1] == labels[2]:
            raise RuntimeError("expected two distinct models in the selector")
        app.edit(FRAME, STILL)
        app.edit(YAW, 75)
        baseline = snapshot(app)
        if baseline["frame"] != STILL or float(baseline["camera"][4]) != 75:
            raise RuntimeError("expected frame 3 at 75 degrees")
        for view, (shadow, half) in VIEWS.items():
            for command, enabled in ((277, False), (279, shadow), (214, half)):
                if app.menu(command) != enabled:
                    app.command(command)
                    app.wait("render option", lambda: app.menu(command) == enabled)
            options = dict(baseline["options"], self_shadow=shadow, antialiasing=False,
                           physics_disabled=True)
            for order in ORDERS:
                if order != "forward":
                    swap_model_order(app)
                app.edit(FRAME, STILL)
                app.edit(YAW, 75)
                expected = [labels[0], labels[2], labels[1]] if order == "reverse" else labels
                name = f"{view}_{order}"
                print(folder.name, name, flush=True)
                for i in range(repeats):
                    state = snapshot(app)
                    if (state != dict(baseline, options=options) or app.menu(214) != half
                            or combo_labels(selector) != expected):
                        raise RuntimeError(f"wrong view or order at {name}: {state}")
                    trace[name] = dict(state=state, half=half, labels=expected)
                    export_png(app, folder / f"{name}_{i}.png")
                    if (snapshot(app) != state or app.menu(214) != half
                            or combo_labels(selector) != expected):
                        raise RuntimeError(f"view changed during {name} export")
    return trace


def order_pixels(forward, reverse):
    """Locate pixels whose observed RGBA sets do not overlap between draw orders."""
    if not forward or not reverse:
        raise ValueError("both orders need samples")
    images = [*forward, *reverse]
    if any((image.width, image.height) != (WIDTH, HEIGHT) for image in images):
        raise ValueError("unexpected capture dimensions")
    pixels = zip(*(memoryview(image.rgba).cast("I") for image in images))
    split = len(forward)
    return {i for i, values in enumerate(pixels) if set(values[:split]).isdisjoint(values[split:])}


def check_positions(images, view, single_sample):
    masks = {side: order_pixels(images[side, "forward"] + images[side, "restored"],
                                images[side, "reverse"]) for side in SIDES}
    if single_sample:
        pair = [[load(single_sample / f"{view}_{order}.png", require_alpha=True)]
                for order in ("forward", "reverse")]
        masks["single_sample"] = order_pixels(*pair)
    shared = set.intersection(*masks.values())
    unmatched = set.union(*masks.values()) - shared
    return dict(counts={name: len(mask) for name, mask in masks.items()},
                common=len(shared), unmatched=len(unmatched),
                examples=[(p % WIDTH, p // WIDTH) for p in sorted(unmatched)[:10]])


def evaluate(root, repeats, single_sample=None):
    result = {}
    for view in VIEWS:
        images = {(side, order): [load(root / side / f"{view}_{order}_{i}.png", require_alpha=True)
                                  for i in range(repeats)] for side in SIDES for order in ORDERS}
        pairs = {order: compare(*(images[side, order] for side in SIDES)) for order in ORDERS}
        forward = {side: images[side, "forward"] + images[side, "restored"] for side in SIDES}
        pairs["forward_and_restored"] = compare(*(forward[side] for side in SIDES))
        changes = {side: compare(forward[side], images[side, "reverse"]) for side in SIDES}
        restored = {side: compare(images[side, "forward"], images[side, "restored"])
                    for side in SIDES}
        result[view] = dict(pairs=pairs, order_change=changes, recovery=restored,
                            order_positions=check_positions(images, view, single_sample),
                            peak_errors=peak_errors(pairs.values()))
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("original", "port", "project", "output"):
        parser.add_argument("--" + arg, required=True, type=Path)
    parser.add_argument("--single-sample", type=Path,
                        help="matched images from scene_blending_test --output")
    parser.add_argument("--repeats", type=int, default=3)
    args = parser.parse_args()
    original, port = args.original.resolve(), args.port.resolve()
    arch = machine(original)
    if args.repeats < 2 or original.samefile(port) or machine(port) != arch:
        parser.error("use two distinct applications of the same architecture and at least two repeats")
    raw = args.project.read_bytes()
    scene = inspect_pmm(raw)
    if (scene["render_size"] != [WIDTH, HEIGHT] or scene["physics_mode"] != 0
            or scene["current_frame"] != STILL or len(scene["models"]) != 2):
        parser.error("expected a two-model shared.pmm from run_gui_parity.py")
    args.output.mkdir(parents=True, exist_ok=True)
    root = Path(tempfile.mkdtemp(prefix=f"{arch}-", dir=args.output)).resolve()
    print(root, flush=True)
    project = root / "shared.pmm"
    project.write_bytes(raw)
    trace, hashes = {}, {}
    data = original.parent / "Data"
    for side, binary in zip(SIDES, (original, port)):
        source = (data if side == "original" else port.parent) / "MMDxShow.dll"
        hashes[side] = dict(exe=sha256(binary.read_bytes()), filter=sha256(source.read_bytes()))
        with tempfile.TemporaryDirectory(dir=root) as temp:
            exe = prepare(binary, data, source, Path(temp) / side, (WIDTH, HEIGHT))
            trace[side] = capture(exe, project, root / side, args.repeats)
            (root / side / "trace.json").write_text(json.dumps(trace[side], indent=2))
    views = evaluate(root, args.repeats, args.single_sample)
    report = dict(architecture=arch, inputs=hashes, shared_pmm=sha256(raw), views=views,
                  gui_equal=trace["original"] == trace["port"])
    report["overlap_verified"] = all(
        not views[view]["order_positions"]["unmatched"] and
        (not half or views[view]["order_positions"]["common"] > 0)
        for view, (_, half) in VIEWS.items())
    (root / "report.json").write_text(json.dumps(report, indent=2) + "\n")
    for view, row in views.items():
        print(view, row["peak_errors"]["cross_pairs"])
    exact = all(pair["exact_equal"] for row in views.values()
                for key in ("pairs", "recovery") for pair in row[key].values())
    return 0 if report["gui_equal"] and report["overlap_verified"] and exact else 1


if __name__ == "__main__":
    raise SystemExit(main())
