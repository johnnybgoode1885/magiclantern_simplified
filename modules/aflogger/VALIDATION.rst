aflogger
========

:Author: Magic Lantern contributors
:License: GPL
:Summary: Read-only AF and lens property event recorder for 5D4 1.3.3

Adapted from magiclantern_hydrogen aflogger at d822a3484. This 5D4
backend records raw property payloads to CSV so their lengths and event
rates can be checked before implementing interpreted AFLG output.

Load the module, then enable Debug / AF event log. Exercise half-press,
Live View autofocus, aperture and lens stabilization; turn logging off
before retrieving ML/LOGS/AF*.CSV. Logging starts disabled on every load.
No Canon property writes are performed. Creating a log writes the card.

The property callback copies at most 32 bytes into a 128-entry ring;
normal ShootTask callbacks drain at most 16 events per pass. The log
retains the full observed payload length and a copied-byte count.
Overflow drops new events and reports the count in the menu and footer.
Tick timestamps are 32-bit microseconds and wrap after about 72 minutes.

AF-area registration (PROP_LV_AFFRAME) and DIGIC 8 dynamic-lens decoding
are excluded. These events do not prove Dual Pixel samples, focus
position, EF bus visibility or synchronized frame metadata. CSV is not
AFLG and this module does not attach blocks to the current 5D4 writer.

Validation: ARM module build required. Physical event delivery, payloads,
load under recording, and card writes still require camera validation.
