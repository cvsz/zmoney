"""Bounded Playwright helper for JavaScript-rendered product galleries."""

import ipaddress
import socket
import ssl
from http.client import HTTPSConnection

MAX_PAGE_BYTES = 2 * 1024 * 1024
MAX_BROWSER_REQUESTS = 80
MAX_BROWSER_TRANSFER_BYTES = 100 * 1024 * 1024
MAX_BROWSER_RESOURCE_BYTES = 5 * 1024 * 1024
USER_AGENT = "zmoney-product-media-stager/1.0 (+operator initiated)"


def resolve_public_addresses(host: str) -> list[str]:
    try:
        literal = ipaddress.ip_address(host)
    except ValueError:
        try:
            records = socket.getaddrinfo(host, 443, type=socket.SOCK_STREAM)
        except OSError as exc:
            raise ValueError(f"Could not resolve public media host: {host}") from exc
        addresses = sorted({
            address for record in records
            if isinstance((address := record[4][0]), str)
        })
    else:
        addresses = [str(literal)]
    if not addresses or any(not ipaddress.ip_address(address).is_global for address in addresses):
        raise ValueError(f"Refusing non-public media host: {host}")
    return addresses


def validate_https_url(url: str) -> tuple[str, str]:
    from urllib.parse import urlsplit

    try:
        parsed = urlsplit(url)
        port = parsed.port
    except ValueError as exc:
        raise ValueError("Invalid media URL") from exc
    if parsed.scheme != "https" or not parsed.hostname or parsed.username or parsed.password:
        raise ValueError("Only credential-free HTTPS URLs are accepted")
    if port not in (None, 443):
        raise ValueError("Only HTTPS port 443 is accepted")
    if any(ord(char) < 32 for char in url):
        raise ValueError("URL contains control characters")
    return parsed.hostname.encode("idna").decode("ascii"), parsed.path or "/"


def fetch_https(url: str, max_bytes: int) -> tuple[bytes, str]:
    from urllib.parse import urlsplit

    host, path = validate_https_url(url)
    parsed = urlsplit(url)
    target = path + (f"?{parsed.query}" if parsed.query else "")
    addresses = resolve_public_addresses(host)
    last_error: Exception | None = None
    for address in addresses:
        context = ssl.create_default_context()
        connection = HTTPSConnection(host, 443, timeout=20, context=context)
        raw_socket = None
        try:
            raw_socket = socket.create_connection((address, 443), timeout=20)
            connection.sock = context.wrap_socket(raw_socket, server_hostname=host)
            raw_socket = None
            connection.request("GET", target, headers={
                "Host": host, "User-Agent": USER_AGENT,
                "Accept": "text/html,image/*;q=0.9,*/*;q=0.1",
            })
            response = connection.getresponse()
            if response.status != 200:
                raise ValueError(f"Media server returned HTTP {response.status}; redirects are not followed")
            length = response.getheader("Content-Length")
            if length and int(length) > max_bytes:
                raise ValueError("Remote response exceeds the configured size limit")
            content_type = (response.getheader("Content-Type") or "").split(";", 1)[0].lower()
            body = response.read(max_bytes + 1)
            if len(body) > max_bytes:
                raise ValueError("Remote response exceeds the configured size limit")
            return body, content_type
        except (OSError, ValueError) as exc:
            last_error = exc
            if isinstance(exc, ValueError):
                raise
        finally:
            connection.close()
            if raw_socket is not None:
                raw_socket.close()
    raise ValueError("Could not fetch remote resource over validated HTTPS") from last_error


class BrowserEgressBudget:
    def __init__(self) -> None:
        self.requests = 0
        self.bytes = 0

    def fetch(self, url: str, max_bytes: int) -> tuple[bytes, str]:
        remaining = MAX_BROWSER_TRANSFER_BYTES - self.bytes
        if remaining <= 0:
            raise ValueError("Browser transfer budget exceeded")
        data, content_type = fetch_https(url, min(max_bytes, remaining))
        self.bytes += len(data)
        if self.bytes > MAX_BROWSER_TRANSFER_BYTES:
            raise ValueError("Browser transfer budget exceeded")
        return data, content_type

    def consume_request(self) -> None:
        self.requests += 1
        if self.requests > MAX_BROWSER_REQUESTS:
            raise ValueError("Browser request budget exceeded")


def make_browser_route_handler(budget: BrowserEgressBudget):
    """Route every browser request through the pinned-IP HTTPS client."""
    def handle(route) -> None:
        request = route.request
        try:
            budget.consume_request()
            if request.method == "OPTIONS":
                route.fulfill(status=204, body=b"", headers={
                    "access-control-allow-origin": "*",
                    "access-control-allow-methods": "GET, HEAD, OPTIONS",
                    "access-control-allow-headers": "*",
                })
                return
            if request.method != "GET" or not request.url.lower().startswith("https://"):
                route.abort(error_code="blockedbyclient")
                return
            data, content_type = budget.fetch(request.url, MAX_BROWSER_RESOURCE_BYTES)
            route.fulfill(status=200, body=data, content_type=content_type or "application/octet-stream",
                          headers={"access-control-allow-origin": "*"})
        except Exception:  # noqa: BLE001 - any failed route must fail closed
            route.abort(error_code="blockedbyclient")
    return handle


def fetch_rendered_html(url: str) -> str:
    """Render a product page with all browser egress pinned and budgeted."""
    import importlib

    try:
        playwright_api = importlib.import_module("playwright.sync_api")
    except ImportError as exc:
        raise RuntimeError("Playwright is not installed; install the optional browser dependency") from exc
    with playwright_api.sync_playwright() as playwright:
        browser = playwright.chromium.launch(headless=True)
        context = browser.new_context(service_workers="block", accept_downloads=False)
        budget = BrowserEgressBudget()
        context.route("**/*", make_browser_route_handler(budget))
        context.route_web_socket("**/*", lambda websocket: websocket.close(code=1008, reason="network disabled"))
        page = context.new_page()
        page.set_default_navigation_timeout(25_000)
        try:
            page.goto(url, wait_until="domcontentloaded")
            height = min(int(page.evaluate("document.body ? document.body.scrollHeight : 0")), 12_000)
            for position in range(0, height, 800):
                page.evaluate("position => window.scrollTo(0, position)", position)
                page.wait_for_timeout(150)
            page.wait_for_timeout(800)
            return page.content()
        finally:
            context.close()
            browser.close()
