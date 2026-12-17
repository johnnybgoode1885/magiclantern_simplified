Film simulation
===============

:Author: 5D4 port contributors
:License: GPL-2.0-or-later
:Summary: Film looks and custom 3D LUTs for the internal LCD

5D Mark IV 1.3.3. Experimental 1x Photo LV and idle FHD 25p.
Photo LV requires the same LCD path and stock color as FHD.
Unverified on camera. Check Status if the look stays off.
Enable Overlay > Film simulation. Starts in monochrome.
Once visible, hold SET + dial or joystick L/R. Tap SET to compare.
Photo half-press requests original color. Use 1x in both modes.
Turn preview off before capture, recording, zoom or leaving Live View.
If restoration fails, restart before use. LCD experiment only.
Native color matrices approximate looks, including custom LUTs.
No split view or full 3D transform.

Minolta and Konica
------------------

Set Monochrome to OFF, choose Source > Minolta / Konica, then
select Minolta style. SET + dial also cycles through all 87 looks.
Natural+ is the more saturated 7D look. Rokkor warms and softens
color without changing focus. Infrared 750 mixes visible RGB into
black and white. Leave Monochrome off for this filtered look.
All eight styles are creative approximations for the LCD.

Halation
--------

For a CineStill-style preview, use idle 1x FHD 25p Movie Live View
on the internal LCD. Turn Global Draw and Monochrome off. Select
M-Film stock cinestill800t and try Halation Medium. Off is the default.
Low, Medium and High work with any active color look. Tap SET to compare.

An experimental translucent red-orange overlay follows bright edges.
It samples the ungraded display feed, so changing the stock does not
change which lights trigger the effect. It may lag, flicker or appear
offset. Photo LV, HDMI and recording are excluded. No files are graded.
Turn the preview off before changing modes. Restart if any glow remains.

Compatibility
-------------

Install ML/data/FILM.LUT and ML/NOTICE from the same ZIP as filmlook.mo.
The module checks the table size before starting. If it reports a missing
or incomplete file, reinstall the full package and restart. All grading
runs on camera. Python 3 packages the included tables at build time.

Use ML/LUTS/LOOK1.CUBE through LOOK4.CUBE. The custom parser accepts 2 through 33 grid points per channel, unit
domain, decimal RGB values within 0 to 1, red fastest and up to 1.5 MiB.
No 1D shaper, negative values, scientific notation or alternate domains.
Reload the selected slot after restart. Look and adjustment preferences
use normal ML settings. Preview starts off.
