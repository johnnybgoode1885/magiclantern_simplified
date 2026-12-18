# Threat model

USB is a physical access boundary, not authentication.

## Assets

- Card media and ML settings.
- Camera availability (Live View, recording, thermal/power limits).
- Operator trust in tool results (no invented success).

## Actors

- Local operator (trusted for grants and RawUSB/GUI).
- LLM / MCP client (untrusted; cannot authorize itself).
- Hostile USB host on the same cable (out of scope for confidentiality).

## Controls

- Default profile is read-only; firmware starts locked on every boot.
- Privileged writes require the MCP USB writes menu unlock and a host-injected HMAC grant.
- Host approval is outside model control (`CAMERA_MCP_APPROVE` is test-only with `CAMERA_MCP_TEST`).
- Artifact access uses opaque IDs in a restricted local store.
- Protected paths include `autoexec.bin`, `ML/MODULES`, `ML/SETTINGS`, `ML/MCP` and `.FIR` files.
- Development grants use HMAC-SHA-256 with a local development key (weaker than enrolled pairing).
- Register/execute and firmware RAM region tools stay `UNSUPPORTED` until allowlisted.
- MCP stdio and optional `--listen` TCP are local-only; no public network listener by default.
- RawUSB GUI and MCP USB must not share the PTP interface concurrently.

## Non-goals

- USB confidentiality or MITM resistance.
- Remote wake from full power-off.
- Guaranteeing recording formats the port does not support.
