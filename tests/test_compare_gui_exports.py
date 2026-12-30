"""Exercise GUI scene inputs and RGBA comparisons without a GPU or Pillow."""

import io
import json
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest.mock import Mock, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
import audit_recording_resources as audit
import compare_recording_targets as targets
from compare_recording_targets import (clip_timeline, float_difference, recreated_inputs,
                                       repeated_inputs, sampled_content)
from compare_gui_exports import (Sample, check_raw_stream, compare, compare_frames, compare_layer,
                                 first_difference, peak_errors, recording_samples, timeline_samples)
from gui_model_scene import model_motion, model_name, pmx_textures, reload_project
from compare_gui_mme import (SIDES, STAGES, check_control, evaluate, evaluate_clips, export_series,
                             record_clips, runtime_directory)
from mme_recording import evaluate_session, frame_hashes, recording_plan, restored_resources


class AuditTests(unittest.TestCase):
    def samples(self):
        yield ",".join(("phase", "iteration", *audit.COUNTERS))
        for phase in (*audit.PHASES, "settled"):
            for index, value in zip((1, 5, 15) if phase == "settled" else range(3), (100, 160, 120)):
                yield ",".join([phase, str(index)] + [str(value)] * len(audit.COUNTERS))

    def test_entry_cost_excludes_repetitions(self):
        result = audit.summarize(io.StringIO("\n".join(self.samples())), 2)
        self.assertIsNone(result["editor"]["handles"]["entry_change"])
        self.assertEqual(result["graph"]["private"],
                         dict(first=100, last=120, peak=160, change=20, entry_change=-20))
        self.assertEqual(result["settled"]["heap_bytes"]["last"], 120)

    def test_isolated_operation_skips_unrelated_stages(self):
        rows = [s for s in self.samples() if s.startswith(("phase,", "graph,", "settled,"))]
        result = audit.summarize(io.StringIO("\n".join(rows)), 2, ("graph",))
        self.assertEqual(list(result), ["graph", "settled"])
        self.assertIsNone(result["graph"]["handles"]["entry_change"])

    def test_handle_pairs_are_separate_from_live_counts(self):
        lines = []
        for point in ("warm", "middle", "last", "settled"):
            lines.extend([f"{point}\t@replaced\t2\t0\t\t",
                          f"{point}\t@unmatched\t1\t0\t\t",
                          f"{point}\t#Event\t25\t0\t\t",
                          f"{point}\tNtCreateEvent\t3\t0\tKERNELBASE.dll+1 Quartz.dll+2\t"])
        lines.append("closed\tNtCreateEvent\t22\t0\tquartz.dll+3\tquartz.dll+4")
        result = audit.summarize_stacks(io.StringIO("\n".join(lines)), "handles")
        self.assertEqual(result["by_first_module"]["quartz.dll"]["settled"]["count"], 3)
        self.assertEqual(result["checkpoints"]["last"]["types"], {"Event": 25})
        self.assertEqual(result["closed_pairs"], {"NtCreateEvent": 22})
        with self.assertRaises(ValueError):
            audit.summarize_stacks(io.StringIO("\n".join(lines[:8])), "handles")

    def test_buffer_pass_inputs_survive_recreation_but_not_resampling(self):
        def frame(texture_id, sampler, result):
            state = dict(ps="shader", textures=[[512, 512, 114, 0]],
                         targets=[dict(desc=[512, 512, 113, 0], hash=result)])
            draw = {"quad": "quad", "viewport": [0, 0, 512, 512, 0, 1], "pass": state,
                    "inputs": [[0, texture_id, "depth", sampler]]}
            return dict(passes=[draw])

        variants = repeated_inputs([frame(1, 1, "a"), frame(2, 2, "b"), frame(3, 1, "c")])
        self.assertEqual(variants, [dict(first=(0, 0, ["a"]), other=(2, 0, ["c"]), shader="shader")])

    def test_filter_precision_counts_pixels_and_raw_components(self):
        left = struct.pack("<8H", 0x3c00, 0x8000, 0xbc00, 0x7e00, 0, 0, 0, 0)
        right = struct.pack("<8H", 0x3bff, 0, 0xbc02, 0x7e01, 0, 0, 0, 0)
        diff = float_difference(left, right, [2, 1, 113, 0])
        self.assertEqual(diff["first"], dict(x=0, y=0, channel="R", bits=["0x3c00", "0x3bff"]))
        self.assertEqual((diff["pixels"], diff["components"], diff["nonfinite"]), (1, 4, 1))
        self.assertEqual((diff["max_abs"], diff["max_ulp"]), (2 ** -9, 2))
        a, b = struct.pack("<2I", 0, 0x80000001), struct.pack("<2I", 0, 1)
        diff = float_difference(a, b, [1, 2, 114, 0])
        self.assertEqual((diff["first"]["y"], diff["max_ulp"]), (1, 2))
        with self.assertRaises(ValueError):
            float_difference(a, b[:-1], [1, 2, 114, 0])

    def test_mixed_rate_clips_have_independent_pre_rolls(self):
        timeline = clip_timeline([24, 30, 60])
        self.assertEqual(len(timeline), 30)
        self.assertEqual(timeline[6:9], [(0, 5), (1, -1), (1, 0)])
        self.assertEqual(timeline[14:17], [(1, 6), (2, -1), (2, 0)])
        self.assertEqual(timeline[-1], (2, 13))

    def test_mixed_rate_comparison_checks_earlier_movies(self):
        rates = [24, 30, 60]
        frames = [dict(live=1, passes=[]) for _ in clip_timeline(rates)]
        lifetime = dict(before_reset=1, lost=0, restored=1, shutdown=0, unload=0)

        def video(path, width, height, count, fps):
            changed = path.parent.name == "port" and path.name == "audit-1.avi"
            pixels = bytes([int(changed), 0, 0, 255])
            return {}, [Sample(str(path), width, height, pixels)] * count

        with patch.object(targets, "read_trace", return_value=([], frames, lifetime)), \
                patch.object(targets, "load_video", side_effect=video):
            report = targets.evaluate(Path("test"), (1, 1), 2, None, sequence=rates)
        self.assertTrue(report["checks"]["last_avi_equal"])
        self.assertFalse(report["checks"]["all_avis_equal"])
        self.assertEqual([len(clip) for clip in report["earlier_avis"]], [6, 7])
        self.assertEqual(report["earlier_avis"][1][0]["pixels"], 1)

    def test_writer_trace_aligns_recording_frames_and_keeps_shader_instances_local(self):
        with tempfile.TemporaryDirectory() as directory:
            folder = Path(directory)
            (folder / "trace.csv").write_text("frame,operation\n3,editor\n4,record\n8,record\n")
            (folder / "trace.writers.csv").write_text(
                "frame,passes,id,start,count,shader,instance,before,after\n"
                "4,0,5,0,6,skin,4,clear,scene\n4,0,6,,,tone,5,,\n8,0,8,,,tone,7,,\n")
            frames = [dict(passes=[{"pass": dict(ps="tone")}])] * 2
            draws, instances = targets.read_writers(folder, frames)
            self.assertEqual(instances, {"skin": [4], "tone": [5, 7]})
            self.assertEqual(draws[0][0]["after"], "scene")
            self.assertEqual(draws[1], [])
            with self.assertRaises(ValueError):
                targets.read_writers(folder, [dict(passes=[]), frames[1]])

    def test_recreated_inputs_keep_address_and_content_matches_separate(self):
        allocations = [dict(id=str(i), width="2", height="2", format="113", hash="last")
                       for i in range(1, 5)]
        target = dict(desc=[2, 2, 113, 0], hash="last")
        previous = {"created": 2, "passes": [{"id": 1, "pass": dict(targets=[target])}]}
        current = dict(passes=[dict(id=3, inputs=[]),
                               dict(id=2, inputs=[[0, 3, "last"], [3, 4, "last"]]),
                               dict(id=3, inputs=[[3, 4, "last"]])])
        with tempfile.TemporaryDirectory() as directory:
            folder = Path(directory)
            path = folder / "trace.objects.csv"
            path.write_text("id,previous_texture,previous_surface\n1,0,0\n2,0,0\n3,1,0\n4,2,0\n")
            inputs = recreated_inputs(folder, allocations, [previous, current], [(0, 5), (1, -1)])
            self.assertEqual(inputs, [dict(clip=1, draw=1, slot=3, id=4, hash="last",
                                           previous_texture=2, previous_surface=0,
                                           matching_outputs=[dict(draw=0, id=1)])])
            path.write_text("id,previous_texture,previous_surface\n")
            with self.assertRaises(ValueError):
                recreated_inputs(folder, allocations, [previous, current], [(0, 5), (1, -1)])

    def test_history_matches_last_write_of_same_texture(self):
        frames = [dict(transitions=[dict(id="1", hash="a"), dict(id="1", hash="b")]),
                  dict(passes=[{"id": 1, "pass": dict(targets=[dict(hash="c")])}])]
        trace = [dict(hash="zero"), dict(hash="b")], frames
        self.assertEqual(sampled_content(trace, 1, 0, 1, "a"), "unknown")
        self.assertEqual(sampled_content(trace, 1, 0, 1, "b"), "previous_frame")
        self.assertEqual(sampled_content(trace, 1, 0, 2, "b"), "allocation")
        self.assertEqual(sampled_content(trace, 1, 1, 1, "c"), "pass 0")

    def test_reject_missing_or_extra_measurements(self):
        rows = list(self.samples())
        for invalid in (rows[:2] + rows[3:], rows[:-1], rows + rows[-1:]):
            with self.assertRaises(ValueError):
                audit.summarize(io.StringIO("\n".join(invalid)), 2)


