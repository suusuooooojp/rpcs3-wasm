#!/usr/bin/env python3
"""Static file server for web/ with COOP/COEP headers required by SharedArrayBuffer / Pthreads."""
import http.server
import os
import sys

PORT = int(sys.argv[1]) if len(sys.argv) > 1 else 8080
WEB_DIR = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "web")


class CoopCoepHandler(http.server.SimpleHTTPRequestHandler):
    def __init__(self, *args, **kwargs):
        super().__init__(*args, directory=WEB_DIR, **kwargs)

    def end_headers(self):
        self.send_header("Cross-Origin-Opener-Policy", "same-origin")
        self.send_header("Cross-Origin-Embedder-Policy", "require-corp")
        self.send_header("Cache-Control", "no-store")
        super().end_headers()


if __name__ == "__main__":
    print(f"Serving {WEB_DIR} on http://localhost:{PORT} (COOP/COEP enabled)")
    with http.server.ThreadingHTTPServer(("127.0.0.1", PORT), CoopCoepHandler) as httpd:
        httpd.serve_forever()
