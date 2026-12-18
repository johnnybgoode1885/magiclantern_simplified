RAM only during survey. The bridge temporarily stages the module on card for reload.
5D4.133 idle 4K25 movie Live View, ML RAW on, format 0. No MOV, encoder or shutter command.
From the 5d4_133 research tree run
.venv-usb/bin/python -B handoff/jp-unpack-2026-12-17-mem/run_connected.py jp-unpack-mem
Expect geometry, pack and address change counts for channels 8/21/42/12 around one
balanced request. Witness is elapsed ms, callbacks, valid fingerprints and changes
between consecutive valid samples. All zero means skipped. No proof of DMA ownership.
Request released on return. Restart removes temporary RAM code. Never auto-retry.
One LV pause and resume for preview or parked 4K geometry after requesting packed RAW.
Test Canon lv_unpack_raw 1 during request, restore 0. If format changes, page 4 is flag, address, geometry, zero.