class EffectControlTests(unittest.TestCase):
    original = (b"[Info]\nVersion=3\n[Object]\nPmd1=actor.pmx\n"
                b"[Effect]\nDefault=none\nPmd1=skin.fx\nPmd1[3]=hair.fx\n"
                b"[Effect@depth]\nOwner=Pmd1\nAcs2.show=false\n")

    def test_disable_only_the_selected_assignment(self):
        control = self.original.replace(b"hair.fx", b"none")
        self.assertEqual(check_control(self.original, control), ["Pmd1[3]"])
        for invalid in (self.original, control.replace(b"false", b"true"),
                        control.replace(b"actor.pmx", b"other.pmx"),
                        control.replace(b"skin.fx", b"other.fx"),
                        control.replace(b"Owner=Pmd1", b"Owner=Acs2")):
            with self.subTest(invalid=invalid), self.assertRaises(ValueError):
                check_control(self.original, invalid)

    def test_unlisted_object_cannot_be_the_control(self):
        source = self.original.replace(b"Pmd1[3]", b"Pmd2[3]")
        with self.assertRaises(ValueError):
            check_control(source, source.replace(b"hair.fx", b"none"))

    @patch("compare_gui_mme.time.sleep")
    @patch("compare_gui_mme.tempfile.TemporaryDirectory")
    def test_runtime_retries_busy_dll_and_reports_persistent_locks(self, directory, sleep):
        temp = directory.return_value
        temp.name = "runtime"
        temp.cleanup.side_effect = [PermissionError(), None]
        with runtime_directory(Path(".")) as path:
            self.assertEqual(path, Path("runtime"))
        self.assertEqual(temp.cleanup.call_count, 2)
        sleep.assert_called_once()
        temp.cleanup.side_effect = PermissionError()
        with self.assertRaises(PermissionError), runtime_directory(Path(".")):
            pass

    @patch("builtins.print")
    def test_recording_stops_at_unexpected_success_or_view_change(self, _print):
        motion, gui = Mock(), Mock()
        args = (Mock(), Path("original"), 2, (512, 512), 0, 6)
        with patch.dict(sys.modules, compare_gui_motion=motion, run_gui_parity=gui):
            with self.assertRaisesRegex(RuntimeError, "record_24_0 despite expected X3004"):
                record_clips(*args, expect_error="X3004")
            gui.export_video.assert_called_once()
            gui.export_video.reset_mock()
            motion.state.side_effect = [{"frame": 3}, {"frame": 3}, {"frame": 6}]
            with self.assertRaisesRegex(RuntimeError, "record_24_1 restore"):
                record_clips(*args)
            self.assertEqual(gui.export_video.call_count, 2)

    @patch("builtins.print")
    def test_capture_only_the_requested_rates_in_order(self, _print):
        motion, gui = Mock(), Mock()
        motion.state.return_value = {"frame": 3}
        with patch.dict(sys.modules, compare_gui_motion=motion, run_gui_parity=gui):
            record_clips(Mock(), Path("original"), 2, (512, 512), 0, 6, (60, 24))
        self.assertEqual([c.kwargs["fps"] for c in gui.export_video.call_args_list], [60, 60, 24, 24])

    @patch("compare_gui_mme.load_video")
    def test_consecutive_clips_preserve_subframes_and_alpha(self, load_clip):
        def video(path, width, height, count, fps):
            self.assertEqual((width, height, count), (1, 1, {24: 2, 30: 2, 60: 4}[fps]))
            changed = path.parent.name == "port" and path.stem == "record_60_1"
            samples = [sample(f"{path}#{i}", (0, 0, 0, int(changed and i == 1)))
                       for i in range(count)]
            return {"fps": fps}, samples

        load_clip.side_effect = video
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            for side in SIDES:
                (root / side).mkdir()
                (root / side / "trace.json").write_text("{}")
            result = evaluate_clips(root, 2, (1, 1), 3, 4)
            self.assertEqual(load_clip.call_count, 12)
            load_clip.reset_mock()
            focused = evaluate_clips(root, 2, (1, 1), 3, 4, (60,))
            self.assertEqual(focused["rates"], {60: result["rates"][60]})
        self.assertEqual(load_clip.call_count, 4)
        self.assertTrue(result["rates"][30]["exact_equal"])
        self.assertEqual(result["rates"][24]["frames"][1]["timeline_frame"], "17/4")
        rate = result["rates"][60]
        self.assertEqual(rate["first_different_frame"], 1)
        self.assertIsNone(rate["first_stable_difference_frame"])
        self.assertEqual(rate["constant_tail_from"], dict(original=[0, 0], port=[0, 2]))
        frame = rate["frames"][1]
        self.assertEqual(frame["timeline_frame"], "7/2")
        self.assertEqual(frame["timeline_seconds"], "7/60")
        self.assertEqual(rate["same_index_mismatches"], [dict(sample=1, repeat=1)])
        self.assertEqual(frame["sequence"]["same_index_max_rgba"], [0, 0, 0, 1])
        self.assertTrue(result["checks"]["streams_equal"])
        self.assertFalse(result["checks"]["same_index_exports_equal"])
        self.assertFalse(result["checks"]["all_exports_equal"])

    @patch("compare_gui_mme.load")
    def test_consecutive_exports_preserve_order_and_alpha(self, load_image):
        def image(path, *, require_alpha):
            self.assertTrue(require_alpha)
            alpha = {"original": [0, 1, 1], "port": [0, 0, 1]}[path.parent.name]
            return sample(path.name, (0, 0, 0, alpha[int(path.stem.split("_")[-1])]))

        load_image.side_effect = image
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            for side in SIDES:
                (root / side).mkdir()
                (root / side / "trace.json").write_text('{"assigned":{"frame":0}}')
            result = evaluate(root, 3, stages=("assigned",))
        sequence = result["sequences"]["assigned"]
        self.assertEqual(sequence["first_difference"], dict(original=1, port=2, cross=1))
        self.assertEqual(sequence["steps"][1]["matching_port_indices"], [2])
        self.assertEqual(sequence["steps"][1]["cross"]["alpha_pixels"], 1)
        self.assertEqual(sequence["steps"][2]["original"]["pixels"], 0)
        self.assertEqual(sequence["same_index_max_pixels"], 1)
        self.assertEqual(sequence["same_index_max_rgba"], [0, 0, 0, 1])
        self.assertTrue(result["checks"]["first_exports_equal"])
        self.assertFalse(result["checks"]["same_index_exports_equal"])
        self.assertFalse(result["checks"]["all_exports_equal"])

    @patch("compare_gui_mme.load")
    def test_matching_export_sequences_can_change_between_frames(self, load_image):
        load_image.side_effect = lambda path, **_: sample(path.name, (int(path.stem[-1]), 0, 0, 255))
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            for side in SIDES:
                (root / side).mkdir()
                (root / side / "trace.json").write_text('{"assigned":{"frame":0}}')
            result = evaluate(root, 3, stages=("assigned",))
        self.assertEqual(result["sequences"]["assigned"]["first_difference"],
                         dict(original=1, port=1, cross=None))
        self.assertTrue(result["checks"]["same_index_exports_equal"])
        self.assertFalse(result["checks"]["all_exports_equal"])

    def test_queued_exports_check_each_view_only_after_posting_the_next_command(self):
        app = Mock()
        app.wait.side_effect = lambda label, ready: ready()
        app.window.side_effect = lambda name: 123 if name == "#32770" else None
        app.submit_path.side_effect = lambda dialog, path: path.write_bytes(b"png")
        files = Mock()
        event = Mock(WAIT_OBJECT_0=0)
        event.WaitForSingleObject.return_value = 0
        modules = dict(win32event=event, win32file=files, win32gui=Mock(),
                       win32con=Mock(FILE_NOTIFY_CHANGE_SIZE=8, FILE_NOTIFY_CHANGE_LAST_WRITE=16),
                       run_gui_parity=Mock())
        with tempfile.TemporaryDirectory() as tmp, patch.dict(sys.modules, modules):
            paths = [Path(tmp) / f"image{i}.png" for i in range(3)]
            steps = [(i, app.command.call_count, app.submit_path.call_count)
                     for i in export_series(app, paths, True)]
        self.assertEqual(steps, [(0, 2, 1), (1, 3, 2), (2, 3, 3)])
        files.FindCloseChangeNotification.assert_called_once_with(
            files.FindFirstChangeNotification.return_value)

    @patch("compare_gui_mme.project_difference", return_value=None)
    @patch("compare_gui_mme.load")
    def test_mapping_and_image_checks_are_independent(self, load_image, _project):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "assigned.emm").write_bytes(self.original)
            (root / "unassigned.emm").write_bytes(self.original.replace(b"skin.fx", b"none"))
            for side in SIDES:
                (root / side).mkdir()
                (root / side / "saved.emm").write_bytes(self.original)
                (root / side / "trace.json").write_text(json.dumps(dict.fromkeys(STAGES, {"frame": 0})))

            def image(path, *, require_alpha):
                brightness = 50 if path.stem.startswith("unassigned") else 80
                return sample(path.name, (brightness, 0, 0, 255))

            load_image.side_effect = image
            result = evaluate(root, 2)
            self.assertTrue(all(result["checks"].values()))
            self.assertEqual(result["sequences"]["cross"]["first_difference"],
                             dict(original=None, port=None, cross=None))
            (root / "port/saved.emm").write_bytes(self.original.replace(b"Acs2.show=false\n", b""))
            checks = evaluate(root, 2)["checks"]
            self.assertTrue(checks["all_exports_equal"])
            self.assertFalse(checks["saved_mapping_equal"])
            (root / "port/saved.emm").write_bytes(self.original)
            load_image.side_effect = None
            load_image.return_value = sample("same", (80, 0, 0, 255))
            self.assertFalse(evaluate(root, 2)["checks"]["effect_visible"])


