Manual Focus Confirmation
=========================

:Author: 5D4 port contributors
:License: GPL-2.0-or-later
:Summary: Focus confirmation for manual (chipless) lenses in Live View

Measures sharpness in a box at the centre of the Live View image.

Turn the focus ring through focus. The label shows "sharper" while the
image improves and "turn back" once you have gone past. At the sharpest
point the box turns green and shows IN FOCUS (optional beep).

Works with any lens, including adapted lenses without contacts. No focal
length or aperture is needed. Not available in the optical viewfinder.

5D4 1.3.3: the Live View buffer address is traced from firmware but not
yet confirmed on camera. Check "Image source" in the submenu.
See `the focus study <../../doc/research/manual-focus.md>`_ for details.

Focus marks on 5D4 1.3.3
-------------------------

In idle Live View, select Focus marks and press Q. With an electronic
lens, store A, turn the ring, then store B at a different reported
distance. Storing enables the guide independently of MF Confirm.
The middle number is the current lens report. Nearer and Farther mean
outside both marks. Inf means infinity. A missing report hides the guide.
Matching a distance bucket cannot guarantee sharpness. Check the image.

Clear marks forgets both points. Closing Live View, a detected lens
change or a focal length change also clears them. The module never
moves the lens. Distance reporting still needs camera validation.

Movie shutter angle on 5D4 1.3.3
---------------------------------

Select manual exposure, third-stop exposure increments and Movie Live View.
Open Movie > Shutter planner, choose Target angle, press SET on Angle lock
and close the menu. Allow the selected rate and Tv to settle before REC.
Current Tv shows the Canon setting and its estimated angle. Check it after
changing movie format. The lock follows the selected Canon capture rate,
including after a Live View restart. It ignores playback speed, a different
idle preview rate and the planner's optional lighting constraint.

The camera sets the nearest available third-stop shutter time. For 180
degrees this means 1/50 at 25 fps and 1/100 at 50 fps. At 24 fps, 1/50
is about 172.8 degrees. This does not adjust the sensor's line timer.
ISO and aperture are untouched by the lock. Canon Auto ISO may compensate.

Angle lock limits
-----------------

The lock starts off and does not change Tv during a reported recording.
It pauses for menus, half-press, busy operations and unsupported rates.
An unconfirmed setting disables the lock. Leaving Movie M or restarting
disables it too. Turning the lock off leaves Canon's last shutter setting
in place. Disable it before adjusting Tv manually or using an external
exposure controller. Check the actual exposure on camera before relying
on this experimental control.

Cine EI on 5D4 1.3.3
----------------------

Use Movie M, a fixed ISO (100 to 32000), normal FHD 25p, Global Draw and
the internal LCD at 1x. Under Movie, set Cine EI to Color, Luma or
Warnings. Press Q and set Monitor gain in thirds from -3 to +3 EV. Close
the menu. The left pane shows the original preview. The right shows the
rated preview. At ISO 800, +1 EV gives EI 1600. A half-press hides both.
The monitor starts off, pauses during capture and never changes exposure.

Warnings mark LCD luma at black in blue and white in red. Yellow means
only the brighter monitor view reached white. This sampled preview uses a
gamma 2.2 approximation after Canon processing. Color is dithered. Check
RAW exposure separately. Small highlights can fall between samples.
