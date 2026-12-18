# Recovery

All MCP service state is RAM-only except explicit file writes performed by approved tools.

1. Unplug USB.
2. Restart the camera to drop the module, PTP handler, worker task and RAM allocations.
3. If an update was interrupted, restore the previous card files with a card reader. An interrupted ordinary file replacement is recorded under `X:/MCPJRN`. On the next module start, and before the next replacement, a complete record (`target` and backup path, each NUL-terminated) is renamed back onto a missing target. A record that does not contain both terminators is left on the card and is not applied. An older single-file journal that names only the target restores `X:/MCPSTG/BAK`. A pass keeps walking the directory, so a record that stays on the card does not hide a later one. One pass examines at most 128 entries. Generic file tools cannot delete `/MCPJRN` or `/MCPSTG`.
4. Keep one known-good `autoexec.bin` and `ML/MODULES` backup.
5. Do not cut power during unsupported writes on valuable media.

6. If PTP is stuck after an unclean host exit, unplug USB, power-cycle the camera, and ensure only one host claims the interface (MCP bridge **or** RawUSB GUI, never both).

Automatic boot rollback is not advertised. There is no independent recovery bootstrap.
