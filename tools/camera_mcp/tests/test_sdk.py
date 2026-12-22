#!/usr/bin/env python3
"""Official MCP SDK client checks for advertised protocol versions."""
from __future__ import annotations

import os
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
ML = ROOT.parents[1]
SIM_DIR = ML / "modules" / "mcp_usb" / "tests"


async def _list_tools(session, cursor):
    """mcp 1.x takes cursor=, 2.x takes params=PaginatedRequestParams."""
    if not cursor:
        return await session.list_tools()
    try:
        return await session.list_tools(cursor=cursor)
    except TypeError:
        from mcp.types import PaginatedRequestParams

        return await session.list_tools(params=PaginatedRequestParams(cursor=cursor))


class SdkClientTests(unittest.IsolatedAsyncioTestCase):
    @classmethod
    def setUpClass(cls):
        import subprocess

        subprocess.check_call(["make", "-C", str(SIM_DIR), "mcp_sim"])

    async def _session(self):
        from mcp import ClientSession
        from mcp.client.stdio import StdioServerParameters, stdio_client

        env = os.environ.copy()
        env["CAMERA_MCP_ARTIFACTS"] = str(ROOT / "tests" / ".artifacts")
        env["CAMERA_MCP_TEST"] = "1"
        params = StdioServerParameters(
            command=sys.executable,
            args=[str(ROOT / "camera-mcp"), "--backend", "fake", "--profile", "read-only"],
            env=env,
            cwd=str(ROOT),
        )
        return stdio_client(params), ClientSession

    async def test_sdk_initialize_list_and_camera_info(self):
        from mcp import ClientSession

        stdio, _ = await self._session()
        async with stdio as (read, write):
            async with ClientSession(read, write) as session:
                init = await session.initialize()
                # mcp 1.x exposes camelCase fields, 2.x snake_case.
                version = getattr(init, "protocol_version", None) or getattr(init, "protocolVersion", None)
                self.assertIn(version, {"2025-11-25", "2025-06-18"})
                names = set()
                cursor = None
                while True:
                    tools = await _list_tools(session, cursor)
                    names.update(t.name for t in tools.tools)
                    cursor = getattr(tools, "next_cursor", None) or getattr(tools, "nextCursor", None)
                    if not cursor:
                        break
                self.assertIn("camera_info", names)
                result = await session.call_tool("camera_info", {})
                text = ""
                for block in result.content:
                    text += getattr(block, "text", "") or ""
                self.assertIn("5D4", text)


if __name__ == "__main__":
    unittest.main()
