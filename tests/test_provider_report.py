"""Offline checks of the public playback harness's sanitized diagnostics."""
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
from provider_report import drop_window, media_failure
from playback_controls import summary


def events(*names):
    return [{"event": name} for name in names]


def counter(ms, presented, decoder=0):
    return {"properties_ms": ms, "elapsed_ms": ms + 1000, "frame-drop-count": presented,
            "decoder-frame-drop-count": decoder}


class Report(unittest.TestCase):
    def test_decline_and_limit(self):
        for code in (403, 429):
            attempt = events("open-split", f"http-{code}", "open-error")
            self.assertEqual(media_failure(attempt), f"Media open failed (HTTP {code})")

    def test_status_delivered_just_after_failure(self):
        attempt = events("open", "open-error", "http-403")
        self.assertEqual(media_failure(attempt), "Media open failed (HTTP 403)")
        self.assertIsNone(media_failure(attempt + events("open")))

    def test_video_progress_independent_of_audio(self):
        rows = [{**counter(t * 1000, 2), "position": t, "frames": t * 25,
                 "height": 720, "estimated-vf-fps": 25, "cpu": 20} for t in range(1, 19)]
        self.assertEqual(summary(rows, 25)["avsync_samples"], 0)
        synced = [{**r, "avsync": -.003} for r in rows]
        self.assertEqual(summary(synced, 25)["p95_abs_avsync_ms"], 3)
        for invalid in (synced[:3] + rows[3:],
                        [{**r, "frames": r["position"] * 16} for r in rows],
                        [{**r, "frames": min(r["frames"], 425)} for r in rows]):
            with self.assertRaises(AssertionError):
                summary(invalid, 25)

    def test_full_hd_requires_actual_source_height_throughout(self):
        rows = [{**counter(t * 1000, 0), "position": t, "frames": t * 60,
                 "height": 1080, "estimated-vf-fps": 60, "cpu": 30} for t in range(1, 20)]
        report = summary(rows, 60, height=1080)
        self.assertEqual(report["source_height"], 1080)
        self.assertEqual(report["rendered_fps"], 60)
        with self.assertRaises(AssertionError):
            summary(rows, 60)
        rows[7]["height"] = 720
        with self.assertRaises(AssertionError):
            summary(rows, 60, height=1080)

    def test_no_diagnostics_from_previous_open(self):
        attempts = events("open", "http-5xx", "open-error", "open-split")
        self.assertIsNone(media_failure(attempts))
        self.assertIsNone(media_failure(attempts + events("loaded")))
        self.assertEqual(media_failure(attempts + events("open-error")), "Media open failed")

    def test_status_only_after_failure(self):
        self.assertIsNone(media_failure([]))
        self.assertIsNone(media_failure(events("open", "http-4xx", "loaded")))
        self.assertIsNone(media_failure(events("open", "http-403")))
        events_with_input = events("open", "http-403?private", "open-error")
        self.assertEqual(media_failure(events_with_input), "Media open failed")

    def test_drops_and_actual_sample_clock(self):
        self.assertEqual(drop_window([counter(1076, 3), counter(2020, 3), counter(3010, 4, 1)]),
                         {"first_ms": 1076, "last_ms": 3010, "presentation_first": 3,
                          "presentation_later": 1, "decoder_first": 0, "decoder_later": 1})

    def test_no_inference_across_resets_or_missing_samples(self):
        for rows in ([], [counter(1000, 2)], [counter(1000, 2), {}],
                     [counter(1000, 5), counter(2000, 1), counter(3000, 8)],
                     [counter(1000, 0, 3), counter(2000, 1, 0)],
                     [counter(1500, 0), counter(1000, 2)]):
            self.assertIsNone(drop_window(rows))


if __name__ == "__main__":
    unittest.main()
