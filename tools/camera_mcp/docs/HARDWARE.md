# Hardware validation report

Status: **not run on camera hardware.** Last check via `python3 tools/camera_mcp/hw_gates.py --check`.

Simulator and host tests are **not** hardware evidence. Do not mark a gate `pass` from `ci.sh` alone.

## Current results

| ID | Result | Notes |
|---|---|---|
| H01 | blocked | service-off baseline not executed |
| H02 | blocked | native HELLO on selected camera not executed (host sim has 100-cycle reconnect stress in `tests/test_reconnect_stress.py`; not a HW pass) |
| H03 | blocked | media CRUD not executed on camera |
| H04 | blocked | Canon property set/readback not executed |
| H05 | blocked | mode/LV confirmation not executed |
| H06 | blocked | photo capture not executed |
| H07 | blocked | video start/stop not executed |
| H08 | blocked | preview path unverified |
| H09 | blocked | owned RAM CRUD not executed on camera |
| H10 | blocked | sensor sampling not executed on camera |
| H11 | blocked | ML settings persistence not executed |
| H12 | blocked | `ml_update_commit` / rollback unimplemented (not only absent camera) |
| H13 | blocked | `power_standby`/`wake` return UNSUPPORTED; keep-awake unrun on body |
| H14 | blocked | host/sim lock+grant tests exist; body unattached |
| H15 | blocked | soak test not executed |

Update this table only from a body run. Prefer writing a JSON snapshot with:

```sh
python3 tools/camera_mcp/hw_gates.py --json /tmp/mcp-hw-gates.json
# after mcphello/mcpusb loaded and USB claimed:
python3 tools/camera_mcp/hw_gates.py --try-hello --json /tmp/mcp-hw-gates.json
```

## Gate definitions (normative)

Copied from the design for operator convenience:

| ID | Requirement |
|---|---|
| H01 | Baseline Canon and existing ML functions work with service off; USB enumeration and stock PTP unchanged. |
| H02 | Native HELLO and read-only tools/list/call on selected camera; 100 reconnect cycles without lockup or leaked handles. |
| H03 | Full ordinary-file CRUD on both present media types; verified hashes; append/patch/truncate/move/delete; interruption preserves original or documented recovery. |
| H04 | Each advertised Canon property changed/read back; unsupported values rejected; user changes and batch failures handled. |
| H05 | Photo/video mode and LV on/off confirmed; physical switch conflict correctly reported. No fabricated success. |
| H06 | Single photo, burst/bracket if advertised, file completion and integrity; lost acknowledgment must not duplicate capture. |
| H07 | Canon video start/stop/finalized clip; ML RAW only if advertised. |
| H08 | LV JPEG snapshot/stream with measured latency and no stale-handle access. |
| H09 | Owned RAM alloc/read/write/resize/zero/free verified; stale/OOB/forbidden rejected. |
| H10 | Sensor values have units/provenance; unavailable channels explicitly null. |
| H11 | ML settings change/save/reboot/readback; restart-required flags accurate. |
| H12 | Signed compatible update staging/verification/commit on sacrificial media; mismatch rejected. |
| H13 | Keep-awake expiry restores prior state; restart finalization; unsupported standby/wake reported. |
| H14 | All write/admin/debug blocked in read-only; expired/replayed grants denied; protected paths cannot be bypassed. |
| H15 | Soak with mixed read/capture/bulk; no leaks, queue growth, unexplained stalls or normal-camera regression. |

## Bring-up order

1. Card with known-good `autoexec.bin` + modules. Keep a spare card backup.
2. Load **`mcphello.mo` only**. Confirm camera boots and stock PTP still works (gphoto/EOS Utility briefly, then quit).
3. Run H01 notes, then H02 HELLO with `camera-mcp --backend usb --profile read-only`.
4. Replace/add `mcpusb.mo`. Re-run H02. Proceed to H03+ only with writes unlocked from the MCP USB menu and host grants.
5. Never cut power during H12 on valuable media. Prefer sacrificial media for update tests.
6. Close RawUSB GUI / other PTP owners before MCP USB claims the interface.

## Recording a pass

For each gate that passes on a body, append under `~/5d4_133/docs/evidence/YYYY-MM-DD-mcp-hw/`:

- conditions (FW, ML build, modules, card types)
- command transcript / JSON from `hw_gates.py`
- ROM/hash or build identity from HELLO
- failures and limits
- update this table and `docs/knowledge/records.tsv`
