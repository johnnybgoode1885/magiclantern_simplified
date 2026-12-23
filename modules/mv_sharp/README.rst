Movie sharpening
================

:Author: 5D4 port contributors
:License: GPL-2.0-or-later
:Summary: Turns off Canon's sharpening in movies

5D Mark IV 1.3.3. Adds Movie > Sharpening.

* Canon: stock behavior. The Picture Style sets the sharpening.
* Off: no Canon sharpening, whatever the Picture Style and its
  Sharpness setting are. The lowest Picture Style setting still
  sharpens a little. Off does not.

Off covers video recorded by Canon. RAW video is not sharpened by
Canon and does not change. Photo mode keeps Canon sharpening. Photos
taken while the camera is in movie mode may lose it too.

A change applies the next time Live View starts. The menu shows
whether the running picture already uses it. Nothing is changed
during recording. The setting is remembered. Camera memory is only
changed until restart, and unloading the module restores Canon's values.
If the camera data does not match 1.3.3 exactly, nothing is written.
