import json
import tempfile
import unittest
from pathlib import Path

from fastapi.testclient import TestClient
from PIL import Image

from app.server import app
from scripts.generate_storyboard_th import build_storyboard
from scripts.inspect_contact_tiles import compute_tile_luma
from scripts.prune_old_mp4s import find_old_mp4s
from scripts.synthesize_thai_tts import build_tts_jobs
from scripts.upload_tiktok_shop import build_tiktok_payload
from scripts.upload_youtube_masters import build_youtube_metadata


class VideoPipelineTests(unittest.TestCase):
    def setUp(self) -> None:
        self.sb = json.loads(Path("storyboard_th.json").read_text(encoding="utf-8"))

    def test_build_tts_jobs_counts_all_tracks(self) -> None:
        jobs = build_tts_jobs(
            self.sb,
            Path("assets"),
            yt_voice="th-TH-PremwadeeNeural",
            short_voice="th-TH-PremwadeeNeural",
            yt_rate="+4%",
            short_rate="+10%",
            pitch="+0Hz",
        )
        # 5 youtube_longform scenes + 4 tiktok_shop_short beats + 1 youtube_shorts CTA
        self.assertEqual(len(jobs), 10)
        stems = [j.stem for j in jobs]
        self.assertIn("scene_01_tts", stems)
        self.assertIn("beat_01_tts", stems)
        self.assertIn("beat_04_yt_shorts_tts", stems)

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
        self.assertTrue(sb["compliance_audit"]["disclosure_verified"])
        self.assertEqual(len(sb["youtube_longform"]["scenes"]), 2)
        self.assertEqual(len(sb["tiktok_shop_short"]["beats"]), 2)

    def test_upload_broll_endpoint(self) -> None:
        client = TestClient(app)
        resp = client.post(
            "/api/upload-broll",
            files={"file": ("test_broll_tmp.mp4", b"fake-mp4-bytes", "video/mp4")},
        )
        self.assertEqual(resp.status_code, 200)
        self.assertEqual(resp.json()["filename"], "test_broll_tmp.mp4")
        uploaded = Path("assets/test_broll_tmp.mp4")
        if uploaded.exists():
            uploaded.unlink()


if __name__ == "__main__":
    unittest.main()
