"""Raw RGBA fixtures exercise export analysis without a GPU or Pillow."""

from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
from compare_gui_exports import (Sample, check_raw_stream, compare, compare_frames,
                                 first_difference, peak_errors)


def sample(name, *pixels):
    return Sample(name, len(pixels), 1, bytes(c for p in pixels for c in p))


class ComparisonTests(unittest.TestCase):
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
