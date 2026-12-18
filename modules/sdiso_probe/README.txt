RAM only for the settings probe. The ML loader creates and removes ML/MODULES/rawprobe.tmp.
The user manually writes three five-second takes and logs on B. No automatic start.
Use on 5D4 1.3.3 with the verified recorder in idle Canon movie FHD25 LV, PTP, no menus.
Run run_connected.py prepare with a new results directory from workspace root.
Expect stage 1 then 2. Unplug, record each take manually and wait for drain.
Reconnect without restarting and run restore with the same directory. Expect stage 4.
Do not reload any probe between prepare and restore. If interrupted compare original.json
against settings[] in body.c before another start. Restart unloads the RAM probe.
