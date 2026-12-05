crop_log
========

:Author: Magic Lantern contributors
:License: GPL
:Summary: Read-only LV sensor/TG register logger for 5D4 1.3.3

Debug / Log sensor regs writes one ML/LOGS/CRnnn.LOG per press while
Live View is active and Canon is not recording. Reads only: Canon RAM
state blocks, the engio shadow copy of D0006xxx/D0007xxx, EDMAC sizes
and bounded property tables (CMOS/IFE/mode). No camera register,
property or memory writes; the only write is the log file.
