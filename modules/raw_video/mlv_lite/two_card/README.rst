4K RAW on two cards
===================

:Author: johnnybgoode1885
:License: GPL
:Summary: 2304x1296 14-bit RAW video at 25p on CF and SD together, 5D Mark IV 1.3.3
:Forum: none

Experimental, disabled by default. Set Canon 4K 25p, RAW-only photo quality
and Movie Servo AF off. Turn off the regular RAW recorder and RAW overlays.
In mlv_lite select Movie > Two-card RAW. The 4K setting selects the input mode.
Output is silent 2304x1296 RAW14 at 25p. REC starts and stops the take.
Wait for saving to finish before switching modes or removing either card.
Both cards are required. Collect the matching S*.MLV and .Mxx parts from
both RAW4K directories. Use join.py PART... -o NEW.MLV with NumPy to
produce a new file in frame order. Preserve all originals.