def sample(name, *pixels):
    return Sample(name, len(pixels), 1, bytes(c for p in pixels for c in p))


class ModelSceneTests(unittest.TestCase):
    def test_motion_layout_and_blink(self):
        name = "テスト".encode("cp932")
        pmd = b"Pmd" + struct.pack("<f20s", 1, name)
        motion = model_motion(model_name(pmd), -4.7, 3, 6)
        target, count = struct.unpack_from("<20sI", motion, 30)
        self.assertEqual(target.rstrip(b"\0"), name)
        self.assertEqual(count, 12)
        self.assertAlmostEqual(struct.unpack_from("<f", motion, 54 + 19)[0], -4.7, places=5)
        offset = 54 + count * 111
        self.assertEqual(struct.unpack_from("<I", motion, offset)[0], 3)
        self.assertEqual([struct.unpack_from("<If", motion, offset + 4 + i * 23 + 15)
                          for i in range(3)], [(0, 0), (3, 1), (6, 0)])
        self.assertEqual(motion[offset + 4 + 3 * 23:], bytes(16))

    def test_reload_isolated_from_source_and_shared_project(self):
        # UTF-16 PMX with one extra UV, two-byte bone indices and all weight layouts.
        header = b"PMX " + struct.pack("<f9B", 2, 8, 0, 1, 4, 1, 1, 2, 1, 1)
        vertices = b"".join(bytes(48) + bytes([i]) + bytes(size + 4)
                            for i, size in enumerate((2, 8, 24, 44, 24)))
        name = "hair.png".encode("utf-16-le")
        data = (header + bytes(16) + struct.pack("<I", 5) + vertices +
                struct.pack("<6I", 3, 0, 1, 2, 1, len(name)) + name)
        self.assertEqual(list(pmx_textures(data)), [Path("hair.png")])
        with self.assertRaises(ValueError):
            list(pmx_textures(data[:-1]))
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            source = root / "source.pmx"
            source.write_bytes(data)
            texture = root / "hair.png"
            texture.write_bytes(b"original")
            project = root / "shared.pmm"
            original = str(source).encode("cp932").ljust(256, b"\0") + b"tail"
            project.write_bytes(original)
            private, local = reload_project(project, [(source, None)], Path("hair.png"),
                                            root / "private")
            local.rename(local.with_suffix(".missing"))
            self.assertEqual(texture.read_bytes(), b"original")
            self.assertEqual(project.read_bytes(), original)
            self.assertEqual(private.read_bytes()[256:], b"tail")
            self.assertNotEqual(private.read_bytes()[:256], original[:256])


