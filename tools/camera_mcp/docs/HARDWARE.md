# Hardware validation report

This file defines the hardware gates and how to run them. Body results are
recorded privately, outside this repository.

Simulator and host tests are **not** hardware evidence. Do not mark a gate `pass` from `ci.sh` alone.

## Known limits

| ID | Status | Notes |
|---|---|---|
| H12 | blocked | host tests cover signed staging, mismatch rejection, commit and rollback; the body run still needs sacrificial media |
| H02, H09, H10, H13, H14 | pass | one body run each on 5D4 1.3.3; H13 covers keep-awake, restart finalization and the UNSUPPORTED standby/wake replies |
| H03 | partial | passed on the SD card; the CF slot was empty, so the second medium is untested |
| H04 | pass | historical pass for the previous allowlist only. Separate 5D4.133 runs confirmed all 12 new setters and restoration, including AI Focus to One Shot and back with the lens on AF |
| H06 | pass | single photo and burst confirmed by the saved file and card space; `photo_bracket` stays unavailable |
| H08 | partial | snapshot and stream steps passed in movie mode at 25 fps; Live View JPEG is unmapped in other modes |
| H15 | partial | read-only 600 s soak passed on a body; the capture soak (`--soak-capture N`) and the normal-camera check are open |
| H07 | blocked | body `video_start` did not begin recording; this port leaves `CONFIG_MOVIE` unset, so ML `movie_start` is a no-op |
| H05 | partial | automated mode and Live View steps passed; the physical photo/video switch flip is still open |
| H11 | pass | a persisted ML setting survived reboot and was restored; settings import stays unavailable |
| H01 | open | needs an LCD check |

Run the gates on a body and keep the JSON with the private record. Prefer writing a JSON snapshot with:

```sh
python3 tools/camera_mcp/hw_gates.py --json /tmp/mcp-hw-gates.json
# after mcpusb loaded and USB claimed:
python3 tools/camera_mcp/hw_gates.py --try-hello --json /tmp/mcp-hw-gates.json
# --try-hello only proves one camera_info over USB; H02 still needs 100 reconnects
```

`gate_runner.py` scripts H03–H11 and H13–H15. Run it from an operator terminal
so the `/dev/tty` approval prompts work. Unlock the matching profile in the
on-camera MCP USB menu and set `CAMERA_MCP_GRANT_KEY_FILE` first. Each gate
uses the lowest profile that covers it. `MCP USB writes` cycles OFF, WRITE,
DELETE, MAINT and RAM; pick the value shown:

- read-only (OFF): H10, H14 (its destructive refusals use a second session), H15
- control (WRITE): H04–H08
- destructive (DELETE): H03, H11, H13
- debug-ram (RAM): H09

`MCP USB writes` is saved with the ML settings and stays in force across
sessions and restarts; set it back to OFF when done. Older builds started each
boot at OFF and relocked writes 60 s after a session went idle while the menu
still showed the old value; select the item again on those builds.

With `MCP confirm each` ON (default), every profile 2+ call and every
overwrite also needs `MCP confirm next` armed by hand on the camera. When the
camera refuses a call for that reason the runner prints "Arm 'MCP confirm
next'…"; arm it, press Enter and approve the retry. One arm covers one
successful call. `MCP confirm each` OFF drops the per-call press; host approval
and the signed grant still apply. Both menu values are saved, and HELLO reports
`profile` and `confirm_each`.

Each gate restores what it changes:

- H03 creates and then removes `/MCPGATE/<run>` on the chosen volume.
- H04 restores every Canon setting it changes.
- H11 changes `card.test`, restores `module.autoload` after the restart-required
  check, and writes a state file. Check the persisted `card.test` value
  after a reboot with `--h11-verify --h11-state FILE`.

A gate reports `pass`, `fail`, `blocked` (an advertised prerequisite is
UNSUPPORTED, for example H08 JPEG), or `pending-reboot`. Steps the runner
cannot observe are listed under `manual`. `--backend fake` runs the same steps
in CI; its results are labelled `fake-…` and are not hardware evidence.

```sh
python3 tools/camera_mcp/gate_runner.py --backend usb --path BUS:ADDR --gates H10,H14 --json /tmp/mcp-gates.json
python3 tools/camera_mcp/gate_runner.py --backend usb --path BUS:ADDR --gates H03,H04,H09,H11 --volume sd --json /tmp/mcp-gates-rw.json
python3 tools/camera_mcp/gate_runner.py --backend usb --path BUS:ADDR --gates H11 --h11-verify --h11-state /tmp/mcp-h11.json
python3 tools/camera_mcp/gate_runner.py --backend usb --path BUS:ADDR --gates H15 --soak-seconds 3600 --json /tmp/mcp-soak.json
```

`--movie-format VALUE` changes only `movie_format` (control profile), reads it
back and restores the original. It runs in stills mode with Live View off, or
in movie mode with Live View running; stills Live View is refused.

```sh
python3 tools/camera_mcp/gate_runner.py --backend usb --path BUS:ADDR --movie-format fhd-25-all-i --json /tmp/mcp-movie.json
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
2. Load `mcpusb.mo` with `MCP USB writes` OFF. Confirm the camera boots and stock PTP still works (gphoto/EOS Utility briefly, then quit).
3. Run H01 notes, then H02 HELLO with `camera-mcp --backend usb --profile read-only`.
4. Proceed to H03+ only with writes unlocked from the MCP USB menu and host grants.
5. Never cut power during H12 on valuable media. Prefer sacrificial media for update tests.
6. Close RawUSB GUI / other PTP owners before MCP USB claims the interface.

## Recording a pass

For each gate that passes on a body, keep in a private evidence folder:

- conditions (FW, ML build, modules, card types)
- command transcript / JSON from `hw_gates.py`
- ROM/hash or build identity from HELLO
- failures and limits
