# Camera MCP design notes

This implementation follows the 5D4 Magic Lantern MCP design.

## Architecture

- External MCP clients speak stdio JSON-RPC `2025-11-25` to `camera-mcp`.
- The host bridge owns USB/PTP and translates MCP calls into the native profile.
- The camera owns the tool registry, policy, jobs, handles and execution.
- Default operator profile is read-only. Firmware writes stay locked until the local menu unlock.
- Binary payloads use PTP data phases. Artifact bytes stay on the host store.

## Native profile

JSON-RPC 2.0 methods: `ping`, `tools/list`, `tools/call`.
Vendor opcode `0xA1EC`. Subcommands: HELLO, SUBMIT, FETCH, ACK, BULK_WRITE, BULK_READ, POLL_EVENTS, CANCEL, GOODBYE.
FETCH and POLL_EVENTS return a 24-byte little-endian `MLMP` frame.

## Policy

- Profile 0 reads do not require unlock.
- Mutations require a host-injected `op_id`.
- Profile 2 and above require an HMAC grant bound to boot, lease, op_id, tool, argument digest, challenge and profile.
- The operator provisions a camera-specific grant key on the SD card and trusted host. See [Security](SECURITY.md).
- Destructive replace/overwrite is treated as profile 2 on the host.

## Limits

JSON 16 KiB, assembled 64 KiB, nest 16, tokens 1024, slots 4, jobs 8, handles 8, events 64, page 32, bulk 64 KiB, owned RAM 64 KiB / 256 KiB.

## Unavailable capabilities

Tools without a validated 5D4 primitive return `UNSUPPORTED` or `PHYSICAL_ACTION_REQUIRED`. Hardware gates H01–H15 remain unrun until camera sessions are executed.

See `PORTING.md` for open engineering questions.
