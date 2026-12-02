#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""The phone page on this computer, for Chrome with Web MIDI (which a page inside claude.ai doesn't get):

    python3 phone/serve.py [PORT]          (default 8765; then http://localhost:PORT)

As `python3 -m http.server`, but every answer says no-store, so a reload always takes the page as it is now (the plain
server let browsers keep an older page: page 21 shown after page 22 was written)."""
import functools
import http.server
import os
import sys


class NoStore(http.server.SimpleHTTPRequestHandler):
    def end_headers(self):
        self.send_header("Cache-Control", "no-store")
        super().end_headers()


def main():
    port = int(sys.argv[1]) if len(sys.argv) > 1 else 8765
    root = os.path.join(os.path.dirname(os.path.abspath(__file__)), "poc")
    handler = functools.partial(NoStore, directory=root)
    with http.server.ThreadingHTTPServer(("127.0.0.1", port), handler) as srv:
        print(f"the phone page: http://localhost:{port}", flush=True)
        srv.serve_forever()


if __name__ == "__main__":
    main()
