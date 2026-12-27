# SPDX-License-Identifier: GPL-3.0-or-later
"""The MCP client of the tests, the demos and the tools: JSON-RPC over a server's
standard streams.

    with session([engine, "--mcp", "--workdir", folder], "my-test") as mcp:
        track = mcp.exec("track.add", {"name": "Bass"})["track"]
"""
from __future__ import annotations

from contextlib import contextmanager
import json
import os
import subprocess
import time
from pathlib import Path
from typing import Any, Iterator

from pipe_ready import wait_pipe
from processes import stop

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


@contextmanager
def session(argv: list[str], client: str, *, timeout: float = 120,
            env: dict[str, str] | None = None) -> Iterator[Connection]:
    """A server or proxy started with `argv` and greeted as `client`. It must end cleanly
    with the block, and is ended when the block fails."""
    process = spawn(argv, env=env)
    try:
        mcp = Connection(process, timeout)
        mcp.initialize(client)
        yield mcp
        mcp.close(timeout)
    finally:
        stop(process, timeout=5, graceful=False)
        for stream in (process.stdin, process.stdout, process.stderr):
            stream.close()


class Connection:
    """NDJSON JSON-RPC over `process`'s pipes. `timeout` is how long the server may be
    silent, in seconds: it ends a hang, and must be longer than the slowest render."""

    def __init__(self, process: subprocess.Popen, timeout: float) -> None:
        self.process = process
        self.timeout = timeout
        self.pending = bytearray()
        self.next_id = 1

    def stderr(self) -> str:
        return self.process.stderr.read().decode(errors="replace")

    def write(self, message: Message) -> None:
        data = memoryview((json.dumps(message, separators=(",", ":")) + "\n").encode())
        while data:
            sent = os.write(self.process.stdin.fileno(), data)
            assert sent, "MCP stdin closed during a request"
            data = data[sent:]

    def receive(self, method: str) -> Message:
        end = self.pending.find(b"\n")
        while end < 0:
            scanned = len(self.pending)
            assert scanned <= MAX_FRAME, f"MCP frame over {MAX_FRAME} bytes on {method}"
            if not wait_pipe(self.process.stdout, self.timeout):
                raise AssertionError(f"MCP server silent for {self.timeout:g} s on {method}")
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

    def request(self, method: str, params: Message | None = None) -> Message:
        """Sends one request and returns its whole response, which must succeed."""
        identifier = self.next_id
        self.next_id += 1
        message: Message = {"jsonrpc": "2.0", "id": identifier, "method": method}
        if params is not None:
            message["params"] = params
        self.write(message)
        response = self.receive(method)
        assert response.get("id") == identifier, (method, response)
        assert "error" not in response and "result" in response, (method, response)
        return response

    def notify(self, method: str, params: Message | None = None) -> None:
        message: Message = {"jsonrpc": "2.0", "method": method}
        if params is not None:
            message["params"] = params
        self.write(message)

    def initialize(self, client: str) -> Message:
        result = self.request("initialize", {
            "protocolVersion": PROTOCOL, "capabilities": {},
            "clientInfo": {"name": client, "version": "1.0"}})["result"]
        assert result["protocolVersion"] == PROTOCOL, result
        assert "tools" in result["capabilities"], result
        self.notify("notifications/initialized")
        return result

    def tool(self, name: str, arguments: Message, *, refused: bool | None = False) -> Message:
        """One tools/call result; it must be a tool error exactly when `refused` (None: either)."""
        result = self.finished(
            self.request("tools/call", {"name": name, "arguments": arguments})["result"])
        assert refused is None or bool(result.get("isError")) == refused, (name, result)
        return result

    def finished(self, result: Message) -> Message:
        """`result`, or that of the job that goes on where a call took too long."""
        answer = result.get("structuredContent") or {}
        late = (isinstance(w, dict) and w["code"] == "job.running"  # (some warn in plain words)
                for w in answer.get("warnings", []))
        if not any(late):
            return result
        while answer["status"] == "running":
            result = self.request("tools/call", {"name": "exec", "arguments": {
                "command": "job.wait", "args": {"job": answer["job"]}}})["result"]
            answer = result["structuredContent"]
        if answer["status"] != "done":
            return {"isError": True, "content": result["content"],
                    "structuredContent": answer.get("error", answer)}
        whole = dict(answer["result"])
        for key in ("inline_audio", "warnings"):
            if key in answer:
                whole[key] = answer[key]
        return {"structuredContent": whole, "content": [
            {"type": "text", "text": json.dumps(whole)}, *result["content"][1:]]}

    def call(self, name: str, arguments: Message | None = None) -> Message:
        """The structured answer of one tool, which must succeed."""
        return mirrored(self.tool(name, arguments or {}))

    def exec(self, command: str, args: Message | None = None) -> Message:
        """The answer of one command, which must succeed."""
        return self.call("exec", {"command": command, "args": args or {}})

    def refused(self, command: str, args: Message, code: str) -> Message:
        """The error of a command that must be refused with `code`: it says where and what next."""
        error = self.tool("exec", {"command": command, "args": args}, refused=True)["structuredContent"]
        assert error["code"] == code, (command, error)
        assert error["message"] and error["hint"] and "path" in error, (command, error)
        return error

    def close(self, timeout: float = 10) -> None:
        """End of input: the server must exit 0 having written nothing unasked."""
        self.process.stdin.close()
        code = self.process.wait(timeout=timeout)
        assert code == 0, f"MCP server exited {code}: {self.stderr()}"
        rest = bytes(self.pending) + self.process.stdout.read()
        assert not rest, f"MCP server wrote unrequested output: {rest[:400]!r}"
