DPRAW command trace
===================

:Author: Magic Lantern contributors
:License: GPL
:Summary: Record 5D4 still CMOS and IFE command lists.

EOS 5D Mark IV 1.3.3 stills only. Observes Canon's synchronous CMOS and
IFE list submissions and completion through temporary RAM callbacks.
Arm in the Debug menu, take one still, then save the trace to ML/LOGS.

The remote interface can also trigger stills and restore settings.
Field trials require an untracked gain_private.h defining gain_iso100
and gain_iso200 as two verified four-word uint32_t arrays for this body.
Without it, the module rejects field requests. Rebuild from scratch after
changing or removing this input. The tests use synthetic values.
