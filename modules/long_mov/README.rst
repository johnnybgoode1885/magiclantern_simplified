Long movies
===========

:Author: 5D4 port contributors
:License: GPL-2.0-or-later
:Summary: Removes the 29:59 limit from Canon movies

5D Mark IV 1.3.3. Adds Movie > Long movies.

* Canon 29:59: stock behavior.
* No limit: runs until you stop it or the card is full.

A new file starts every 29 minutes (or 10, or 1), the way Canon does it
at 4 GB on FAT32 cards, because the camera can only index a limited
number of frames per file. Join the files on a computer. If a new file
cannot be started, the movie stops normally.

For Canon movies, not RAW video. High frame rate still stops at 7:29.
Canon's temperature warning and shutdown are not changed.
Only camera memory is changed, and only until restart.
