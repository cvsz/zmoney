import json
import os
import tempfile
import unittest
from contextlib import redirect_stderr
from io import StringIO
from pathlib import Path
from unittest.mock import patch

from scripts import process_url_queue


class ProcessUrlQueueTests(unittest.TestCase):
    def _fixture(self, root: Path) -> tuple[Path, Path]:
        assets = root / "assets" / "job-a"
        assets.mkdir(parents=True)
        (assets / "scene_01.jpg").write_bytes(b"image")
        (assets / "beat_01.jpg").write_bytes(b"image")
        storyboard = root / "approved-storyboard.json"
        storyboard.write_text(json.dumps({
            "compliance_audit": {"disclosure_verified": True, "prohibited_claims_checked": True},
            "review_required": False,
            "youtube_longform": {"scenes": [{"scene_id": 1}]},
            "tiktok_shop_short": {"beats": [{"beat_id": 1}]},
        }), encoding="utf-8")
        queue = root / "queue.jsonl"
        queue.write_text(json.dumps({
            "job_id": "job-a", "storyboard": "approved-storyboard.json", "assets_dir": "assets/job-a",
        }) + "\n", encoding="utf-8")
        scripts = root / "scripts"
        scripts.mkdir()
        (scripts / "run_pipeline.py").write_text(
            "from pathlib import Path\nimport sys\n"
            "out = Path(sys.argv[sys.argv.index('--out-dir') + 1])\n"
            "out.mkdir(parents=True, exist_ok=True)\n"
            "(out / 'qa_report.json').write_text('{\\\"passed\\\": true}')\n",
            encoding="utf-8",
        )
        return queue, assets

    def test_preview_never_starts_pipeline(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            queue, _ = self._fixture(root)
            with patch.object(process_url_queue, "ROOT", root), \
                 patch("sys.argv", ["process_url_queue.py", "--queue-file", str(queue)]):
                self.assertEqual(process_url_queue.main(), 0)
            self.assertFalse((root / "dist").exists())

    def test_apply_uses_isolated_output_and_skips_completed_job(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            queue, _ = self._fixture(root)
            with patch.object(process_url_queue, "ROOT", root), \
                 patch("sys.argv", ["process_url_queue.py", "--queue-file", str(queue), "--apply"]):
                self.assertEqual(process_url_queue.main(), 0)
                self.assertEqual(process_url_queue.main(), 0)
            status = json.loads((root / ".tmp/queue-status/job-a.json").read_text())
            self.assertEqual(status["status"], "passed")
            self.assertEqual((root / "dist/queue/job-a/qa_report.json").is_file(), True)

    def test_native_queue_cli_is_required(self):
        executable = "queue_jobs_cli.exe" if os.name == "nt" else "queue_jobs_cli"
        if not (Path(__file__).resolve().parents[1] / "build" / executable).is_file():
            self.skipTest("native queue validator has not been built")
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            queue, _ = self._fixture(root)
            with patch.object(process_url_queue, "ROOT", root), \
                 patch("sys.argv", ["process_url_queue.py", "--queue-file", str(queue)]):
                self.assertEqual(process_url_queue.main(), 0)

    def test_rejects_unreviewed_storyboard(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            queue, _ = self._fixture(root)
            storyboard = root / "approved-storyboard.json"
            data = json.loads(storyboard.read_text())
            data["compliance_audit"]["disclosure_verified"] = False
            storyboard.write_text(json.dumps(data), encoding="utf-8")
            errors = StringIO()
            with patch.object(process_url_queue, "ROOT", root), \
                 patch("sys.argv", ["process_url_queue.py", "--queue-file", str(queue)]), \
                 redirect_stderr(errors):
                self.assertEqual(process_url_queue.main(), 1)
            self.assertIn("human compliance review", errors.getvalue())

    def test_rejects_duplicate_job_identifiers(self):
        with tempfile.TemporaryDirectory() as directory:
            queue = Path(directory) / "queue.jsonl"
            job = {"job_id": "duplicate"}
            queue.write_text(json.dumps(job) + "\n" + json.dumps(job), encoding="utf-8")
            errors = StringIO()
            with patch.object(process_url_queue, "ROOT", Path(directory)), \
                 patch("sys.argv", ["process_url_queue.py", "--queue-file", str(queue)]), \
                 redirect_stderr(errors):
                self.assertEqual(process_url_queue.main(), 1)
            self.assertIn("Duplicate job_id", errors.getvalue())


if __name__ == "__main__":
    unittest.main()
