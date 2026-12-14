aflogger
========

:Author: Magic Lantern contributors
:License: GPL
:Summary: AF and lens property event recorder for 5D4 1.3.3

Enable Debug / AF event log to save raw property payloads to
ML/LOGS/AF*.CSV. Turn it off before removing the card.
Logging starts disabled. No Canon property writes are performed.

Adapted from Hydrogen aflogger. Uses bounded buffering and excludes
the denied AF-area property and DIGIC 8 lens data. Camera validation
is pending. See `the event study <../../doc/research/af-events.rst>`_ for limits.
