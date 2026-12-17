# Operator usage

Build the simulator and module:

```sh
python3 tools/camera_mcp/protocol/generate.py
make -C modules/mcp_usb/tests test
make -C modules/mcp_usb build/module_complete
make -C modules/mcphello build/module_complete
```

Run the host adapter against the fake camera:

```sh
python3 tools/camera_mcp/camera-mcp --backend fake --profile read-only
```

Standard MCP client config:

```json
{
  "mcpServers": {
    "camera": {
      "command": "python3",
      "args": ["tools/camera_mcp/camera-mcp", "--device", "<serial>", "--profile", "read-only", "--backend", "usb"]
    }
  }
}
```

The USB command is implemented. It is not hardware-validated by this document.
No root execution is required.