class LayerTests(unittest.TestCase):
    def test_shift_and_alpha(self):
        a, b = bytes(4), bytes((0, 0, 0, 1))
        before = sample("blank", a, a)
        left, right = sample("left", b, a), sample("right", a, b)
        result = compare_layer(before, left, before, right)
        self.assertEqual(result["original_pixels"], result["port_pixels"])
        self.assertEqual(result["mask_mismatch"], 2)
        self.assertEqual(result["boundary_mismatch"], 2)
        self.assertEqual(result["first_mask_mismatch"], (0, 0))
        self.assertEqual(result["first_boundary_mismatch"], (0, 0))
        self.assertEqual(result["first_difference"]["original"], (0, 0, 0, 1))

    def test_signed_change_on_same_contour(self):
        a, b = sample("a", bytes(4)), sample("b", bytes((2, 0, 0, 0)))
        result = compare_layer(a, b, b, a)
        self.assertEqual(result["boundary_mismatch"], 0)
        self.assertEqual(result["delta_mismatch"], 1)

    def test_contour_stops_at_row_ends(self):
        a, b = Sample("a", 3, 3, bytes(36)), Sample("b", 3, 3, bytes([1]) * 36)
        result = compare_layer(a, b, a, b)
        self.assertEqual(result["original_boundary"], 8)
        self.assertEqual(result["delta_mismatch"], 0)
        with self.assertRaises(ValueError):
            compare_layer(a, b, a, Sample("bad", 1, 9, b.rgba))


