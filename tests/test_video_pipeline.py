import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout
from io import StringIO
from pathlib import Path
from unittest.mock import patch

from fastapi.testclient import TestClient
from PIL import Image

from app.server import app
from scripts import run_pipeline, upload_tiktok_shop
from scripts.generate_storyboard_th import build_storyboard
from scripts.inspect_contact_tiles import compute_tile_luma
from scripts.inspect_contact_tiles import main as inspect_tiles_main
from scripts.inspect_video_frames import main as inspect_frames_main
from scripts.prune_old_mp4s import find_old_mp4s
from scripts.prune_old_mp4s import main as prune_main
from scripts.publish_masters import main as publish_masters_main
from scripts.qc_storyboard import inspect_storyboard
from scripts.upload_tiktok_shop import build_tiktok_payload
from scripts.upload_youtube_masters import build_youtube_metadata
from scripts.verify_rendered_masters import main as verify_masters_main


class VideoPipelineTests(unittest.TestCase):
    def setUp(self) -> None:
        self.sb = json.loads(Path("storyboard_th.json").read_text(encoding="utf-8"))

    def test_build_youtube_metadata_longform_and_shorts(self) -> None:
        long_meta = build_youtube_metadata(self.sb, is_shorts=False)
        short_meta = build_youtube_metadata(self.sb, is_shorts=True)
        self.assertEqual(long_meta["snippet"]["defaultLanguage"], "th")
        self.assertTrue(long_meta["status"]["containsSyntheticMedia"])
        self.assertTrue(short_meta["snippet"]["title"].endswith("#Shorts"))

    def test_build_tiktok_payload_inbox_mode(self) -> None:
        payload = build_tiktok_payload(self.sb, mode="inbox")
        self.assertEqual(payload["post_info"]["privacy_level"], "SELF_ONLY")
        self.assertTrue(payload["post_info"]["brand_content_toggle"])
        self.assertIn("#โฆษณา", payload["hashtags"])

    def test_tiktok_direct_post_defaults_to_private_visibility(self) -> None:
        payload = build_tiktok_payload(self.sb, mode="direct")
        self.assertEqual(payload["post_info"]["privacy_level"], "SELF_ONLY")

    def test_tiktok_chunk_layout_respects_provider_bounds(self) -> None:
        size = 70 * 1024 * 1024
        chunk_size, chunk_count = upload_tiktok_shop.chunk_layout(size)
        self.assertLessEqual(chunk_size, 64 * 1024 * 1024)
        self.assertGreaterEqual(chunk_size, 5 * 1024 * 1024)
        self.assertEqual((size + chunk_size - 1) // chunk_size, chunk_count)

    def test_compute_tile_luma_detects_dark_and_bright_tiles(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            img_path = Path(tmp) / "contact.jpg"
            im = Image.new("RGB", (20, 20), (0, 0, 0))
            for y in range(10):
                for x in range(10):
                    im.putpixel((x, y), (200, 200, 200))
            im.save(img_path)

            tiles, size = compute_tile_luma(img_path, cols=2, rows=2, min_luma=12.0)
            self.assertEqual(size, (20, 20))
            self.assertEqual(len(tiles), 4)
            self.assertTrue(tiles[0][3])   # top-left bright
            self.assertFalse(tiles[1][3])  # top-right dark

    def test_contact_tile_qa_fails_when_expected_sheets_are_missing(self) -> None:
        with tempfile.TemporaryDirectory() as tmp, \
             patch.object(sys, "argv", ["inspect_contact_tiles.py", "--frames-dir", tmp]), \
             redirect_stdout(StringIO()), redirect_stderr(StringIO()):
            result = inspect_tiles_main()
        self.assertEqual(result, 1)

    def test_frame_extraction_fails_when_expected_masters_are_missing(self) -> None:
        with tempfile.TemporaryDirectory() as tmp, \
             patch.object(sys, "argv", ["inspect_video_frames.py", "--dist-dir", tmp,
                                         "--frames-out", str(Path(tmp) / "frames")]), \
             redirect_stdout(StringIO()), redirect_stderr(StringIO()):
            result = inspect_frames_main()
        self.assertEqual(result, 1)

    def test_native_master_verifier_fails_closed_when_masters_are_missing(self) -> None:
        with tempfile.TemporaryDirectory() as tmp, \
             patch.object(sys, "argv", ["verify_rendered_masters.py", "--dist-dir", tmp,
                                          "--assets-dir", str(Path(tmp) / "assets")]), \
             redirect_stdout(StringIO()), redirect_stderr(StringIO()):
            result = verify_masters_main()
        self.assertEqual(result, 1)

    @unittest.skipUnless(
        shutil.which("ffmpeg") and Path("build/media_pipeline_cli").is_file()
        and Path("build/audio_quality_cli").is_file(),
        "ffmpeg and native media pipeline/audio quality CLIs are required",
    )
    def test_native_master_verifier_accepts_valid_synthetic_masters_and_rejects_changed_visual(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            dist = root / "dist"
            assets = root / "assets"
            dist.mkdir()
            assets.mkdir()
            visual_data = {"scene_01.jpg": b"synthetic scene visual", "beat_01.jpg": b"synthetic beat visual"}
            for name, contents in visual_data.items():
                (assets / name).write_bytes(contents)
            targets = (
                ("youtube_16x9_master.mp4", "1920x1080", "scene_01.jpg"),
                ("tiktok_shop_9x16_master.mp4", "1080x1920", "beat_01.jpg"),
                ("youtube_shorts_9x16_master.mp4", "1080x1920", "beat_01.jpg"),
            )
            masters = {}
            for filename, dimensions, visual in targets:
                master = dist / filename
                subprocess.run(
                    ["ffmpeg", "-y", "-hide_banner", "-loglevel", "error", "-f", "lavfi", "-i",
                     f"color=c=blue:s={dimensions}:r=30:d=2", "-f", "lavfi", "-i",
                     "sine=frequency=440:sample_rate=48000:duration=2", "-shortest", "-c:v", "libx264",
                     "-preset", "ultrafast", "-threads", "1", "-pix_fmt", "yuv420p", "-c:a", "aac",
                     "-b:a", "128k", "-ar", "48000", "-ac", "2", str(master)], check=True,
                )
                normalized = subprocess.run(
                    [str(Path("build/audio_quality_cli").resolve()), "normalize", str(master)],
                    capture_output=True, text=True, check=False,
                )
                self.assertEqual(normalized.returncode, 0, normalized.stderr)
                masters[filename] = {
                    "sha256": hashlib.sha256(master.read_bytes()).hexdigest(),
                    "scene_count": 1,
                    "visual_integrity": "asset_backed",
                    "visual_assets": [{
                        "name": visual,
                        "sha256": hashlib.sha256((assets / visual).read_bytes()).hexdigest(),
                    }],
                }
            (dist / "render_manifest.json").write_text(json.dumps({
                "schema_version": 1, "fps": 30, "masters": masters,
            }), encoding="utf-8")
            frames = root / "review frames"
            command = [
                str(Path("build/media_pipeline_cli").resolve()), "--qa-only", "--out-dir", str(dist),
                "--assets-dir", str(assets), "--frames-out", str(frames), "--fps", "30",
            ]
            finalized = subprocess.run(
                command, capture_output=True, text=True, check=False,
            )
            self.assertEqual(finalized.returncode, 0, finalized.stderr)
            report = json.loads((dist / "qa_report.json").read_text(encoding="utf-8"))
            self.assertTrue(report["passed"])
            self.assertEqual(report["audio_targets"]["integrated_lufs"], -14.0)
            (assets / "scene_01.jpg").write_bytes(b"changed synthetic visual")
            rejected = subprocess.run(command, capture_output=True, text=True, check=False)
            self.assertNotEqual(rejected.returncode, 0)
            self.assertIn("visual asset hash changed", rejected.stdout + rejected.stderr)
            self.assertFalse((dist / "qa_report.json").exists())

    def test_quality_gates_stop_at_first_failure(self) -> None:
        failure = subprocess.CalledProcessError(1, ["media_pipeline_cli"])
        self.assertTrue(hasattr(run_pipeline, "run_quality_gates"))
        with patch("scripts.run_pipeline.subprocess.run", side_effect=failure) as run_step, \
             self.assertRaises(subprocess.CalledProcessError):
            run_pipeline.run_quality_gates(Path("dist"), Path("assets"), 30)
        self.assertEqual(run_step.call_count, 1)
        self.assertIn("--qa-only", run_step.call_args.args[0])

    def test_publisher_runs_quality_gates_before_any_uploader(self) -> None:
        failure = subprocess.CalledProcessError(1, ["verify_rendered_masters.py"])
        with tempfile.TemporaryDirectory() as tmp, \
             patch.object(sys, "argv", ["publish_masters.py", "--dist-dir", tmp]), \
             patch("scripts.publish_masters.subprocess.run", side_effect=failure) as run, \
             self.assertRaises(subprocess.CalledProcessError):
            publish_masters_main()
        self.assertEqual(run.call_count, 1)
        self.assertIn("media_pipeline_cli", " ".join(run.call_args.args[0]))

    def test_find_old_mp4s_respects_cutoff_and_extension(self) -> None:
        import os
        with tempfile.TemporaryDirectory() as tmp:
            arch = Path(tmp)
            old_mp4 = arch / "old.mp4"
            new_mp4 = arch / "new.mp4"
            keep_json = arch / "storyboard_th.json"
            old_mp4.write_bytes(b"old")
            new_mp4.write_bytes(b"new")
            keep_json.write_text("{}", encoding="utf-8")

            now = 1_700_000_000.0
            os.utime(old_mp4, (now - 40 * 86400, now - 40 * 86400))
            os.utime(new_mp4, (now - 5 * 86400, now - 5 * 86400))
            os.utime(keep_json, (now - 40 * 86400, now - 40 * 86400))

            found = find_old_mp4s(arch, days=30, now=now)
            self.assertEqual(found, [old_mp4])

    def test_prune_defaults_to_preview_without_deleting(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            archive = Path(tmp)
            old_mp4 = archive / "old.mp4"
            old_mp4.write_bytes(b"old")
            with patch.object(sys, "argv", ["prune_old_mp4s.py", "--archive-dir", tmp, "--days", "0"]), \
                 redirect_stdout(StringIO()):
                prune_main()
            self.assertTrue(old_mp4.exists())

    def test_backend_api_health_and_storyboard(self) -> None:
        client = TestClient(app)
        self.assertEqual(client.get("/api/health").json(), {"status": "ok"})
        sb_resp = client.get("/api/storyboard")
        self.assertEqual(sb_resp.status_code, 200)
        self.assertIn("youtube_longform", sb_resp.json())
        self.assertEqual(client.get("/").status_code, 200)

    def test_generate_storyboard_th_structure(self) -> None:
        sb = build_storyboard("หูฟังไร้สาย", "คนทำงาน")
        self.assertEqual(sb["product_name_th"], "หูฟังไร้สาย")
        self.assertFalse(sb["compliance_audit"]["disclosure_verified"])
        self.assertFalse(sb["compliance_audit"]["prohibited_claims_checked"])
        self.assertTrue(sb["review_required"])
        self.assertEqual(len(sb["youtube_longform"]["scenes"]), 2)
        self.assertEqual(len(sb["tiktok_shop_short"]["beats"]), 2)

    def test_qc_extracts_current_track_schema_and_timing(self) -> None:
        report = inspect_storyboard(self.sb)
        self.assertEqual(report["scene_count"], 9)
        self.assertGreater(report["total_duration_seconds"], 0)

    @unittest.skipUnless(Path("build/render_thai_video").is_file(), "C++ renderer must be built for this integration check")
    def test_renderer_rejects_missing_visual_before_audio_decode(self) -> None:
        font = Path("/usr/share/fonts/truetype/noto/NotoSansThai-Bold.ttf")
        if not font.is_file():
            self.skipTest("Thai font is unavailable")
        storyboard = {
            "compliance_audit": {"disclosure_verified": True, "prohibited_claims_checked": True},
            "youtube_longform": {"scenes": [{"scene_id": 1, "voiceover_text": "test"}]},
        }
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            sb_path = root / "storyboard.json"
            sb_path.write_text(json.dumps(storyboard), encoding="utf-8")
            result = subprocess.run(
                ["build/render_thai_video", "--storyboard", str(sb_path), "--assets-dir", str(root),
                 "--out-dir", str(root / "dist"), "--font", str(font), "--no-hw", "--yt-only"],
                capture_output=True, text=True, check=False,
            )
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("Missing required visual asset", result.stderr)

    def test_upload_broll_endpoint(self) -> None:
        client = TestClient(app)
        token = "x" * 32
        with tempfile.TemporaryDirectory() as tmp, \
             patch.dict("os.environ", {"ZMONEY_DASHBOARD_TOKEN": token}), \
             patch("app.server.ASSETS_DIR", Path(tmp)):
            resp = client.post(
                "/api/upload-broll",
                headers={"Authorization": "Bearer " + token},
                files={"file": ("test_broll_tmp.mp4", b"\x00\x00\x00\x18ftypmp42", "video/mp4")},
            )
            self.assertEqual(resp.status_code, 200)
            self.assertEqual(resp.json()["filename"], "test_broll_tmp.mp4")
            self.assertEqual((Path(tmp) / "test_broll_tmp.mp4").read_bytes(), b"\x00\x00\x00\x18ftypmp42")


    def test_quality_gates_write_passed_machine_readable_report(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            dist = root / "dist"
            assets = root / "assets"
            frames = root / "frames"
            dist.mkdir()
            assets.mkdir()
            masters = {
                name: {"sha256": "abc", "visual_integrity": "asset_backed"}
                for name in run_pipeline._MASTER_TRACKS
            }
            (dist / "render_manifest.json").write_text(
                json.dumps({"schema_version": 1, "fps": 30, "masters": masters}), encoding="utf-8"
            )

            def fake_run(command, check=False):
                self.assertIn("--qa-only", command)
                (dist / "qa_report.json").write_text(json.dumps({
                    "passed": True,
                    "audio_targets": {"integrated_lufs": -14.0},
                }), encoding="utf-8")

            with patch("scripts.run_pipeline.subprocess.run", side_effect=fake_run):
                report = run_pipeline.run_quality_gates(dist, assets, 30, frames)

            self.assertTrue(report["passed"])
            self.assertEqual(report["audio_targets"]["integrated_lufs"], -14.0)
            self.assertEqual(json.loads((dist / "qa_report.json").read_text())["passed"], True)

    def test_loudness_report_parser_reads_integrated_and_true_peak(self) -> None:
        from scripts.audio_quality import parse_loudness_report

        report = '''[Parsed_loudnorm_0] {"input_i":"-14.2","input_tp":"-1.3","input_lra":"4.0"}'''
        metrics = parse_loudness_report(report)
        self.assertEqual(metrics, {"integrated_lufs": -14.2, "true_peak_dbtp": -1.3})

    def test_loudness_gate_rejects_level_and_true_peak_out_of_range(self) -> None:
        from scripts.audio_quality import validate_loudness

        failures = validate_loudness({"integrated_lufs": -10.0, "true_peak_dbtp": -0.2})
        self.assertEqual(len(failures), 2)

    @unittest.skipUnless(shutil.which("ffmpeg"), "ffmpeg is required for loudness integration test")
    def test_normalize_master_audio_meets_loudness_gate(self) -> None:
        from scripts.audio_quality import normalize_master_audio

        with tempfile.TemporaryDirectory() as tmp:
            media_dir = Path(tmp) / "media files"
            media_dir.mkdir()
            video_path = media_dir / "sample with spaces.mp4"
            subprocess.run(
                ["ffmpeg", "-y", "-v", "error", "-f", "lavfi", "-i",
                 "color=c=blue:s=320x240:r=30:d=5", "-f", "lavfi", "-i",
                 "sine=frequency=440:duration=5", "-shortest", "-c:v", "libx264",
                 "-pix_fmt", "yuv420p", "-c:a", "aac", "-b:a", "128k", str(video_path)],
                check=True,
            )
            metrics = normalize_master_audio(video_path)
            self.assertLessEqual(abs(metrics["integrated_lufs"] + 14.0), 1.0)
            self.assertLessEqual(metrics["true_peak_dbtp"], -1.0)

    def test_failed_native_audio_normalization_preserves_original(self) -> None:
        from scripts.audio_quality import normalize_master_audio

        with tempfile.TemporaryDirectory() as tmp:
            media_path = Path(tmp) / "invalid master.mp4"
            original = b"not an MP4 and must not be replaced"
            media_path.write_bytes(original)
            with self.assertRaises(RuntimeError):
                normalize_master_audio(media_path)
            self.assertEqual(media_path.read_bytes(), original)
            self.assertEqual(list(Path(tmp).glob(".*-normalize-*.mp4")), [])

    @unittest.skipUnless(
        os.name != "nt" and shutil.which("ffmpeg") and Path("build/tts_adapter").is_file(),
        "POSIX, ffmpeg, and the native TTS adapter are required",
    )
    def test_native_tts_adapter_uses_explicit_provider_and_preserves_existing_output_on_failure(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            assets = root / "assets with spaces"
            assets.mkdir()
            temp_work = root / "temporary work"
            temp_work.mkdir()
            storyboard = root / "reviewed storyboard.json"
            storyboard.write_text(json.dumps({
                "youtube_longform": {"scenes": [{"scene_id": 1, "voiceover_text": "Thai test narration"}]},
            }), encoding="utf-8")
            fake_provider = root / "provider fixture"
            fake_provider.write_text(
                "#!/usr/bin/env python3\n"
                "import subprocess, sys\n"
                "if 'PROVIDER_FAILURE' in sys.argv: raise SystemExit(17)\n"
                "target = next(arg.split('=', 1)[1] for arg in sys.argv if arg.startswith('--write-media='))\n"
                "subprocess.run(['ffmpeg', '-y', '-hide_banner', '-loglevel', 'error', '-f', 'lavfi', "
                "'-i', 'sine=frequency=440:duration=1.2', '-c:a', 'libmp3lame', '-b:a', '64k', target], check=True)\n",
                encoding="utf-8",
            )
            fake_provider.chmod(0o700)
            adapter = Path("build/tts_adapter").resolve()
            command = [str(adapter), "--storyboard", str(storyboard), "--assets-dir", str(assets),
                       "--python", str(fake_provider), "--concurrency", "1"]
            environment = {**os.environ, "TMPDIR": str(temp_work)}

            created = subprocess.run(command, capture_output=True, text=True, env=environment, check=False)
            self.assertEqual(created.returncode, 0, created.stderr)
            output = assets / "scene_01_tts.mp3"
            self.assertTrue(output.is_file())
            probe = subprocess.run(
                ["ffprobe", "-v", "error", "-show_entries", "stream=sample_rate,channels",
                 "-of", "json", str(output)], capture_output=True, text=True, check=True,
            )
            audio = json.loads(probe.stdout)["streams"][0]
            self.assertEqual(audio["sample_rate"], "48000")
            self.assertEqual(audio["channels"], 2)
            original = output.read_bytes()

            storyboard.write_text(json.dumps({
                "youtube_longform": {"scenes": [{"scene_id": 1, "voiceover_text": "PROVIDER_FAILURE"}]},
            }), encoding="utf-8")
            failed = subprocess.run([*command, "--overwrite"], capture_output=True, text=True,
                                    env=environment, check=False)
            self.assertNotEqual(failed.returncode, 0)
            self.assertEqual(output.read_bytes(), original)
            self.assertEqual(list(assets.glob(".scene_01_tts-*.mp3")), [])

    @unittest.skipUnless(
        shutil.which("ffmpeg") and Path("build/image_luma_cli.exe" if os.name == "nt" else "build/image_luma_cli").is_file(),
        "ffmpeg and the native image luma CLI are required",
    )
    def test_native_frame_extraction_creates_contact_sheets_and_preserves_unrelated_files(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            dist = root / "masters"
            frames = root / "frames with spaces"
            dist.mkdir()
            (frames / "16x9").mkdir(parents=True)
            unrelated = frames / "16x9" / "keep.txt"
            unrelated.write_text("keep", encoding="utf-8")
            stale_frame = frames / "16x9" / "frame_999.jpg"
            stale_frame.write_bytes(b"old generated frame")
            targets = (
                ("youtube_16x9_master.mp4", "160x90"),
                ("tiktok_shop_9x16_master.mp4", "90x160"),
                ("youtube_shorts_9x16_master.mp4", "90x160"),
            )
            for filename, size in targets:
                subprocess.run(
                    ["ffmpeg", "-y", "-hide_banner", "-loglevel", "error", "-f", "lavfi",
                     "-i", f"color=c=blue:s={size}:r=30:d=5", "-c:v", "libx264", "-pix_fmt",
                     "yuv420p", str(dist / filename)], check=True,
                )
            result = subprocess.run(
                [str(Path("build/image_luma_cli.exe" if os.name == "nt" else "build/image_luma_cli").resolve()),
                 "extract", str(dist), str(frames), "30"],
                capture_output=True, text=True, check=False,
            )
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertTrue((frames / "contact_16x9.jpg").is_file())
            self.assertTrue((frames / "contact_9x16.jpg").is_file())
            self.assertTrue((frames / "contact_shorts_9x16.jpg").is_file())
            self.assertTrue(list((frames / "16x9").glob("frame_*.jpg")))
            self.assertFalse(stale_frame.exists())
            self.assertEqual(unrelated.read_text(encoding="utf-8"), "keep")


if __name__ == "__main__":
    unittest.main()
