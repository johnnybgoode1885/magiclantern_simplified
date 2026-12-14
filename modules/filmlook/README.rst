Film simulation
===============

:Author: 5D4 port contributors
:License: GPL-2.0-or-later
:Summary: Film looks and custom 3D LUTs for the internal LCD

5D Mark IV 1.3.3. Idle FHD 25p Movie Live View only.
Enable Overlay > Film simulation. Starts in monochrome.
Hold SET + dial or joystick left/right to browse. Tap SET to compare.
Turn preview off before recording or leaving Live View.
If restoration fails, restart before use. LCD experiment only.
Native color matrices approximate looks, including custom LUTs.
No split view or full 3D transform. No image overlay.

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
