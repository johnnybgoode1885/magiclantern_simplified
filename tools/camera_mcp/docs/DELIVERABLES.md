# Design deliverables audit (2026-12-18)

Against `~/5d4_133/5d4_magic_lantern_mcp_design.md` required artifacts:

| Artifact | Evidence | Grade |
|---|---|---|
| Native ML module | `modules/mcp_usb/` | host/sim |
| Target bindings | `platform_ml.c`, 5D4.133 stubs via ML | host/sim |
| Host MCP bridge | `tools/camera_mcp/camera-mcp` | host tested |
| Versioned wire spec | `protocol/wire.md` | done |
| Tool schemas | `protocol/tools.schema.json` (120 tools) | done |
| Fake camera backend | `platform_host.c` + `mcp_sim` | host tested |
| Test vectors | `protocol/test_vectors/` | done |
| CI tests | `tools/camera_mcp/ci.sh` | green |
| udev/install | `udev/70-5d4-mcp.rules`, `docs/INSTALL.md` | done |
| Hardware validation | `docs/HARDWARE.md` + `hw_gates.py` H01–H15 | partial: see HARDWARE.md; H02, H04, H06, H09, H10, H13, H14 pass; H03 pass on SD only; H08 and H15 partial; H01, H05, H07, H11 open; H12 unsupported |
| Threat model | `docs/SECURITY.md` | done |
| Recovery | `docs/RECOVERY.md` | done |
| Operator usage | `docs/USAGE.md` + Qt `camera-gui` (RawUSB default) | done |
| Unavailable honesty | `docs/CAPABILITIES.md` / `FEATURES.md` | done |
| Review cycles | adversarial passes through review#16 plus a slow `fs_list` follow-up; #12 fixed schema property prefix match (`size` vs `size_bytes`), patch ranges via `json_parse_object` (no string-embedded key false hits), H12 gate notes distinguish software UNSUPPORTED; adversarial follow-up fail-closed empty etag, int64 revision, nested arrays, string buffers, abort id, list filters, handle reclaim; #13 fail-closed `_mcp` envelope, per-call profile, grant type errors, tools/list limit, protected `/ML` and recursive-delete descendants; #14 volume-root delete join, path-tagged `fs_list` cursors, 64-char artifact IDs, `fs_read.length` 256, USB serial fail-closed; host schema check and H02 `camera_info` probe | software only |
| Contract follow-up | little-endian golden vectors, clang ASan/UBSan in CI, official MCP SDK client test, bounded audit logs, wire limits/retry text | software only |

Goal is **not complete** until the open gates in HARDWARE.md run on a body (or each gate is explicitly waived by the operator with a recorded reason). H12 stays unsupported until a signed package format exists.

**Zip enablement.** Do not add `mcpusb` to `ENABLED_MODULES` or commit them into the standard 5D4 zip until a milestone: host `ci.sh` green and H01–H02 HELLO proven on hardware (or John waives that in writing). Opt-in card copies remain fine before then.

Also software-blocked even with a body: **H12** (`ml_update_commit` / rollback unimplemented). **H05** mode set remains physical-only on the body (`PHYSICAL_ACTION_REQUIRED`); host fake toggles mode for simulator tests only.