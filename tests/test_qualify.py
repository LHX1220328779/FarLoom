import tempfile
import unittest
from pathlib import Path

from farloom import qualify


class VideoAcceptanceTests(unittest.TestCase):
    def run_case(self, rows, header=qualify.FIELDS, profile="fast", *, target_fps=None):
        with tempfile.TemporaryDirectory() as root:
            path = Path(root) / "observations.csv"
            path.write_text(",".join(header) + "\n" + "\n".join(",".join(map(str, r)) for r in rows))
            return qualify.evaluate(path, "android", profile, target_fps=target_fps)

    def observations(self):
        return [(i * 10, 116, .5, "direct") for i in range(31)]

    def test_thresholds(self):
        rows = self.observations()
        self.assertTrue(self.run_case(rows)["pass"])
        self.assertFalse(self.run_case(rows[:-1])["pass"])
        rows[3] = (30, 116, 1, "relay")
        self.assertFalse(self.run_case(rows)["checks"]["all_samples_direct"])

    def test_explicit_frame_rate(self):
        rows = [(second, 28.5, loss, route) for second, _, loss, route in self.observations()]
        report = self.run_case(rows, profile=None, target_fps=30)
        self.assertIsNone(report["profile"])
        self.assertEqual(report["requested_fps"], 30)
        self.assertTrue(report["pass"])
        self.assertFalse(self.run_case(rows, profile=None, target_fps=60)["pass"])
        for limit in (1, 480):
            self.assertEqual(self.run_case(rows, profile=None, target_fps=limit)["requested_fps"], limit)

    def test_invalid_frame_rate_request(self):
        for profile, target in [(None, None), ("fast", 30), (None, 0), (None, 481), (None, 30.0), (None, True)]:
            with self.subTest(profile=profile, target=target), self.assertRaises(ValueError):
                self.run_case(self.observations(), profile=profile, target_fps=target)

    def test_drops_cadence_and_low_frames(self):
        rows = self.observations()
        rows[1:3] = [(19, 25, 2, "unknown"), (20, 25, 2, "unknown")]
        report = self.run_case(rows)
        self.assertEqual(report["render_fps_p05"], 25)
        self.assertEqual(report["network_drop_pct_p95"], 2)
        self.assertFalse(report["checks"]["comparable_sampling"])

    def test_invalid_observations(self):
        for rows in ([], [(1, 1, 0, "direct")], [(1, 40, 0, "direct")] * 2,
                     [(0, 'nan', 0, 'direct')], [(0, 60, 100.1, 'direct')], [(1, 400, 0, 'lan')]):
            with self.assertRaises(ValueError):
                self.run_case(rows)
        with self.assertRaises(ValueError):
            self.run_case(self.observations(), header=["latency"])
