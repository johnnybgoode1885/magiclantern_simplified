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
