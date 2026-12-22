# Recovery

All MCP service state is RAM-only except explicit file writes performed by approved tools.

1. Unplug USB.
2. Restart the camera to drop the module, PTP handler, worker task and RAM allocations.
3. If an update was interrupted, restore the previous card files with a card reader. Update backups and the two journal copies live under `X:/MCPUPD`. On the next module start, a journal left in `PREPARED` is cleared because no target has been replaced yet. A journal left in `COMMITTING`, `ROLLING_BACK` or `RECOVERY_REQUIRED` leaves a live file alone when it already matches the recorded pre-image hash, and otherwise restores a backup only when that backup still matches the recorded pre-image hash. A journal from the previous writer has no pre-image hash, so recovery stays `RECOVERY_REQUIRED` and does not copy that backup. A missing pre-image hash is accepted only when the live file still matches its backup, or when no backup exists yet and the live file is still present. A journal that is present but cannot be loaded also stays `RECOVERY_REQUIRED`. The live file is replaced only after a verified temporary copy exists. If a restore fails, status reports `RECOVERY_REQUIRED` and the next module start tries again. Boot confirmation is refused until the recorded boot id changes. An interrupted ordinary file replacement is recorded under `X:/MCPJRN`. On the next module start, and before the next replacement, a complete record (`target` and backup path, each NUL-terminated) is renamed back onto a missing target. A record that does not contain both terminators is left on the card and is not applied. An older single-file journal that names only the target restores `X:/MCPSTG/BAK`. A pass keeps walking the directory, so a record that stays on the card does not hide a later one. One pass examines at most 128 entries. Generic file tools cannot delete `/MCPJRN`, `/MCPSTG` or `/MCPUPD`.
4. Keep one known-good `autoexec.bin` and `ML/MODULES` backup.
5. Do not cut power during unsupported writes on valuable media.

6. If PTP is stuck after an unclean host exit, unplug USB, power-cycle the camera, and ensure only one host claims the interface (MCP bridge **or** RawUSB GUI, never both).
7. `movie_format` is a Canon property and survives restarts. If a change returned `OUTCOME_UNKNOWN` and later changes keep returning `BUSY`, Canon's setter cache differs from the delivered mode. Read `movie_format`, then pick the wanted size in the Canon menu (Movie rec. size), or restart the camera, and read it again.

Automatic boot rollback is not advertised. There is no independent recovery bootstrap.
