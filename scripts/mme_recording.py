"""Run repeated AVI recordings against a live MMD GUI process on Windows."""

from contextlib import closing, contextmanager
import json
from statistics import median
import subprocess
import time

from compare_gui_exports import check_raw_stream, first_difference, probe_video


def recording_plan(frames, repeats):
    for i in range(repeats):
        for action in ("full", "escape", "close", "continue"):
            count = min(300, frames) if action == "continue" else frames
            yield f"{action}_{i}", action, count


@contextmanager
def gpu_counters(pid):
    import win32pdh as pdh

    prefix = f"pid_{pid}_"
    query = pdh.OpenQuery()
    try:
        counters = {name: pdh.AddEnglishCounter(query, rf"\GPU Process Memory(*)\{counter}")
                    for name, counter in (("dedicated", "Dedicated Usage"), ("shared", "Shared Usage"),
                                          ("committed", "Total Committed"))}

        def read():
            sample = {}
            pdh.CollectQueryData(query)
            for name, counter in counters.items():
                values = pdh.GetFormattedCounterArray(counter, pdh.PDH_FMT_LARGE)
                matching = [v for k, v in values.items() if k.startswith(prefix)]
                sample[name] = sum(matching) if matching else None
            return sample

        yield read
    finally:
        pdh.CloseQuery(query)


@contextmanager
def process_counters(pid):
    import psutil
    import win32api
    import win32con as win
    import win32process

    process = psutil.Process(pid)
    with closing(win32api.OpenProcess(win.PROCESS_QUERY_INFORMATION, False, pid)) as handle, \
            gpu_counters(pid) as gpu:
        def read():
            mem = process.memory_info()
            return dict(private=mem.private, working_set=mem.rss, handles=process.num_handles(),
                        threads=process.num_threads(),
                        gdi=win32process.GetGuiResources(handle, win.GR_GDIOBJECTS),
                        user=win32process.GetGuiResources(handle, win.GR_USEROBJECTS), **gpu())

        yield read


def record(app, path, size, frames, action, counters):
    import win32con as win
    import win32gui as gui
    from mmd_gui import item, send
    from run_gui_parity import configure_video, recording_finished, ExportDialogError

    dialog, settings = configure_video(app, path, first=0, last=frames - 1, fps=30, size=size)
    samples = []
    events = {}
    answered = None
    frame_bytes = size[0] * size[1] * 4
    started = time.perf_counter()

    def poll():
        nonlocal answered
        elapsed = round((time.perf_counter() - started) * 1000)
        prompt = app.window("#32770")
        if prompt:
            if prompt == dialog or prompt == answered:
                return False
            error = ExportDialogError(prompt)
            if ("request_ms" not in events or "answer_ms" in events or error.title != "recording"
                    or "Do you want to stop recording?" not in error.detail):
                raise error
            events["answer_ms"] = elapsed
            answered = prompt
            button = win.IDNO if action == "continue" else win.IDYES
            gui.PostMessage(item(prompt, button), win.BM_CLICK, 0, 0)
            return False

        length = path.stat().st_size if path.exists() else 0
        window = app.window("RecWindow")
        if window:
            events.setdefault("window_ms", elapsed)
            if length >= frame_bytes:
                events.setdefault("payload_ms", elapsed)
            if action != "full" and length >= 4 * frame_bytes and "request_ms" not in events:
                if action == "close":
                    gui.PostMessage(window, win.WM_CLOSE, 0, 0)
                else:
                    gui.PostMessage(window, win.WM_KEYDOWN, win.VK_ESCAPE, 1)
                events["request_ms"] = elapsed
            if not samples or elapsed - samples[-1]["ms"] >= 250:
                samples.append(dict(ms=elapsed, bytes=length, **counters()))
        return length > 0 and recording_finished(app)

    gui.PostMessage(item(dialog, 1), win.BM_CLICK, 0, 0)
    app.wait("record or interrupt AVI", poll, timeout=1200)
    send(app.main, win.WM_NULL)
    events["restored_ms"] = round((time.perf_counter() - started) * 1000)
    print(path.name, path.stat().st_size, events, len(samples), flush=True)
    if action != "full" and "answer_ms" not in events:
        raise RuntimeError(f"missed recording confirmation during {path.name}")
    return dict(settings=settings, events=events, samples=samples, after=counters())


