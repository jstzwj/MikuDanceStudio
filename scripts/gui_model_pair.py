"""Stage a shared two-model PMM and matching clean MMD runtimes for GUI comparisons."""

import json
from pathlib import Path
import tempfile

from freeze_scene_compare import inspect_pmm, sha256
from mmd_gui import prepare
from run_gui_parity import HEIGHT, STILL, WIDTH, machine

SIDES = ("original", "port")


def add_arguments(parser):
    for arg in ("original", "port", "project", "output"):
        parser.add_argument("--" + arg, required=True, type=Path)
    parser.add_argument("--repeats", type=int, default=3)


def matching_traces(root):
    original, port = (json.loads((root / side / "trace.json").read_text()) for side in SIDES)
    return bool(original) and original == port


def capture_pair(parser, args, capture):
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
    hashes = {}
    data = original.parent / "Data"
    for side, binary in zip(SIDES, (original, port)):
        source = (data if side == "original" else port.parent) / "MMDxShow.dll"
        hashes[side] = dict(exe=sha256(binary.read_bytes()), filter=sha256(source.read_bytes()))
        with tempfile.TemporaryDirectory(dir=root) as temp:
            exe = prepare(binary, data, source, Path(temp) / side, (WIDTH, HEIGHT))
            trace = capture(exe, project, root / side, args.repeats)
            (root / side / "trace.json").write_text(json.dumps(trace, indent=2))
    return root, dict(architecture=arch, inputs=hashes, shared_pmm=sha256(raw),
                      gui_equal=matching_traces(root))
