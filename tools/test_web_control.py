#!/usr/bin/env python3
"""Check a running web control server without changing playback.

Usage: python3 tools/test_web_control.py http://127.0.0.1:9093 /path/to/settings.config
"""
import configparser
import json
import sys
import urllib.error
import urllib.request


def main():
    base, settings_path = sys.argv[1:]
    settings = configparser.ConfigParser(interpolation=None)
    settings.read(settings_path)
    token = settings["General"]["web_control_token"]
    assert len(token) >= 32
    opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))

    def request(path, method="GET", key=token, origin=None):
        headers = {}
        if key is not None:
            headers["Authorization"] = "Bearer " + key
        if origin:
            headers["Origin"] = origin
        req = urllib.request.Request(base + path, method=method, headers=headers)
        try:
            response = opener.open(req, timeout=10)
        except urllib.error.HTTPError as error:
            response = error
        with response:
            return response.code, response.headers, response.read()

    status, headers, body = request("/", key=None)
    assert status == 200 and b"viewport" in body
    assert "frame-ancestors 'none'" in headers["Content-Security-Policy"]
    assert headers["Cache-Control"] == "no-store"
    assert "Access-Control-Allow-Origin" not in headers
    assert request("/apk")[0] == 404
    for path, mime in [("/control.js", "text/javascript"), ("/style.css", "text/css")]:
        status, headers, _ = request(path, key=None)
        assert status == 200 and headers["Content-Type"].startswith(mime)
    assert request("/api/state", key=None)[0] == 401
    assert request("/api/state", key="wrong")[0] == 401
    assert request("/api/state?token=" + token, key=None)[0] == 401
    assert request("/api/state", origin="http://untrusted.invalid")[0] == 403
    assert request("/api/play", method="POST", key=None)[0] == 401
    assert request("/api/restart", method="POST", key=None)[0] == 401
    assert request("/api/restart")[0] == 405
    assert request("/api/subtitle", method="POST", key=None)[0] == 401
    assert request("/api/reconnect", method="POST", key=None)[0] == 401
    assert request("/api/subtitle?value=missing&track=0", method="POST")[0] == 400
    assert request("/api/reconnect?value=nonexistent-device", method="POST")[0] in (400, 409)
    assert request("/api/volume?value=50")[0] == 405
    assert request("/api/device?value=nonexistent-device", method="POST")[0] == 400
    for action in ("move-up", "move-down", "move-top", "move-bottom"):
        assert request(f"/api/{action}", method="POST", key=None)[0] == 401
        assert request(f"/api/{action}?value=nonexistent-item", method="POST")[0] in (404, 409)
    assert request("/api/media?value=nonexistent-item", method="POST")[0] == 404
    assert request("/api/convert-aac?value=nonexistent-item", method="POST")[0] in (400, 409)
    for value in ["-1", "101", "not-a-number"]:
        assert request("/api/volume?value=" + value, method="POST")[0] in (400, 409)
    assert request("/api/seek?value=-1", method="POST")[0] in (400, 409)
    assert request("/missing")[0] == 404
    status, _, body = request("/api/state")
    assert status == 200
    state = json.loads(body)
    assert len(state["instanceId"]) == 32
    assert isinstance(state["queue"], list) and isinstance(state["devices"], list)
    assert all(isinstance(item["filename"], str) for item in state["queue"])
    assert isinstance(state["playbackRequest"]["id"], str)
    assert isinstance(state["youtubeQueue"], list)
    assert isinstance(state["youtubeLastFailure"], dict)
    assert isinstance(state["mediaInfo"], dict)
    assert isinstance(state["aacStatus"], str)
    assert -1 <= state["aacProgress"] <= 99
    assert isinstance(state["playing"], bool)
    assert isinstance(state["lastDeviceId"], str)
    assert isinstance(state["reconnectStatus"], str)
    assert isinstance(state["subtitles"]["tracks"], list)
    assert isinstance(state["subtitles"]["selection"], int)
    assert isinstance(state["playbackRequest"]["status"], str)
    assert isinstance(state["playbackRequest"]["progress"], int)
    assert isinstance(state["discovering"], bool)
    assert isinstance(state["discoveryReady"], bool)
    assert "web_control_token" not in state
    print("Web control: HTTP, authentication, origin checks, validation and state passed.")


if __name__ == "__main__":
    main()
