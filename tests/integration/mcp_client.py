#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Drive one stdio MCP server through initialize, list, success and error calls."""
import argparse
import json
import tempfile
from pathlib import Path

from mcp_stdio import Connection, mirrored, spawn
from processes import stop


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("binary")
    parser.add_argument("tool")
    parser.add_argument("--transcript", type=Path)
    args = parser.parse_args()
    transcript = []
    with tempfile.TemporaryDirectory(prefix="supple-mcp-test-") as workdir:
        process = spawn([args.binary, "--mcp", "--workdir", workdir])
        try:
            mcp = Connection(process, 20, log=transcript)
            mcp.initialize("integration-client")
            listed = mcp.request("tools/list", {})
            names = {tool["name"] for tool in listed["result"]["tools"]}
            assert args.tool in names, sorted(names)
            mirrored(mcp.tool(args.tool, {}))
            failure = mcp.tool(args.tool, {"misspelled": 1}, refused=True)
            assert failure["structuredContent"]["code"] == "command.invalid_args", failure
            assert "Hint:" in failure["content"][0]["text"], failure
            mcp.close()
        finally:
            stop(process, timeout=5, graceful=False)
        if args.transcript:
            args.transcript.parent.mkdir(parents=True, exist_ok=True)
            args.transcript.write_text("\n\n".join(
                f"{direction}\n{json.dumps(message, indent=2, ensure_ascii=False)}"
                for direction, message in transcript) + "\n", encoding="utf-8")
    print(f"MCP {args.tool}: initialize, list, success, error passed")


if __name__ == "__main__":
    main()