class RecordingTests(unittest.TestCase):
    def test_restore_samples_are_compared_by_action_even_for_short_interrupts(self):
        runs = {}
        for index, (name, action, _) in enumerate(recording_plan(300, 3)):
            runs[name] = dict(samples=[], after=dict(handles=100 + index, gdi=7, user=11, shared=0))
        runs["close_1"]["after"]["shared"] = None
        runs["escape_1"]["after"]["handles"] = 130
        result = restored_resources(runs, 300, 3)
        self.assertEqual(result["escape"]["handles"],
                         dict(values=[101, 130, 109], change=8, minimum=101, peak=130))
        self.assertEqual(result["continue"]["gdi"]["change"], 0)
        self.assertEqual(result["full"]["shared"]["values"], [0, 0, 0])
        self.assertNotIn("shared", result["close"])

    @patch("mme_recording.subprocess.check_output")
    @patch("mme_recording.probe_video")
    def test_interrupted_recording_requires_a_valid_partial_stream(self, probe, ffmpeg):
        stream = dict(width=320, height=180, codec_name="rawvideo", pix_fmt="bgra",
                      nb_frames="2", time_base="333333/10000000")
        packets = [dict(pts=i, duration=1) for i in range(2)]
        probe.return_value = dict(streams=[stream], packets=packets)
        ffmpeg.return_value = "#format: frame checksums\n0, " + "a" * 64 + "\n1, " + "b" * 64
        path = Path("close.avi")
        self.assertEqual(frame_hashes(path, (320, 180), 120, True), ["a" * 64, "b" * 64])
        for count, interrupted in [(2, True), (120, False)]:
            with self.assertRaises(ValueError):
                frame_hashes(path, (320, 180), count, interrupted)
        packets[1]["pts"] = 2
        with self.assertRaises(ValueError):
            frame_hashes(path, (320, 180), 120, True)

    @patch("mme_recording.frame_hashes")
    def test_short_clips_match_the_full_reference_prefix(self, hashes):
        def decode(path, size, requested, interrupted):
            frames = list(range(3 if interrupted else requested))
            if path.parent.name == "port" and path.stem == "close_1":
                frames[2] = 5
            return frames

        hashes.side_effect = decode
        values = dict(private=40, working_set=80, dedicated=25, shared=0, committed=25,
                      threads=5, handles=60)
        samples = [dict(values, bytes=0, private=75), dict(values, bytes=8),
                   dict(values, bytes=12, private=45), dict(values, bytes=16, private=41)]
        runs = {name: dict(samples=samples, events={}, settings={}, after=values)
                for name, _, _ in recording_plan(3600, 2)}
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            for side in SIDES:
                (root / side).mkdir()
                trace = dict(assigned={}, recordings=dict(initial={}, runs=runs))
                (root / side / "trace.json").write_text(json.dumps(trace))
            report = evaluate_session(root, (320, 180), 3600, 2)
        self.assertTrue(report["checks"]["full_recordings_equal"])
        self.assertFalse(report["checks"]["interrupted_prefixes_equal"])
        self.assertTrue(report["checks"]["gpu_samples_available"])
        port = report["recordings"]["port"]
        self.assertEqual(port["close_1"]["first_difference"], 2)
        self.assertEqual(port["continue_0"]["frames"], 300)
        self.assertEqual(port["full_0"]["memory"]["private"],
                         dict(samples=3, first=40, peak=45, last=41, initial_median=40, final_median=41,
                              change=1, after=40))


