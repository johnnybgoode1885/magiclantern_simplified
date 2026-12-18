# Design deliverables audit (2026-12-18)

Against `~/5d4_133/5d4_magic_lantern_mcp_design.md` required artifacts:

| Artifact | Evidence | Grade |
|---|---|---|
| Native ML module | `modules/mcp_usb/` + `mcphello` probe | host/sim |
| Target bindings | `platform_ml.c`, 5D4.133 stubs via ML | host/sim |
| Host MCP bridge | `tools/camera_mcp/camera-mcp` | host tested |
| Versioned wire spec | `protocol/wire.md` | done |
| Tool schemas | `protocol/tools.schema.json` (120 tools) | done |
| Fake camera backend | `platform_host.c` + `mcp_sim` | host tested |
| Test vectors | `protocol/test_vectors/` | done |
| CI tests | `tools/camera_mcp/ci.sh` | green |
| udev/install | `udev/70-5d4-mcp.rules`, `docs/INSTALL.md` | done |
| Hardware validation | `docs/HARDWARE.md` + `hw_gates.py` H01–H15 | **blocked** (no Canon USB) |
| Threat model | `docs/SECURITY.md` | done |
| Recovery | `docs/RECOVERY.md` | done |
| Operator usage | `docs/USAGE.md` + Qt `camera-gui` (RawUSB default) | done |
| Unavailable honesty | `docs/CAPABILITIES.md` / `FEATURES.md` | done |
| Review cycles | five adversarial passes + HIGH/MEDIUM fixes (etag, video_stop, cancel, GUI device, photo unconfirmed, free_space_check, RAW prefer) | software only |

Goal is **not complete** until H01–H15 run on a body (or each gate is explicitly waived by the operator with recorded reason).

**Zip enablement.** Do not add `mcpusb` / `mcphello` to `ENABLED_MODULES` or commit them into the standard 5D4 zip until a milestone: host `ci.sh` green and H01–H02 HELLO proven on hardware (or John waives that in writing). Opt-in card copies remain fine before then.

Also software-blocked even with a body: **H12** (`ml_update_commit` / rollback unimplemented). **H05** mode set remains physical-only on the body (`PHYSICAL_ACTION_REQUIRED`); host fake toggles mode for simulator tests only.