#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Run a Lua script over MCP: `exec` with script.run, its edits visible to a
later query, and a structured error when the script misbehaves."""
import argparse
import tempfile

from mcp_stdio import Connection, spawn
from processes import stop


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("binary")
    parser.add_argument("mode", choices=["engine", "sandbox"])
    args = parser.parse_args()
    if args.mode == "engine":
        # A script that edits, in one transaction, and returns what it made.
        code = ("local ids = {}\n"
                "q.batch('two tracks', function()\n"
                "  ids[#ids + 1] = q.track.add{name = 'Scripted A'}.track\n"
                "  ids[#ids + 1] = q.track.add{name = 'Scripted B'}.track\n"
                "end)\n"
                "print('made ' .. #ids)\n"
                "return {tracks = ids}")
        # The engine has the generic `query` tool (session.describe exists).
        follow_up = {"name": "query", "arguments": {"command": "track.list", "args": {}}}
    else:
        # The sandbox has no tracks: read the session through the script.
        code = ("local s = q.session.get()\n"
                "print('rate ' .. s.settings.sample_rate)\n"
                "return {rate = s.settings.sample_rate}")
        # The sandbox has no `query` tool: its dedicated session tool is name_get.
        follow_up = {"name": "session_get", "arguments": {}}

    with tempfile.TemporaryDirectory(prefix="supple-mcp-script-") as workdir:
        process = spawn([args.binary, "--mcp", "--workdir", workdir])
        try:
            mcp = Connection(process, 20)
            mcp.initialize("script-client")
            out = mcp.tool("exec", {"command": "script.run", "args": {
                "name": "mcp-demo", "code": code, "budget_ms": 2000}})["structuredContent"]
            assert out["script"] == "mcp-demo", out
            assert out["instructions"] > 0, out
            assert isinstance(out["log"], list) and out["log"], out

            # What the script did is in the session, visible to any client.
            seen = mcp.tool(follow_up["name"], follow_up["arguments"])["structuredContent"]
            if args.mode == "engine":
                names = {track["name"] for track in seen["tracks"]}
                assert {"Scripted A", "Scripted B"} <= names, seen
                assert out["result"]["tracks"][0] == seen["tracks"][1]["id"], (out, seen)
            else:
                assert seen["settings"]["sample_rate"] == out["result"]["rate"], (out, seen)

            # A script that raises comes back as a structured command error.
            broken = mcp.tool("exec", {"command": "script.run", "args": {
                "code": "q.no_such_command()"}}, refused=True)
            assert broken["structuredContent"]["code"] == "script.error", broken

            syntax = mcp.tool("exec", {"command": "script.run", "args": {
                "code": "return 1 +"}}, refused=True)
            assert syntax["structuredContent"]["code"] == "script.syntax", syntax

            mcp.close()
        finally:
            stop(process, timeout=5, graceful=False)
    print(f"MCP script.run ({args.mode}): exec, session, structured errors passed")


if __name__ == "__main__":
    main()
