"""Compare native PMM saves for the same scene across repeated load/edit/save cycles."""
from pathlib import Path
import subprocess
import sys
import tempfile

from freeze_scene_compare import inspect_pmm


def project_payload(path):
    data = path.read_bytes()
    padding = []
    fields = inspect_pmm(data, padding=padding)
    # Only the tail after the first NUL in a fixed-width text field is unspecified.
    result = bytearray(data)
    for start, end in padding:
        result[start:end] = bytes(end - start)
    return result, fields


def difference(original_path, port_path):
    original, expected = project_payload(original_path)
    port, actual = project_payload(port_path)
    if original == port:
        return None
    offset = next((i for i, (a, b) in enumerate(zip(original, port)) if a != b),
                  min(len(original), len(port)))
    return {"offset": offset, "original": original[offset:offset + 8].hex(),
            "port": port[offset:offset + 8].hex(),
            "fields": [field for field in expected if expected[field] != actual[field]]}


def compare(directory):
    common = {"edited", "reloaded", "camera-mode", "motion-merged", "ui-edited"}
    legacy = {"upgraded", "upgraded-ground", "upgraded-attached", "upgraded-extended"}
    scenes = {"global": {"pasted", "deleted"},
              "mixed": common | {"cycle-1", "cycle-2"},
              "pmd": common | legacy | {"high-slot", "high-selected"}}
    for scene, names in scenes.items():
        root = directory / scene
        for name in sorted(names):
            project = name + ".pmm"
            diff = difference(root / "original" / project, root / "port" / project)
            if diff:
                raise ValueError(f"{scene}/{project} differs from MMD: {diff}")
            print(f"{scene}/{project} matches MMD")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="mds-project-") as output:
        subprocess.run([*sys.argv[1:], output], check=True)
        compare(Path(output))
