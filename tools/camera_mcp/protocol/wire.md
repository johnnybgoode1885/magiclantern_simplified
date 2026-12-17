# ML MCP wire protocol v1

Vendor opcode: `0xA1EC` (`ML_MCP_OPCODE`). Selected because 5D4.133 already uses
`0xA1E8` (legacy ML), `0xA1E9` (rawusb), `0xA1EA` (usbstor), `0xA1EB` (usbbnch)
and `0xA1ED` (usbraw4). Registration uses `ptp_5d4_add_operation`.

All numeric binary fields are little-endian. PTP command parameters are uint32.
One transaction has one data direction.

| Subcommand (P1) | P2..P5 | Data | Purpose |
|---|---|---|---|
| 0 HELLO | major, minor, 0, 0 | IN | Identity, limits, lease |
| 1 SUBMIT | request_id, nbytes, flags, 0 | OUT | Queue one JSON-RPC message |
| 2 FETCH | request_id, offset, max_bytes, 0 | IN | Framed response page |
| 3 ACK | request_id, 0, 0, 0 | none | Release completed slot |
| 4 BULK_WRITE | handle, offset_lo, offset_hi, length | OUT | Write chunk |
| 5 BULK_READ | handle, offset_lo, offset_hi, length | IN | Read chunk |
| 6 POLL_EVENTS | cursor, max_events, 0, 0 | IN | Event batch. `cursor` is the last delivered sequence number; `0` reads the retained window. The returned `cursor` is the last sequence in that page. `overflow` is true when a sequence was dropped before this cursor. |
| 7 CANCEL | request_id, 0, 0, 0 | none | Cooperative cancel |
| 8 GOODBYE | 0, 0, 0, 0 | none | Release lease |

FETCH/POLL_EVENTS payload:

```
magic[4] = MLMP
u16 major
u16 minor
u32 state        # 0 pending, 1 complete, 2 error
u32 total_len
u32 offset
u32 payload_len
payload bytes
```

HELLO returns bounded JSON in a single IN data phase.

SUBMIT success means the request was queued, not that the camera operation succeeded.
The host retrieves the JSON-RPC result with FETCH, then ACK.
