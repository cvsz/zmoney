import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from scripts import download_product_broll
from scripts.product_gallery_browser import (
    MAX_BROWSER_REQUESTS,
    MAX_BROWSER_RESOURCE_BYTES,
    MAX_BROWSER_TRANSFER_BYTES,
    BrowserEgressBudget,
    make_browser_route_handler,
    resolve_public_addresses,
    validate_https_url,
)


class ProductGalleryBrowserTests(unittest.TestCase):
    def test_browser_budget_caps_fetch_to_remaining_transfer_quota(self):
        budget = BrowserEgressBudget()
        budget.bytes = MAX_BROWSER_TRANSFER_BYTES - 3
        with patch("scripts.product_gallery_browser.fetch_https", return_value=(b"four", "image/jpeg")) as fetch, \
             self.assertRaisesRegex(ValueError, "transfer budget"):
            budget.fetch("https://cdn.example/image.jpg", 100)
        self.assertEqual(fetch.call_args.args[1], 3)

    def test_browser_route_aborts_plain_http_before_fetch(self):
        class Request:
            method = "GET"
            url = "http://127.0.0.1/admin"

        class Route:
            request = Request()
            aborted = False

            def abort(self, **_kwargs):
                self.aborted = True

        route = Route()
        budget = BrowserEgressBudget()
        with patch.object(budget, "fetch") as fetch:
            make_browser_route_handler(budget)(route)
        self.assertTrue(route.aborted)
        fetch.assert_not_called()

    def test_browser_route_budget_counts_blocked_requests(self):
        class Request:
            method = "OPTIONS"
            url = "http://127.0.0.1/admin"

        class Route:
            request = Request()
            aborted = False
            fulfilled = False

            def abort(self, **_kwargs):
                self.aborted = True

            def fulfill(self, **_kwargs):
                self.fulfilled = True

        budget = BrowserEgressBudget()
        budget.requests = MAX_BROWSER_REQUESTS
        route = Route()
        make_browser_route_handler(budget)(route)
        self.assertTrue(route.aborted)
        self.assertFalse(route.fulfilled)

    def test_browser_route_fetches_https_get_through_validated_egress(self):
        class Request:
            method = "GET"
            url = "https://cdn.example/image.jpg"

        class Route:
            request = Request()
            fulfilled = None

            def fulfill(self, **kwargs):
                self.fulfilled = kwargs

            def abort(self, **_kwargs):
                raise AssertionError("request should have been fulfilled")

        route = Route()
        budget = BrowserEgressBudget()
        with patch.object(budget, "fetch", return_value=(b"image", "image/jpeg")) as fetch:
            make_browser_route_handler(budget)(route)
        fetch.assert_called_once_with(Request.url, MAX_BROWSER_RESOURCE_BYTES)
        self.assertEqual(route.fulfilled["body"], b"image")
        self.assertEqual(route.fulfilled["headers"]["access-control-allow-origin"], "*")

    def test_browser_url_validator_rejects_unsafe_authority(self):
        for url in ("http://shop.example/item", "https://user:pass@shop.example/item",
                    "https://shop.example:8443/item"):
            with self.subTest(url=url), self.assertRaises(ValueError):
                validate_https_url(url)

    def test_browser_dns_rejects_private_addresses(self):
        with patch("scripts.product_gallery_browser.socket.getaddrinfo", return_value=[
            (None, None, None, None, ("127.0.0.1", 443)),
        ]), self.assertRaisesRegex(ValueError, "non-public"):
            resolve_public_addresses("attacker.example")

    def test_entry_point_requires_rights_confirmation_before_delegation(self):
        with patch.object(sys, "argv", ["download_product_broll.py", "--url", "https://shop.example/item",
                                         "--out", "assets/queue/demo"]), \
             patch.object(download_product_broll.subprocess, "run") as run, \
             self.assertRaises(SystemExit):
            download_product_broll.main()
        run.assert_not_called()

    def test_entry_point_delegates_staging_to_native_tool(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            binary = root / "build/product_media_cli"
            binary.parent.mkdir()
            binary.touch()
            arguments = ["download_product_broll.py", "--url", "https://shop.example/item", "--out",
                         "assets/queue/demo", "--confirm-rights", "--use-playwright", "never"]
            fake_result = type("Result", (), {"returncode": 0})()
            with patch.object(download_product_broll, "ROOT", root), patch.object(sys, "argv", arguments), \
                 patch.object(download_product_broll.subprocess, "run", return_value=fake_result) as run:
                self.assertEqual(download_product_broll.main(), 0)
            command = run.call_args.args[0]
            self.assertEqual(command[0], str(binary))
            self.assertIn("--confirm-rights", command)
            self.assertEqual(command[command.index("--use-playwright") + 1], "never")

    def test_internal_browser_helper_enforces_html_size_and_writes_output(self):
        with tempfile.TemporaryDirectory() as directory:
            output = Path(directory) / "rendered.html"
            with patch.object(sys, "argv", ["download_product_broll.py", "--render-html",
                                             "https://shop.example/item", "--output-html", str(output)]), \
                 patch.object(download_product_broll, "fetch_rendered_html", return_value="<html>gallery</html>"):
                self.assertEqual(download_product_broll.main(), 0)
            self.assertEqual(output.read_text(encoding="utf-8"), "<html>gallery</html>")


if __name__ == "__main__":
    unittest.main()
