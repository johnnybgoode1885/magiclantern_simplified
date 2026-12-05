crop_exp
========

:Author: Magic Lantern contributors
:License: GPL
:Summary: 5D4 1.3.3 sensor window shift test (step 1, RAM only)

Debug / Arm shift test patches Canon's RAM copy of the 4K CMOS
register table so the 4K image window moves 192 sensor px left at the
same size. Toggle 4K -> 1080p -> 4K to apply. Debug / Restore writes the
saved original words back. RAM only; a power cycle also restores.
Writes CXnnn.LOG files with before/after values and a snapshot.
