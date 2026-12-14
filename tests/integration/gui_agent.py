#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""An agent drives the running GUI over its control socket (gui.md §1): the
GUI serves the command bus from its UI thread, so strips an agent adds through
the MCP proxy are in the session the window shows. The GUI runs offscreen and
writes its final frame as a PNG on exit."""
import json
import os
import struct
import subprocess
import sys
import tempfile
import zlib
from pathlib import Path

from mcp_stdio import Connection, spawn, wait_for_socket
from processes import stop


def child_pids(parent):
    """Process ids of `parent`'s direct children (Windows). The app runs as a worker
    under the crash supervisor (ADR-0083), so the process the test starts owns no
    window: its child does."""
    import ctypes
    from ctypes import wintypes

    class ProcessEntry(ctypes.Structure):  # PROCESSENTRY32W
        _fields_ = [("dwSize", wintypes.DWORD), ("cntUsage", wintypes.DWORD),
                    ("th32ProcessID", wintypes.DWORD), ("th32DefaultHeapID", ctypes.c_size_t),
                    ("th32ModuleID", wintypes.DWORD), ("cntThreads", wintypes.DWORD),
                    ("th32ParentProcessID", wintypes.DWORD), ("pcPriClassBase", wintypes.LONG),
                    ("dwFlags", wintypes.DWORD), ("szExeFile", wintypes.WCHAR * 260)]

    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.CreateToolhelp32Snapshot.argtypes = [wintypes.DWORD, wintypes.DWORD]
    kernel.CreateToolhelp32Snapshot.restype = wintypes.HANDLE
    kernel.Process32FirstW.argtypes = [wintypes.HANDLE, ctypes.POINTER(ProcessEntry)]
    kernel.Process32FirstW.restype = wintypes.BOOL
    kernel.Process32NextW.argtypes = [wintypes.HANDLE, ctypes.POINTER(ProcessEntry)]
    kernel.Process32NextW.restype = wintypes.BOOL
    kernel.CloseHandle.argtypes = [wintypes.HANDLE]
    snapshot = kernel.CreateToolhelp32Snapshot(0x2, 0)  # TH32CS_SNAPPROCESS
    if snapshot in (None, wintypes.HANDLE(-1).value):
        return set()
    children = set()
    try:
        entry = ProcessEntry()
        entry.dwSize = ctypes.sizeof(ProcessEntry)
        found = kernel.Process32FirstW(snapshot, ctypes.byref(entry))
        while found:
            if entry.th32ParentProcessID == parent:
                children.add(entry.th32ProcessID)
            found = kernel.Process32NextW(snapshot, ctypes.byref(entry))
    finally:
        kernel.CloseHandle(snapshot)
    return children


def close_gui(process):
    """Use the native close event on Windows, where terminate skips cleanup."""
    if os.name != "nt":
        process.terminate()
        return
    import ctypes
    from ctypes import wintypes
    owners = {process.pid} | child_pids(process.pid)
    user = ctypes.WinDLL("user32", use_last_error=True)
    callback_type = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    user.EnumWindows.argtypes = [callback_type, wintypes.LPARAM]
    user.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
    user.PostMessageW.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM]
    posted = []

    @callback_type
    def close(window, _):
        owner = wintypes.DWORD()
        user.GetWindowThreadProcessId(window, ctypes.byref(owner))
        if owner.value in owners:
            posted.append(bool(user.PostMessageW(window, 0x0010, 0, 0)))  # WM_CLOSE
        return True

    user.EnumWindows(close, 0)
    assert any(posted), "the GUI has no native window to close"


def png_size_and_pixels(path):
    data = Path(path).read_bytes()
    assert data[:8] == b"\x89PNG\r\n\x1a\n", "not a PNG"
    at, idat, width, height = 8, b"", 0, 0
    while at < len(data):
        length, kind = struct.unpack(">I4s", data[at:at + 8])
        body = data[at + 8:at + 8 + length]
        if kind == b"IHDR":
            width, height = struct.unpack(">II", body[:8])
        elif kind == b"IDAT":
            idat += body
        at += 12 + length
    raw = zlib.decompress(idat)
    return width, height, raw


def main():
    gui_binary, proxy_binary, snapshot = sys.argv[1:4]
    # AF_UNIX is also the Windows transport; keep its endpoint below 108 bytes.
    with tempfile.TemporaryDirectory(prefix="sg-") as temporary:
        socket = Path(temporary) / "control.sock"
        gui = subprocess.Popen(
            [gui_binary, "--offscreen", "--socket", str(socket), "--workdir", temporary,
             "--snapshot", snapshot, "--audio", "dummy"],
            stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        proxy = None
        try:
            wait_for_socket(gui, socket, 400, "the GUI")
            proxy = spawn([proxy_binary, "--socket", str(socket)])
            mcp = Connection(proxy, 30)
            mcp.initialize("gui-agent-test", version=None, capabilities=False,
                           initialized=False)
            names = {tool["name"] for tool in mcp.request("tools/list", {})["result"]["tools"]}
            assert "track_add" in names, sorted(names)[:20]
            for kind, name in [("buss", "Drums"), ("channel", "Kick")]:
                mcp.tool("track_add", {"type": kind, "name": name})
            described = mcp.tool("session_describe", {})
            text = json.dumps(described)
            assert "Drums" in text and "Kick" in text, text[:400]
            # Check that the agent can persist the project in its private workdir.
            mcp.tool("project_save", {"path": str(Path(temporary) / "song.json")})
            mcp.close()
            close_gui(gui)
            assert gui.wait(timeout=20) == 0, gui.stderr.read().decode()
        finally:
            # Reap both children on every path, including native close failures.
            stop(proxy, timeout=5, graceful=False)
            code = stop(gui, timeout=20)
        assert code == 0, f"GUI exited {code}: {gui.stderr.read().decode()}"
    width, height, raw = png_size_and_pixels(snapshot)
    assert width >= 1280 and height >= 800 and width * 800 == height * 1280, (width, height)
    assert len(raw) == height * (width * 4 + 1)
    print(f"ok: agent added strips over the GUI's socket; final frame {width}x{height}")


if __name__ == "__main__":
    main()
