# Threat model

USB is a physical access boundary, not authentication.

- Default profile is read-only.
- Firmware starts locked on every boot.
- Privileged writes require the MCP USB writes menu item and a host-injected grant.
- The model cannot authorize itself.
- Host approval is outside model control.
- Artifact access uses opaque IDs in a restricted local store.
- Protected paths include `autoexec.bin`, `ML/MODULES`, `ML/SETTINGS`, `ML/MCP` and `.FIR` files.
- Development grants use HMAC-SHA-256 with a local development key. This is weaker than enrolled pairing because device key storage is unverified.
- No network listener is opened.
- Authentication does not provide USB confidentiality.
