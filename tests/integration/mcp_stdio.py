# SPDX-License-Identifier: GPL-3.0-or-later
"""Synchronous JSON-RPC over the MCP integration server's standard streams."""
from __future__ import annotations

import json
import os
import subprocess
import time
from pathlib import Path
from typing import Any

from pipe_ready import wait_pipe

PROTOCOL = "2025-06-18"
MAX_FRAME = 16 * 1024 * 1024  # rpc::kMaxMessageBytes, without the newline

Message = dict[str, Any]


def spawn(argv: list[str], *, env: dict[str, str] | None = None) -> subprocess.Popen:
    """A stdio MCP server or proxy, unbuffered so frames are read as they arrive."""
    return subprocess.Popen([str(part) for part in argv], stdin=subprocess.PIPE,
                            stdout=subprocess.PIPE, stderr=subprocess.PIPE, bufsize=0, env=env)


def wait_for_socket(server: subprocess.Popen, socket: Path, attempts: int, what: str) -> None:
    """Poll every 25 ms (`attempts` times) until `server` serves `socket`; fail with its
    stderr if it exits first."""
    for _ in range(attempts):
        if socket.exists():
            return
        if server.poll() is not None:
            raise AssertionError(f"{what} exited {server.returncode} before serving its socket: "
                                 + server.stderr.read().decode(errors="replace"))
        time.sleep(0.025)
    assert socket.exists(), f"{what} did not serve its socket"


def mirrored(result: Message) -> Message:
    """A tool result's structuredContent, checked against its JSON text content."""
    structured = result["structuredContent"]
    assert isinstance(structured, dict), result
    assert json.loads(result["content"][0]["text"]) == structured, result
    return structured


class Connection:
    """NDJSON JSON-RPC over `process`'s pipes. With `log`, every message sent and every
    response is appended as ("request" | "response", message)."""

    def __init__(self, process: subprocess.Popen, timeout: float, *,
                 log: list[tuple[str, Message]] | None = None) -> None:
        self.process = process
        self.timeout = timeout
        self.log = log
        self.pending = bytearray()
        self.next_id = 1

    def stderr(self) -> str:
        return self.process.stderr.read().decode(errors="replace")

    def write(self, message: Message) -> None:
        if self.log is not None:
            self.log.append(("request", message))
        data = memoryview((json.dumps(message, separators=(",", ":")) + "\n").encode())
        while data:
            sent = os.write(self.process.stdin.fileno(), data)
            assert sent, "MCP stdin closed during a request"
            data = data[sent:]

    def receive(self, method: str, timeout: float | None = None) -> Message:
        limit = self.timeout if timeout is None else timeout
        end = self.pending.find(b"\n")
        while end < 0:
            scanned = len(self.pending)
            assert scanned <= MAX_FRAME, f"MCP frame over {MAX_FRAME} bytes on {method}"
            if not wait_pipe(self.process.stdout, limit):
                raise AssertionError(f"MCP server silent for {limit:g} s on {method}")
            chunk = os.read(self.process.stdout.fileno(), 1 << 16)
            if not chunk:
                raise AssertionError(f"MCP server closed stdout on {method} (exit "
                                     f"{self.process.poll()}): {self.stderr()}")
            self.pending.extend(chunk)
            end = self.pending.find(b"\n", scanned)
        assert end <= MAX_FRAME, f"MCP frame over {MAX_FRAME} bytes on {method}"
        frame = bytes(self.pending[:end])
        del self.pending[: end + 1]
        message = json.loads(frame)
        assert isinstance(message, dict) and message.get("jsonrpc") == "2.0", frame[:400]
        return message

    def request(self, method: str, params: Message | None = None,
                timeout: float | None = None) -> Message:
        """Sends one request and returns its whole response, which must succeed."""
        identifier = self.next_id
        self.next_id += 1
        message: Message = {"jsonrpc": "2.0", "id": identifier, "method": method}
        if params is not None:
            message["params"] = params
        self.write(message)
        response = self.receive(method, timeout)
        assert response.get("id") == identifier, (method, response)
        assert "error" not in response and "result" in response, (method, response)
        if self.log is not None:
            self.log.append(("response", response))
        return response

    def notify(self, method: str, params: Message | None = None) -> None:
        message: Message = {"jsonrpc": "2.0", "method": method}
        if params is not None:
            message["params"] = params
        self.write(message)

    def initialize(self, client: str, *, version: str | None = "1.0",
                   capabilities: bool = True, initialized: bool = True) -> Message:
        """The handshake. The proxy journeys send the minimal form (no client
        capabilities or version, no notifications/initialized)."""
        params: Message = {"protocolVersion": PROTOCOL}
        if capabilities:
            params["capabilities"] = {}
        params["clientInfo"] = {"name": client}
        if version is not None:
            params["clientInfo"]["version"] = version
        result = self.request("initialize", params)["result"]
        assert result["protocolVersion"] == PROTOCOL, result
        assert "tools" in result["capabilities"], result
        if initialized:
            self.notify("notifications/initialized")
        return result

    def tool(self, name: str, arguments: Message, *, refused: bool = False,
             timeout: float | None = None) -> Message:
        """One tools/call result; it must be a tool error exactly when `refused`."""
        result = self.request("tools/call", {"name": name, "arguments": arguments},
                              timeout)["result"]
        assert bool(result.get("isError")) == refused, (name, result)
        return result

    def close(self, timeout: float = 10) -> None:
        """End of input: the server must exit 0 having written nothing unasked."""
        self.process.stdin.close()
        code = self.process.wait(timeout=timeout)
        assert code == 0, f"MCP server exited {code}: {self.stderr()}"
        rest = bytes(self.pending) + self.process.stdout.read()
        assert not rest, f"MCP server wrote unrequested output: {rest[:400]!r}"
