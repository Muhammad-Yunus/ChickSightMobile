#!/usr/bin/env python3
"""End-to-end HTTP REST + RFC6455 WebSocket contract parity test for ChickSight Pure-C backend."""

import base64
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
import socket
import struct
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.parse
import urllib.request


def http_req(base_url, path, method="GET", body=None, token=None):
    data = json.dumps(body).encode("utf-8") if body is not None else None
    req = urllib.request.Request(f"{base_url}{path}", data=data, method=method)
    if body is not None:
        req.add_header("Content-Type", "application/json")
    if token:
        req.add_header("Authorization", f"Bearer {token}")
    try:
        with urllib.request.urlopen(req, timeout=5) as resp:
            raw = resp.read().decode("utf-8")
            ctype = resp.headers.get("Content-Type", "")
            parsed = json.loads(raw) if "application/json" in ctype and raw else raw
            return resp.status, parsed
    except urllib.error.HTTPError as e:
        raw = e.read().decode("utf-8")
        try:
            return e.code, json.loads(raw)
        except Exception:
            return e.code, raw


class MiniWsClient:
    def __init__(self, host, port, path):
        self.sock = socket.create_connection((host, port), timeout=5)
        key = base64.b64encode(os.urandom(16)).decode("ascii")
        req = (
            f"GET {path} HTTP/1.1\r\n"
            f"Host: {host}:{port}\r\n"
            "Upgrade: websocket\r\n"
            "Connection: Upgrade\r\n"
            f"Sec-WebSocket-Key: {key}\r\n"
            "Sec-WebSocket-Version: 13\r\n\r\n"
        )
        self.sock.sendall(req.encode("ascii"))
        buf = b""
        while b"\r\n\r\n" not in buf:
            buf += self.sock.recv(4096)
        assert b"101 Switching Protocols" in buf, buf
        expected = base64.b64encode(
            hashlib.sha1((key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode()).digest()
        ).decode()
        assert expected.encode() in buf
        self.extra = buf.split(b"\r\n\r\n", 1)[1]

    def _read_exact(self, n):
        out = bytearray()
        if self.extra:
            take = min(n, len(self.extra))
            out.extend(self.extra[:take])
            self.extra = self.extra[take:]
        while len(out) < n:
            chunk = self.sock.recv(n - len(out))
            if not chunk:
                raise EOFError("WS closed")
            out.extend(chunk)
        return bytes(out)

    def recv_text(self):
        hdr = self._read_exact(2)
        plen = hdr[1] & 0x7F
        if plen == 126:
            plen = struct.unpack("!H", self._read_exact(2))[0]
        elif plen == 127:
            plen = struct.unpack("!Q", self._read_exact(8))[0]
        payload = self._read_exact(plen)
        return payload.decode("utf-8")

    def close(self):
        try:
            self.sock.sendall(b"\x88\x80\x00\x00\x00\x00")
        except Exception:
            pass
        self.sock.close()


def main():
    if len(sys.argv) < 2:
        print("Usage: test_e2e_contract.py <path-to-chicksight-backend>")
        sys.exit(2)
    bin_path = sys.argv[1]
    api_port = 19880
    cam_port = 19090

    with tempfile.TemporaryDirectory() as tmpdir:
        db_path = os.path.join(tmpdir, "chicksight-db.json")
        proc = subprocess.Popen(
            [
                bin_path,
                "--port", str(api_port),
                "--camera-port", str(cam_port),
                "--db", db_path,
                "--sim-fps", "20",
                "--sim-chicks", "3",
                "--workers", "4",
            ],
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
        )
        try:
            base = f"http://127.0.0.1:{api_port}"
            for _ in range(30):
                try:
                    st, health = http_req(base, "/api/health")
                    if st == 200:
                        break
                except Exception:
                    time.sleep(0.1)
            else:
                raise RuntimeError("Server failed to become healthy")

            assert health["ok"] is True
            assert health["backend"] == "nodered"
            assert health["threads"]["vpssRunning"] is True
            assert health["threads"]["tpuRunning"] is True
            assert health["ports"]["apiPort"] == api_port
            assert health["ports"]["cameraWsPort"] == cam_port
            assert health["ports"]["cameraWsListening"] is True
            assert health["websocket"]["liveWsReady"] is True
            assert health["websocket"]["cameraWsReady"] is True

            # Verify built-in BusyBox-friendly CLI probes against running server
            p_http = subprocess.run([bin_path, "--probe-http", "127.0.0.1", str(api_port), "/api/health"],
                                    capture_output=True, text=True, check=True)
            assert '"ok":true' in p_http.stdout
            subprocess.run([bin_path, "--probe-ws", "127.0.0.1", str(cam_port), "/"], check=True)
            subprocess.run([bin_path, "--probe-ws-live", "127.0.0.1", str(api_port), "/ws/live"], check=True)

            # Auth flow
            st, st_body = http_req(base, "/api/auth/status")
            assert st == 200 and st_body["hasUsers"] is False

            st, reg = http_req(base, "/api/auth/register", "POST", {
                "name": "Operator Alpha",
                "email": "alpha@chicksight.test",
                "password": "StrongPassword123",
            })
            assert st == 201 and reg["user"]["role"] == "admin"
            token = reg["token"]

            st, me = http_req(base, "/api/auth/me", token=token)
            assert st == 200 and me["user"]["email"] == "alpha@chicksight.test"

            # Open BOTH /ws/live AND :8090 WS clients concurrently (verify workers stay free!)
            ws_live = MiniWsClient("127.0.0.1", api_port, f"/ws/live?token={urllib.parse.quote(token)}")
            ws_cam = MiniWsClient("127.0.0.1", cam_port, "/")

            # Batch create + camera scan/pair
            st, scan = http_req(base, "/api/camera/scan", "POST", {}, token=token)
            assert st == 200 and len(scan["devices"]) >= 1
            did = scan["devices"][0]["deviceId"]
            st, paired = http_req(base, "/api/camera/pair", "POST", {"deviceId": did}, token=token)
            assert st == 200 and f":{cam_port}" in paired["wsUrl"]

            st, batch = http_req(base, "/api/batches", "POST", {
                "batchCode": "BATCH-C-E2E",
                "targetCount": 120,
            }, token=token)
            assert st == 201 and batch["countedTotal"] == 0
            bid = batch["id"]

            # Expect live VPSS->TPU frames arriving on BOTH WS sockets while HTTP requests execute
            msg_live = json.loads(ws_live.recv_text())
            assert msg_live["type"] == "detection:frame"
            assert msg_live["userId"] == reg["user"]["id"]
            assert msg_live["frame"]["totalCount"] == 3

            msg_cam = json.loads(ws_cam.recv_text())
            assert msg_cam["name"] == "INVOKE"
            assert msg_cam["data"]["coordFormat"] == "center"
            assert isinstance(msg_cam["data"].get("timestamp"), (int, float))
            assert len(msg_cam["data"]["boxes"]) == 3
            assert len(msg_cam["data"]["boxes"][0]) == 6

            # Reject invalid Content-Length and truncated HTTP bodies with 400
            with socket.create_connection(("127.0.0.1", api_port), timeout=3) as rs:
                rs.sendall(b"POST /api/auth/login HTTP/1.1\r\nHost: localhost\r\nContent-Length: abc\r\n\r\n")
                resp_bad = rs.recv(4096)
                assert b"400 Bad Request" in resp_bad, resp_bad

            with socket.create_connection(("127.0.0.1", api_port), timeout=3) as rs:
                rs.sendall(b"POST /api/auth/login HTTP/1.1\r\nHost: localhost\r\nContent-Length: 500\r\n\r\n{\"a\":1}")
                rs.shutdown(socket.SHUT_WR)
                resp_trunc = rs.recv(4096)
                assert b"400 Bad Request" in resp_trunc, resp_trunc

            # Reject oversized URI (414) and Transfer-Encoding: chunked (501)
            with socket.create_connection(("127.0.0.1", api_port), timeout=3) as rs:
                long_path = "/api/health?" + ("x" * 1600)
                rs.sendall(f"GET {long_path} HTTP/1.1\r\nHost: localhost\r\n\r\n".encode("ascii"))
                resp_uri = rs.recv(4096)
                assert b"414 URI Too Long" in resp_uri, resp_uri

            with socket.create_connection(("127.0.0.1", api_port), timeout=3) as rs:
                rs.sendall(b"POST /api/auth/login HTTP/1.1\r\nHost: localhost\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n")
                resp_chunk = rs.recv(4096)
                assert b"501 Not Implemented" in resp_chunk, resp_chunk

            # Reject malformed non-empty JSON payload with 400
            with socket.create_connection(("127.0.0.1", api_port), timeout=3) as rs:
                bad_json = b"{invalid-json"
                rs.sendall(
                    f"POST /api/auth/login HTTP/1.1\r\nHost: localhost\r\nContent-Type: application/json\r\nContent-Length: {len(bad_json)}\r\n\r\n".encode("ascii")
                    + bad_json
                )
                resp_mj = rs.recv(4096)
                assert b"400 Bad Request" in resp_mj, resp_mj

            # Invalid snapshots limit falls back safely
            st, snaps_bad = http_req(base, "/api/snapshots?limit=abc", token=token)
            assert st == 200 and isinstance(snaps_bad, list)

            # Concurrent HTTP stress + abrupt WS close while another WS client remains active
            ws_live_extra = MiniWsClient("127.0.0.1", api_port, f"/ws/live?token={urllib.parse.quote(token)}")
            ws_live_extra.sock.close()

            def burst_read(_):
                code, d = http_req(base, "/api/dashboard", token=token)
                assert code == 200 and "dailyTrend" in d and len(d["dailyTrend"]) == 7

            with ThreadPoolExecutor(max_workers=8) as ex:
                list(ex.map(burst_read, range(24)))

            # Manual snapshot triggering warning (>=10 boxes) + verify alerts & CSV
            boxes10 = [{"x": 0.1 + 0.05 * i, "y": 0.2, "w": 0.04, "h": 0.04, "conf": 0.9, "trackId": f"m{i}"} for i in range(10)]
            st, snap = http_req(base, "/api/snapshots", "POST", {
                "boxes": boxes10,
                "lines": [{"x1": 0.0, "y1": 0.55, "x2": 1.0, "y2": 0.55}],
                "coordFormat": "topleft",
                "crossedDelta": 5,
                "source": "manual_snapshot",
            }, token=token)
            assert st == 201 and snap["totalCount"] == 10

            # Reset counter via PATCH /api/batches/:id
            st, rst = http_req(base, f"/api/batches/{bid}", "PATCH", {"countedTotal": 0}, token=token)
            assert st == 200 and rst["countedTotal"] == 0

            # Export CSV & mark alerts read
            st, csv_text = http_req(base, "/api/snapshots/export", token=token)
            assert st == 200 and csv_text.startswith("id,recorded_at,batch_id,total_count,")
            st, _ = http_req(base, "/api/alerts/read-all", "PATCH", {}, token=token)
            assert st == 200

            ws_live.close()
            ws_cam.close()

            # Logout & confirm 401
            st, _ = http_req(base, "/api/auth/logout", "POST", {}, token=token)
            assert st == 200
            st, _ = http_req(base, "/api/auth/me", token=token)
            assert st == 401

            print("ALL E2E CONTRACT PARITY & MULTI-THREAD TESTS PASSED!")
        finally:
            proc.terminate()
            try:
                proc.wait(timeout=3)
            except subprocess.TimeoutExpired:
                proc.kill()


if __name__ == "__main__":
    main()
