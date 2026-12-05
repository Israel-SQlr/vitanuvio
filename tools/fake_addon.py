#!/usr/bin/env python3
"""Two tiny Stremio stream add-ons on localhost, for desktop screenshots only.
   http://127.0.0.1:8765/alpha/manifest.json  and  /beta/manifest.json"""
import json, sys
from http.server import BaseHTTPRequestHandler, HTTPServer

ADDONS = {
    "alpha": ("Vita Streams", [
        ("Vita Streams\n720p", "Episode.720p.WEB.x264.AAC.mp4\n\U0001F4BE 1.1 GB", 720),
        ("Vita Streams\n480p", "Episode.480p.WEB.x264.mp4\n\U0001F4BE 420 MB", 480),
        ("Vita Streams\n1080p", "Episode.1080p.WEB-DL.mkv\n\U0001F4BE 2.6 GB", 1080),
    ]),
    "beta": ("Cloud Mirror", [
        ("Cloud Mirror\n4K", "Episode.2160p.HDR.HEVC.x265.mkv\n\U0001F4BE 9.8 GB", 2160),
        ("Cloud Mirror\n720p", "Episode.720p.HDTV.x264.mp4\n\U0001F4BE 980 MB", 720),
    ]),
}

class H(BaseHTTPRequestHandler):
    def log_message(self, *a): pass
    def do_GET(self):
        parts = self.path.strip("/").split("/")
        key = parts[0]
        if key not in ADDONS: return self.send_error(404)
        name, streams = ADDONS[key]
        if parts[1:] == ["manifest.json"]:
            body = {"id": "dev.vitanuvio." + key, "version": "1.0.0", "name": name, "description": "Screenshot fixture",
                    "resources": ["stream"], "types": ["movie", "series"], "idPrefixes": ["tt"], "catalogs": []}
        elif len(parts) >= 4 and parts[1] == "stream":
            body = {"streams": [{"name": n, "title": t, "url": "http://127.0.0.1:8765/v/%s/%d.mp4" % (key, i)}
                                for i, (n, t, q) in enumerate(streams)]}
        else:
            return self.send_error(404)
        data = json.dumps(body).encode()
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

HTTPServer(("127.0.0.1", int(sys.argv[1]) if len(sys.argv) > 1 else 8765), H).serve_forever()