def record_session(app, folder, size, frames, repeats):
    from compare_gui_motion import state

    initial = state(app)
    runs = {}
    with process_counters(app.process.pid) as counters:
        trace = dict(initial=initial, before=counters(), runs=runs)
        for name, action, count in recording_plan(frames, repeats):
            print(folder.name, name, flush=True)
            run = runs[name] = record(app, folder / (name + ".avi"), size, count, action, counters)
            run["restored"] = state(app)
            delta = first_difference(initial, run["restored"])
            (folder / "session.json").write_text(json.dumps(trace, indent=2))
            if delta:
                raise RuntimeError(f"{name} did not restore editor state: {delta}")
    return trace


def frame_hashes(path, size, requested, interrupted):
    """Hash decoded BGRA frames with bounded memory, including partial captures."""
    probe = probe_video(path)
    count = len(probe["packets"])
    if interrupted and not 0 < count < requested:
        raise ValueError(f"{path}: expected a partial AVI, got {count} of {requested} frames")
    if not interrupted and count != requested:
        raise ValueError(f"{path}: unexpected length {count} of {requested} frames")
    check_raw_stream(probe, *size, count, 30)
    lines = subprocess.check_output([
        "ffmpeg", "-v", "error", "-xerror", "-i", str(path), "-map", "0:v:0",
        "-fps_mode", "passthrough", "-pix_fmt", "bgra", "-f", "framehash", "-hash", "sha256", "-"
    ], text=True).splitlines()
    hashes = [line.rsplit(",", 1)[-1].strip() for line in lines if line and not line.startswith("#")]
    if len(hashes) != count or any(len(h) != 64 for h in hashes):
        raise ValueError(f"{path}: missing decoded BGRA samples")
    return hashes


COUNTERS = ("private", "working_set", "dedicated", "shared", "committed", "handles", "threads", "gdi", "user")


def restored_resources(runs, frames, repeats):
    """Compare returns to the editor after the same operation in each round."""
    actions = {}
    for name, action, _ in recording_plan(frames, repeats):
        actions.setdefault(action, []).append(runs[name]["after"])
    report = {}
    for action, samples in actions.items():
        counters = report[action] = {}
        for key in COUNTERS:
            values = [s.get(key) for s in samples]
            if any(v is None for v in values):
                continue
            counters[key] = dict(values=values, change=values[-1] - values[0],
                                 minimum=min(values), peak=max(values))
    return report


def memory_summary(run, payload_size):
    # DirectShow buffers writes. Exclude samples before writing starts and
    # while the editor viewport is being restored after the last frame.
    samples = [s for s in run["samples"] if 0 < s["bytes"] < payload_size]
    result = {}
    for name in COUNTERS:
        values = [s[name] for s in samples if s.get(name) is not None]
        if values:
            window = max(1, len(values) // 10)
            result[name] = dict(samples=len(values), first=values[0], peak=max(values), last=values[-1],
                                initial_median=median(values[:window]), final_median=median(values[-window:]),
                                change=values[-1] - values[0], after=run["after"][name])
    return result


def evaluate_session(root, size, frames, repeats):
    results = {}
    restored = {}
    views = []
    checks = dict(views_equal=True, full_recordings_equal=True, interrupted_prefixes_equal=True,
                  gpu_samples_available=True)
    reference = None
    for side in ("original", "port"):
        trace = json.loads((root / side / "trace.json").read_text())
        session = trace["recordings"]
        restored[side] = restored_resources(session["runs"], frames, repeats)
        settings = {name: run["settings"] for name, run in session["runs"].items()}
        views.append(dict(assigned=trace["assigned"], initial=session["initial"], settings=settings))
        reports = results[side] = {}
        for name, action, requested in recording_plan(frames, repeats):
            run = session["runs"][name]
            interrupted = action in ("escape", "close")
            hashes = frame_hashes(root / side / (name + ".avi"), size, requested, interrupted)
            if reference is None:
                reference = hashes
            delta = next((n for n, h in enumerate(hashes) if h != reference[n]), None)
            if delta is not None:
                checks["interrupted_prefixes_equal" if interrupted else "full_recordings_equal"] = False
            resources = memory_summary(run, size[0] * size[1] * 4 * len(hashes))
            if action == "full":
                for key in ("dedicated", "shared", "committed"):
                    if key not in resources or resources[key]["samples"] < 2:
                        checks["gpu_samples_available"] = False
            reports[name] = dict(frames=len(hashes), first_difference=delta, memory=resources,
                                 events=run["events"], bgra_sha256=hashes)
    view = first_difference(*views)
    checks["views_equal"] = view is None
    return dict(checks=checks, view_difference=view, frames=frames, repeats=repeats,
                recordings=results, restored=restored)
