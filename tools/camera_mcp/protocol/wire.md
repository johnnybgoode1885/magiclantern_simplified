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

The camera allocates the request slots at HELLO and frees them at GOODBYE,
lease release or lease expiry. HELLO answers `PTP_RC_BUSY` (0x2019) without
opening a lease when that memory is unavailable; hosts retry later.

SUBMIT success means the request was queued, not that the camera operation succeeded.
The host retrieves the JSON-RPC result with FETCH, then ACK. Request ids must
increase within a lease; an id whose data phase failed may be resent.
The host waits up to 900 s for a pending FETCH so a capture can finish. If that
wait expires, the host sends CANCEL, waits for the slot to settle, and ACKs it.

## Resource limits (initial)

| Limit | Value |
|---|---|
| JSON request / response | 16 KiB |
| Tool result body | 8 KiB (sent as text and as `structuredContent`) |
| JSON nesting / tokens | 16 / 1024 |
| Active request slots / jobs | 2 / 8 |
| Active bulk handles | 8 |
| Bulk chunk | 64 KiB |
| Event ring | 64 records; overflow flag |
| Directory / registry page | 32 entries |
| Owned RAM | 64 KiB individual, 256 KiB aggregate |
| Lease idle timeout | 60 s |

Close file reads with `fs_transfer_close` when finished. When all eight
slots are occupied, a new handle can replace the least recently used file
read that has not started a bulk transfer or has reached EOF. A partial
download becomes eligible after 60 seconds without a delivered chunk.
Queued reads and replies awaiting collection keep their slots. Reopen
an evicted read with `fs_read` and the previous `expected_etag` before
resuming. RAM, upload and preview handles are never eviction candidates.

## Bounded reply details

Lists inside a reply never overflow it. When entries do not fit, the reply
keeps a count and sets a flag instead:

| Reply | Count | Flag |
|---|---|---|
| `fs_delete` recursive plan (`error.details`) | `step_count` | `steps_truncated` |
| `fs_delete` partial removal (`error.details`) | `removed_count` | `removed_truncated` |
| `fs_mkdir` with `parents` | | `created_truncated` |
| `photo_burst` / `photo_bracket` partial stop (`error.details`) | | `files_truncated`, with `files` null |
| `job_get` | | `result_truncated`, with `result` null |

When the job table is full, a new job replaces the oldest finished one
(including unconfirmed and partial jobs).

Entering playback drops cached Live View, stream and RAW frames, because
Canon's playback edits need its shoot memory empty. Only one RAW snapshot
is held at a time; a new `raw_snapshot` releases the previous one first.

## Retry and idempotency

Mutations require host `op_id`. Identical retry with the same canonical digest returns the cached result; a reused nonce with different input is a conflict. The cache holds the last 32 mutations of the lease; a new mutation drops the oldest entry, so hosts retry only recent operations. Grant counters must strictly increase within a lease. Transport retry is allowed only when the outcome is known or the operation is safely replayable. After reboot or detach, handles expire. Ambiguous capture, delete, restart or commit must be reconciled from status, never blindly repeated (`OUTCOME_UNKNOWN`).

File etags are opaque and weak: size, mtime, path, and the first and last 256 bytes. Directory etags mix one paged listing of immediate children. High-integrity replacement uses `sha256`, not a full-file etag read. USB connect retries once after clearing halted bulk endpoints.

## Update package

`ml_update_begin` stages one card file of at most 1 MiB. The staged bytes are an `MLPK1` container:

```
"MLPK1\n"
u32 manifest_len
manifest JSON
u32 payload_len
payload bytes
32-byte HMAC-SHA256
```

The HMAC covers every preceding byte and uses the enrolled grant key. `ml_update_begin` `manifest.total_bytes` is the container size. The package manifest `total_bytes` is the payload size. The manifest also carries `boot_id` of the running camera start and `created_ms` (13 digits), which must be newer than the last package used. Kinds: `module` holds `ML/MODULES/*.MO`; `core` holds `ML/MODULES/5D4_133.SYM` then `AUTOEXEC.BIN`; `bundle` is a core with modules between the two; `probe` holds only `ML/MODULES/RAWPROBE.MO`. Ed25519 signatures are not verified on the camera. Hardware install stays unrun until a sacrificial-media H12 pass.
