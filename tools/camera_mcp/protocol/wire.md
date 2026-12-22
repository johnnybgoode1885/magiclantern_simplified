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

HELLO returns bounded JSON in a single IN data phase. Besides identity, lease,
challenge, clock, `limits` and `features`, it reports the on-camera menu state:
`writes_unlocked`, `profile` (0 when locked) and `confirm_each`. Hosts must
treat missing `profile`/`confirm_each` (older firmware) as unknown.

SUBMIT success means the request was queued, not that the camera operation succeeded.
The host retrieves the JSON-RPC result with FETCH, then ACK.

## Resource limits (initial)

| Limit | Value |
|---|---|
| JSON request / response page | 16 KiB; assembled response 64 KiB |
| JSON nesting / tokens | 16 / 1024 |
| Active request slots / jobs | 2 / 8 |
| Active bulk handles | 8 |
| Bulk chunk | 64 KiB |
| Event ring | 64 records; overflow flag |
| Directory / registry page | 32 entries |
| Owned RAM | 64 KiB individual, 256 KiB aggregate |
| Lease idle timeout | 60 s |

## Retry and idempotency

Mutations require host `op_id`. Identical retry with the same canonical digest returns the cached result; a reused nonce with different input is a conflict. The cache holds the last 32 mutations of the lease; a new mutation drops the oldest entry, so hosts retry only recent operations. Transport retry is allowed only when the outcome is known or the operation is safely replayable. After reboot or detach, handles expire. Ambiguous capture, delete, restart or commit must be reconciled from status, never blindly repeated (`OUTCOME_UNKNOWN`).

File etags are opaque and weak: size, mtime, path, and the first and last 256 bytes. Directory etags mix one paged listing of immediate children. High-integrity replacement uses `sha256`, not a full-file etag read. USB connect retries once after clearing halted bulk endpoints.
