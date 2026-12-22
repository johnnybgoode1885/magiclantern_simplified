5D4 MCP USB service
===================

Native Magic Lantern MCP service for Canon EOS 5D Mark IV firmware 1.3.3.

:License: GPL

:Summary: USB/PTP vendor opcode 0xA1EC, JSON-RPC tools, read-only by default.

Enable ``mcpusb.mo`` after a normal ML boot. The camera remains usable
without a computer. Privileged operations stay locked until the MCP USB
writes menu item is turned ON. That menu value is saved with the ML
settings and stays in force across restarts until it is set back to OFF.

The host adapter is ``tools/camera_mcp``. Hardware validation is not
claimed by loading this module.
