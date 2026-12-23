#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise engine/sandbox socket servers through the stdio MCP proxy."""
import json
import os
import processes
import subprocess
import sys
import tempfile
import time
from pathlib import Path

from mcp_stdio import session, wait_for_socket


def check_closed(server_command, proxy_binary, socket):
    """A client that connected before the app keeps its tools through starts and stops, and
    needs neither a new list nor a new connection."""
    probe = {"text": "track.add"}
    with session([proxy_binary, "--socket", str(socket)], "early-bird", timeout=30) as mcp:
        def refused():
            error = mcp.refused("track.add", {"name": "Bass"}, "mcp.app_not_running")
            assert str(socket) in error["path"], error
            assert "no need to reconnect" in error["hint"], error

        def reached(server):
            """The first answer of the app. The socket's file says nothing yet: it is there
            before the app listens, and on Windows after it was ended."""
            for _ in range(1200):
                result = mcp.tool("describe", probe, refused=None)["structuredContent"]
                if result.get("code") != "mcp.app_not_running":
                    return result
                assert server.poll() is None, server.stderr.read().decode(errors="replace")
                time.sleep(0.025)
            raise AssertionError(f"the app was not reached: {result}")

        closed = mcp.request("tools/list", {})["result"]["tools"]
        assert {"session_describe", "describe", "exec", "query"} <= {t["name"] for t in closed}
        refused()
        for _ in range(2):
            server = subprocess.Popen(server_command, stdout=subprocess.DEVNULL,
                                      stderr=subprocess.PIPE)
            try:
                # Of the same build, the app has the same list: the reply comes first, so
                # there was no notification.
                assert reached(server)["namespaces"]
                assert mcp.request("tools/list", {})["result"]["tools"] == closed
            finally:
                processes.stop(server, timeout=5)
            refused()
            assert mcp.request("tools/list", {})["result"]["tools"] == closed


def main():
    server_binary, proxy_binary, target = sys.argv[1:4]
    engine_mode = target == "--engine"
    started = time.monotonic()
    temporary = tempfile.mkdtemp(prefix="supple-proxy-test-")
    try:
        socket = Path(temporary) / "control.sock"
        command = [server_binary, "serve", "--socket", str(socket), "--workdir", temporary]
        if not engine_mode:
            command += ["--plugin-path", str(Path(target).parent)]
        if engine_mode:
            check_closed(command, proxy_binary, socket)
        server = subprocess.Popen(
            command,
            stdout=subprocess.DEVNULL, stderr=subprocess.PIPE,
        )
        try:
            # up to 30 s: sanitizer builds start slowly
            wait_for_socket(server, socket, 1200, "socket server")
            with session([proxy_binary, "--socket", str(socket)], "proxy-test", timeout=30) as mcp:
                listed = mcp.request("tools/list", {})["result"]["tools"]
                names = {tool["name"] for tool in listed}
                # The proxy reconstructs definitions from registry.describe over the socket.
                # It must preserve the same compact hints and schemas as the direct server.
                direct = json.loads(subprocess.run(
                    [server_binary, "registry", "--mcp-tools"], capture_output=True,
                    encoding="utf-8", check=True,
                ).stdout)
                assert {t["name"]: t for t in listed
                        if t["name"] not in {"describe", "exec", "query"}} == {
                            t["name"]: t for t in direct}
                if engine_mode:
                    assert {"session_describe", "music_write", "music_list"} <= names, names
                    mcp.call("music_write", {"new_track": True, "source": "note(0,60,1)"})
                    overview = mcp.call("session_describe")["text"]
                    assert "Music Code tk_" in overview, overview
                    assert mcp.call("music_list")["total"] == 1
                    rack = mcp.call("rack_add", {"name": "Test rack"})
                    mcp.call("rack_patch", {
                        "rack": rack["rack"], "modules": {"osc": {"type": "vco"}},
                        "cables": [["osc.saw", rack["out"] + ".l"]]})
                    args = {"rack": rack["rack"], "detail": "graph", "module": rack["out"],
                            "direction": "upstream", "port": "l"}
                    graph = mcp.call("rack_get", args)
                    assert len(graph["modules"]) == 2 and len(graph["cables"]) == 1, graph
                    assert graph == mcp.call("query", {"command": "rack.get", "args": args})
                else:
                    assert {"plugin_load", "render"} <= names, names
                    mcp.call("plugin_load", {"plugin": target})
                    rendered = mcp.call("render", {"notation": "voice lead; 1: C4:q r:h r:q", "tail_s": 0.0})
                    assert Path(rendered["path"]).exists(), rendered

            # The CLI must forward --tools all to the proxy catalogue builder.
            messages = [
                {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {
                    "protocolVersion": "2025-06-18", "clientInfo": {"name": "all-tools-test"}}},
                {"jsonrpc": "2.0", "id": 2, "method": "tools/list"},
            ]
            all_tools = subprocess.run(
                [proxy_binary, "--socket", str(socket), "--tools", "all"],
                input="".join(json.dumps(m) + "\n" for m in messages),
                capture_output=True, encoding="utf-8", check=True,
            )
            replies = [json.loads(line) for line in all_tools.stdout.splitlines()]
            assert [reply.get("id") for reply in replies] == [1, 2], replies
            assert all("error" not in reply for reply in replies), replies
            all_listed = replies[1]["result"]["tools"]
            registry = json.loads(subprocess.run(
                [server_binary, "registry"], capture_output=True, encoding="utf-8", check=True,
            ).stdout)["commands"]
            generic = {"describe", "exec"} | ({"query"} if engine_mode else set())
            public = {c["name"].replace(".", "_") for c in registry.values()
                      if c["exposure"] != "internal"}
            assert {t["name"] for t in all_listed} == public | generic
            assert names <= {t["name"] for t in all_listed}
            if engine_mode:
                assert "fx_patch_list" not in names
                assert "fx_patch_list" in {t["name"] for t in all_listed}
            for options in [("--tools",), ("--tools", "invalid")]:
                invalid = subprocess.run([proxy_binary, *options], capture_output=True, text=True)
                assert invalid.returncode == 2, invalid
                assert "--tools core|all" in invalid.stderr
        finally:
            processes.stop(server, timeout=5)
            # Windows ends the server at once, so it leaves its socket.
            if os.name != "nt":
                assert not socket.exists(), "server left its socket after shutdown"
    finally:
        processes.remove_tree(temporary)
    print(f"MCP proxy socket integration passed in {time.monotonic() - started:.2f}s")


if __name__ == "__main__":
    main()
