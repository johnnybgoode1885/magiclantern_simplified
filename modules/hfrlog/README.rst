hfrlog
======

:Summary: Read-only RAM logger for 5D4 HFR recording (sensor/TG state)
:Author: 5D4 port

Arm from Debug -> HFR log (arm). Writes ML/LOGS/HFnnn.LOG: one in standby,
two while Canon records. RAM reads only; no register or property writes.
