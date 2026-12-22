#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""What every MCP server of ours does: the handshake, the tool list, an answer, an error,
and a Lua script whose edits are in the session.

  mcp_server.py <engine or sandbox> engine|sandbox
"""
import sys
import tempfile

from mcp_stdio import session

ENGINE_SCRIPT = """
local ids = {}
q.batch('two tracks', function()
  ids[#ids + 1] = q.track.add{name = 'Scripted A'}.track
  ids[#ids + 1] = q.track.add{name = 'Scripted B'}.track
end)
print('made ' .. #ids)
return {tracks = ids}
"""
SANDBOX_SCRIPT = """
local s = q.session.get()
print('rate ' .. s.settings.sample_rate)
return {rate = s.settings.sample_rate}
"""


def main():
    binary, kind = sys.argv[1:]
    engine = kind == "engine"
    overview = "session_describe" if engine else "session_get"
    with tempfile.TemporaryDirectory(prefix="supple-mcp-test-") as workdir, \
            session([binary, "--mcp", "--workdir", workdir], "server-test", timeout=20) as mcp:
        names = {tool["name"] for tool in mcp.request("tools/list", {})["result"]["tools"]}
        assert overview in names, sorted(names)
        mcp.call(overview)
        failure = mcp.tool(overview, {"misspelled": 1}, refused=True)
        assert failure["structuredContent"]["code"] == "command.invalid_args", failure
        assert "Hint:" in failure["content"][0]["text"], failure

        out = mcp.exec("script.run", {"name": "two", "budget_ms": 2000,
                                      "code": ENGINE_SCRIPT if engine else SANDBOX_SCRIPT})
        assert out["script"] == "two" and out["instructions"] > 0 and out["log"], out
        if engine:
            tracks = mcp.call("query", {"command": "track.list", "args": {}})["tracks"]
            assert {"Scripted A", "Scripted B"} <= {track["name"] for track in tracks}, tracks
            assert set(out["result"]["tracks"]) <= {track["id"] for track in tracks}, (out, tracks)
        else:
            assert mcp.call("session_get")["settings"]["sample_rate"] == out["result"]["rate"], out
        for code, error in (("q.no_such_command()", "script.error"), ("return 1 +", "script.syntax")):
            broken = mcp.tool("exec", {"command": "script.run", "args": {"code": code}}, refused=True)
            assert broken["structuredContent"]["code"] == error, broken
    print(f"MCP server ({kind}): list, answer, error and script passed")


if __name__ == "__main__":
    main()
