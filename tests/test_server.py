"""Tests for FastAPI server endpoints in app/server.py."""

from __future__ import annotations

import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from fastapi.testclient import TestClient

from app.server import DIST_DIR, RUNTIME_STORYBOARD_PATH, app


class ServerTests(unittest.TestCase):
    def setUp(self) -> None:
        self.client = TestClient(app)

    def test_health_and_favicon(self) -> None:
        health = self.client.get("/api/health")
        self.assertEqual(health.status_code, 200)
        self.assertEqual(health.json(), {"status": "ok"})

        favicon = self.client.get("/favicon.ico")
        self.assertEqual(favicon.status_code, 200)
        self.assertIn("image/svg+xml", favicon.headers.get("content-type", ""))

    def test_output_file_missing_and_traversal(self) -> None:
        missing = self.client.get("/api/output/does_not_exist.mp4")
        self.assertEqual(missing.status_code, 404)

        traversal = self.client.get("/api/output/..%2FREADME.md")
        self.assertEqual(traversal.status_code, 404)

    def test_output_file_serves_existing_file(self) -> None:
        DIST_DIR.mkdir(parents=True, exist_ok=True)
        sample = DIST_DIR / "_test_output_sample.mp4"
        sample.write_bytes(b"test")
        try:
            resp = self.client.get("/api/output/_test_output_sample.mp4")
            self.assertEqual(resp.status_code, 200)
            self.assertEqual(resp.content, b"test")
        finally:
            sample.unlink(missing_ok=True)
        rejected = self.client.get("/api/output/README.md")
        self.assertEqual(rejected.status_code, 404)

    def test_generate_storyboard_validates_product_name(self) -> None:
        token = "x" * 32
        headers = {"Authorization": "Bearer " + token}
        with patch.dict("os.environ", {"ZMONEY_DASHBOARD_TOKEN": token}):
            empty = self.client.post("/api/generate-storyboard", params={"product_name": "   "}, headers=headers)
        self.assertEqual(empty.status_code, 400)

        with patch.dict("os.environ", {"ZMONEY_DASHBOARD_TOKEN": token}):
            too_long = self.client.post("/api/generate-storyboard", params={"product_name": "x" * 201}, headers=headers)
        self.assertEqual(too_long.status_code, 400)

    def test_mutating_routes_fail_closed_without_dashboard_token(self) -> None:
        with tempfile.TemporaryDirectory() as tmp, \
             patch.dict("os.environ", {}, clear=True), \
             patch("app.server.ASSETS_DIR", Path(tmp)), \
             patch("app.server.DIST_DIR", Path(tmp)), \
             patch("app.server.subprocess.run") as mock_run, \
             patch("app.server.subprocess.Popen") as mock_popen:
            mock_run.return_value.returncode = 0
            mock_run.return_value.stderr = ""
            generate = self.client.post("/api/generate-storyboard", params={"product_name": "Test"})
            render = self.client.post("/api/render")
            upload = self.client.post(
                "/api/upload-broll",
                files={"file": ("clip.mp4", b"media", "video/mp4")},
            )

        self.assertEqual(generate.status_code, 503)
        self.assertEqual(render.status_code, 503)
        self.assertEqual(upload.status_code, 503)
        mock_run.assert_not_called()
        mock_popen.assert_not_called()

    def test_upload_rejects_oversized_payload_before_write(self) -> None:
        with tempfile.TemporaryDirectory() as tmp, \
             patch.dict("os.environ", {"ZMONEY_DASHBOARD_TOKEN": "x" * 32}), \
             patch("app.server.ASSETS_DIR", Path(tmp)), \
             patch("app.server.MAX_UPLOAD_BYTES", 4, create=True):
            response = self.client.post(
                "/api/upload-broll",
                headers={"Authorization": "Bearer " + "x" * 32},
                files={"file": ("clip.mp4", b"12345", "video/mp4")},
            )
            files = list(Path(tmp).iterdir())

        self.assertEqual(response.status_code, 413)
        self.assertEqual(files, [])

    def test_generate_storyboard_invokes_script(self) -> None:
        token = "x" * 32
        with patch.dict("os.environ", {"ZMONEY_DASHBOARD_TOKEN": token}), patch("app.server.subprocess.run") as mock_run:
            mock_run.return_value.returncode = 0
            resp = self.client.post("/api/generate-storyboard", params={"product_name": "Test Mic"}, headers={"Authorization": "Bearer " + token})
            self.assertEqual(resp.status_code, 200)
            body = resp.json()
            self.assertEqual(body["status"], "generated")
            self.assertEqual(body["returncode"], 0)
            self.assertEqual(body["output"], RUNTIME_STORYBOARD_PATH.name)
            cmd = mock_run.call_args.args[0]
            self.assertIn("--output", cmd)
            self.assertIn(str(RUNTIME_STORYBOARD_PATH), cmd)

    def test_trigger_render_passes_active_storyboard(self) -> None:
        token = "x" * 32
        with tempfile.TemporaryDirectory() as tmp:
            pipeline = Path(tmp) / "media_pipeline_cli"
            pipeline.touch()
            with patch.dict("os.environ", {"ZMONEY_DASHBOARD_TOKEN": token}), \
                 patch("app.server.BUILD_DIR", Path(tmp)), \
                 patch("app.server.subprocess.Popen") as mock_popen:
                mock_popen.return_value.pid = 12345
                resp = self.client.post("/api/render", headers={"Authorization": "Bearer " + token})
            self.assertEqual(resp.status_code, 200)
            body = resp.json()
            self.assertEqual(body["status"], "started")
            self.assertEqual(body["pid"], 12345)
            cmd = mock_popen.call_args.args[0]
            self.assertIn("--storyboard", cmd)
            self.assertEqual(body["storyboard"], cmd[cmd.index("--storyboard") + 1])


if __name__ == "__main__":
    unittest.main()