class ComparisonTests(unittest.TestCase):
    def test_recording_end_and_subframe_positions(self):
        self.assertEqual(recording_samples(0, 6, 30), 7)
        self.assertEqual(recording_samples(0, 6, 60), 14)
        self.assertEqual(recording_samples(1, 6, 24), 5)
        self.assertEqual(timeline_samples(1, 6, 24), {1: 0, 6: 4})
        self.assertEqual(timeline_samples(3, 4, 60), {3: 0, 4: 2})
        for args in ((2, 1, 30), (-1, 1, 30), (0, 1, 0), (0, 1, 29.97)):
            with self.assertRaises(ValueError):
                recording_samples(*args)

    def test_disjoint_repeats_can_differ_without_being_stable(self):
        a, b, c = (sample(str(i), (i, 0, 0, 0)) for i in range(3))
        result = compare_frames([[a, a], [b, b]], [[b, c], [c, c]])
        self.assertEqual(result["first_different_frame"], 0)
        self.assertEqual(result["first_disjoint_frame"], 1)
        self.assertIsNone(result["first_stable_difference_frame"])

    def test_first_difference_follows_gui_operations(self):
        original = {"load": {"frame": 3}, "avi": {"item_data": [0, 0, 0]}, "after": 3}
        port = {"load": {"frame": 3}, "avi": {"item_data": [0, 1, -1]}, "after": 0}
        self.assertIsNone(first_difference(original, original))
        self.assertEqual(first_difference(original, port),
                         dict(field="avi.item_data[1]", original=0, port=1))

    def test_equal(self):
        a = sample("a", (1, 2, 3, 4))
        result = compare([a, a], [a, a])
        self.assertTrue(result["exact_equal"])
        self.assertEqual(result["disjoint_observed_rgba_pixels"], 0)

    def test_one_pixel_alpha_difference_is_retained(self):
        a = sample("a", (0, 0, 0, 255), (10, 10, 10, 255))
        b = sample("b", (0, 0, 0, 255), (10, 10, 10, 254))
        result = compare([a, a], [b, b])
        self.assertFalse(result["exact_equal"])
        self.assertEqual(result["stable_mismatch_pixels"], 1)
        self.assertEqual(result["cross_pairs"][0]["alpha_pixels"], 1)
        self.assertEqual(result["cross_pairs"][0]["rgb_pixels"], 0)
        self.assertEqual(result["cross_pairs"][0]["max_rgba"], [0, 0, 0, 1])
        self.assertEqual(result["cross_pairs"][0]["bounds"], [1, 0, 1, 0])
        self.assertEqual(result["first_stable_difference"],
                         dict(x=1, y=0, original=[10, 10, 10, 255], port=[10, 10, 10, 254]))

    def test_first_stable_difference_after_variable_frames(self):
        a = sample("a", (40, 3, 2, 1))
        b = sample("b", (41, 3, 2, 1))
        result = compare_frames([[a, a], [b, a]], [[a, b], [b, b]])
        self.assertEqual(result["first_different_frame"], 0)
        self.assertEqual(result["first_stable_difference_frame"], 1)
        self.assertIsNone(result["frames"][0]["first_stable_difference"])
        self.assertEqual(result["frames"][1]["cross_pairs"][0]["first_difference"],
                         dict(x=0, y=0, left=[40, 3, 2, 1], right=[41, 3, 2, 1]))

    def test_frames_are_compared_by_time_including_transparent_rgb(self):
        a = sample("a", (1, 2, 3, 0))
        b = sample("b", (4, 5, 6, 0))
        original = [[a, b, a], [a, b, a]]
        result = compare_frames(original, [[a, a, b], [a, a, b]])
        self.assertFalse(result["exact_equal"])
        self.assertEqual(result["first_different_frame"], 1)
        frame = result["frames"][1]
        self.assertEqual(frame["original_repeats"][0]["pixels"], 0)
        self.assertEqual(frame["cross_pairs"][0]["rgb_pixels"], 1)
        self.assertEqual(frame["cross_pairs"][0]["alpha_pixels"], 0)
        with self.assertRaises(ValueError):
            compare_frames(original, [[a, b], [a, b]])

    def test_video_repeat_noise_is_reported_per_frame(self):
        a = sample("a", (0, 0, 0, 255))
        b = sample("b", (0, 0, 0, 254))
        result = compare_frames([[a, b], [a, a]], [[a, b], [a, b]])
        self.assertEqual(result["first_different_frame"], 1)
        frame = result["frames"][1]
        self.assertEqual(frame["original_repeats"][0]["alpha_pixels"], 1)
        self.assertIsNone(result["first_stable_difference_frame"])
        self.assertEqual(frame["port_repeats"][0]["pixels"], 0)
        self.assertEqual(frame["stable_mismatch_pixels"], 0)
        peaks = peak_errors(result["frames"])
        self.assertEqual(peaks["original_repeats"]["max_rgba"], [0, 0, 0, 1])
        self.assertEqual(peaks["port_repeats"]["pixels"], 0)
        self.assertEqual(peaks["cross_pairs"]["alpha_pixels"], 1)

    def test_raw_video_requires_real_alpha_and_contiguous_timing(self):
        stream = dict(width=320, height=180, codec_name="rawvideo", pix_fmt="bgra",
                      nb_frames="2", time_base="333333/10000000")
        packets = [dict(pts=i, duration=1) for i in range(2)]

        def check(**changes):
            check_raw_stream(dict(streams=[dict(stream, **changes)], packets=packets),
                             320, 180, 2, 30)

        check()
        for changes in [dict(pix_fmt="bgr24"), dict(nb_frames="1"), dict(time_base="1/60")]:
            with self.subTest(changes=changes), self.assertRaises(ValueError):
                check(**changes)
        packets[1]["pts"] = 0
        with self.assertRaises(ValueError):
            check()

    def test_overlapping_samples_do_not_count_as_exact(self):
        a = sample("a", (1, 2, 3, 4))
        b = sample("b", (2, 2, 3, 4))
        result = compare([a, b], [b, a])
        self.assertFalse(result["exact_equal"])
        self.assertEqual(result["stable_mismatch_pixels"], 0)
        self.assertEqual(result["changing_pixels"], dict(original=1, port=1))
        self.assertEqual(result["disjoint_observed_rgba_pixels"], 0)

    def test_temporal_mask_cannot_hide_systematic_difference(self):
        a = [sample(str(v), (v, 0, 0, 255)) for v in (1, 2)]
        b = [sample(str(v), (v, 0, 0, 255)) for v in (4, 5)]
        result = compare(a, b)
        self.assertEqual(result["stable_mismatch_pixels"], 0)
        self.assertEqual(result["disjoint_observed_rgba_pixels"], 1)
        self.assertEqual(result["disjoint_examples"][0]["channel_range_gap"], [2, 0, 0, 0])

    def test_overlapping_channel_ranges_can_have_disjoint_colors(self):
        a = [sample("a", p) for p in ((0, 0, 0, 255), (1, 1, 0, 255))]
        b = [sample("b", p) for p in ((0, 1, 0, 255), (1, 0, 0, 255))]
        result = compare(a, b)
        self.assertEqual(result["disjoint_channel_range_pixels"], 0)
        self.assertEqual(result["disjoint_observed_rgba_pixels"], 1)

    def test_incomplete_or_unpaired_inputs_are_rejected(self):
        a = sample("a", (0, 0, 0, 255))
        for original, port in (([a], [a, a]), ([a, a], []),
                               ([a, a], [a, Sample("bad", 2, 1, a.rgba)]),
                               ([a, a], [a, Sample("short", 1, 1, b"")])):
            with self.subTest(original=original, port=port), self.assertRaises(ValueError):
                compare(original, port)


if __name__ == "__main__":
    unittest.main()
