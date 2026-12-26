# Threat model

USB is a physical access boundary, not authentication.

## Assets

- Card media and ML settings.
- Camera availability (Live View, recording, thermal/power limits).
- Operator trust in tool results (no invented success).

## Actors

- Local operator (trusted for grants and RawUSB/GUI).
- MCP client (untrusted; cannot authorize itself).
- Hostile USB host on the same cable (out of scope for confidentiality).

## Controls

- Default profile is read-only. The `MCP USB writes` menu profile is an operator choice saved with the ML settings, so it stays in force across sessions and restarts until set back to OFF. MCP tools cannot change it: the ML settings tools only accept an allowlist of five keys and `ML/SETTINGS` is a protected path. Lease expiry still drops grants, nonces and owned resources.
- Privileged writes require the MCP USB writes menu unlock and a host-injected HMAC grant. With the saved `MCP confirm each` menu option ON (default), profile 2+ calls and overwrites also need `MCP confirm next` armed by hand for each call; OFF is an operator choice that leaves host approval and the grant as the only checks.
- Grant expiry uses the camera wall clock from HELLO `camera_unix_time` (RTC calendar as unix seconds) plus host monotonic elapsed since HELLO, not a frozen HELLO snapshot and not host UTC alone. A camera clock set to local civil time still works as long as host and firmware agree on that advancing value.
- Host approval is outside model control (`CAMERA_MCP_APPROVE` is test-only with `CAMERA_MCP_TEST`).
- Artifact access uses opaque IDs in a restricted local store.
- Protected paths include `autoexec.bin`, `ML/MODULES`, `ML/SETTINGS`, `ML/MCP` and `.FIR` files.
- Grants use HMAC-SHA-256 with an operator-provisioned 32-byte key. Firmware reads it once on module load. Missing, unreadable, all-zero or incorrectly sized files disable grant verification. The simulator generates a fresh key on startup.
- Update packages are accepted only when the trailing HMAC-SHA-256 matches that same grant key. The camera does not verify Ed25519. A matching HMAC proves possession of the enrolled key, not a separate publisher identity.
- A package names the running build and the current camera start, and works once. A package from an earlier start, or no newer than the last one used, is refused. Commit loads the package into memory, checks signature, hashes and approved plan again, and passes those same bytes to `rawusb.mo`, which does all the writing. Without `rawusb.mo` nothing is installed.
- Loading a test probe needs the `debug-ram` profile, a grant and approval. `rawusb.mo` stages the probe on the card, checks it, then lets the module loader read that file. The loader's own read is not checked again.
- `python3 -m camera_mcp.package` signs packages. It reads the key from `CAMERA_MCP_GRANT_KEY_FILE`, and only the operator runs it.
- Register/execute and firmware RAM region tools stay `UNSUPPORTED` until allowlisted.
- MCP stdio and optional `--listen` TCP are local-only; no public network listener by default.
- RawUSB GUI and MCP USB must not share the PTP interface concurrently.
- Firmware keeps a 32-record audit ring (`diag_logs`) with time, tool, outcome and profile. Host keeps a 256-record ring; optional `CAMERA_MCP_AUDIT` is a bounded JSONL file. Logs omit arguments, RAW bytes and secrets.

## Provision a camera for grants

1. On the trusted operator host, choose a private directory outside the repository and the MCP artifact store. In that directory run `(umask 077 && python3 -c 'from pathlib import Path; import secrets; Path("MCP.KEY").open("xb").write(secrets.token_bytes(32))')`. This creates a new binary key and refuses to overwrite an existing file.
2. With the camera off, use a card reader to copy the file to `ML/SETTINGS/MCP.KEY` on the SD card. Use a separate key per camera. Treat the card and any backups as credentials. Other software with direct card access can read the file.
3. Set `CAMERA_MCP_GRANT_KEY_FILE` in the operator host environment to the absolute path of the matching private file. Start the camera and the MCP server. The existing local write profile and operation confirmation still apply.
4. To rotate the key, replace both copies using the same offline procedure and restart the camera. To revoke it, remove the SD copy while the camera is off. Read-only use requires no key.

## Non-goals

- USB confidentiality or MITM resistance.
- Remote wake from full power-off.
- Guaranteeing recording formats the port does not support.
