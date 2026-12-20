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

from mcp_stdio import Connection, spawn, wait_for_socket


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
        server = subprocess.Popen(
            command,
            stdout=subprocess.DEVNULL, stderr=subprocess.PIPE,
        )
        proxy = None
        try:
            # up to 30 s: sanitizer builds start slowly
            wait_for_socket(server, socket, 1200, "socket server")
            proxy = spawn([proxy_binary, "--socket", str(socket)])
            mcp = Connection(proxy, 30)
            mcp.initialize("proxy-test", version=None, capabilities=False, initialized=False)
            listed = mcp.request("tools/list", {})
            names = {tool["name"] for tool in listed["result"]["tools"]}
            # The proxy reconstructs definitions from registry.describe over the socket.
            # It must preserve the same compact hints and schemas as the direct server.
            direct = json.loads(subprocess.run(
                [server_binary, "registry", "--mcp-tools"], capture_output=True,
                encoding="utf-8", check=True,
            ).stdout)
            assert {t["name"]: t for t in listed["result"]["tools"]
                    if t["name"] not in {"describe", "exec", "query"}} == {
                        t["name"]: t for t in direct}
            if engine_mode:
                assert {"session_describe", "music_write", "music_list"} <= names, names
                mcp.tool("music_write", {"new_track": True, "source": "note(0,60,1)"})
                overview = mcp.tool("session_describe", {})["structuredContent"]["text"]
                assert "Music Code tk_" in overview, overview
                assert mcp.tool("music_list", {})["structuredContent"]["total"] == 1
                rack = mcp.tool("rack_add", {"name": "Test rack"})["structuredContent"]
                mcp.tool("rack_patch", {
                    "rack": rack["rack"], "modules": {"osc": {"type": "vco"}},
                    "cables": [["osc.saw", rack["out"] + ".l"]]})
                args = {"rack": rack["rack"], "detail": "graph", "module": rack["out"],
                        "direction": "upstream", "port": "l"}
                graph = mcp.tool("rack_get", args)["structuredContent"]
                assert len(graph["modules"]) == 2 and len(graph["cables"]) == 1, graph
                assert graph == mcp.tool("query", {
                    "command": "rack.get", "args": args})["structuredContent"]
            else:
                assert {"plugin_load", "render"} <= names, names
                mcp.tool("plugin_load", {"plugin": target})
                rendered = mcp.tool("render", {
                    "notation": "voice lead; 1: C4:q r:h r:q", "tail_s": 0.0})
                assert Path(rendered["structuredContent"]["path"]).exists(), rendered
            mcp.close()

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
            if proxy and proxy.poll() is None:
                proxy.kill()
                proxy.wait(timeout=5)
            # Ends the server and, on Windows, the program its supervisor started.
            processes.stop(server, timeout=5)
            # POSIX terminate reaches the supervisor's handler, which passes it on to the
            # program, so the socket is gone. On Windows the program's lock file can stay
            # open for a moment after taskkill returns; remove_tree below waits for that.
            if os.name != "nt":
                assert not socket.exists(), "server left its socket after shutdown"
    finally:
        processes.remove_tree(temporary)
    print(f"MCP proxy socket integration passed in {time.monotonic() - started:.2f}s")


if __name__ == "__main__":
    main()
