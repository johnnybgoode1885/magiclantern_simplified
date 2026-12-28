Film simulation
===============

:Author: 5D4 port contributors
:License: GPL-2.0-or-later
:Summary: Film looks and custom 3D LUTs for photos, movies and Live View

5D Mark IV 1.3.3. Enable Overlay > Film simulation, then pick a look. In 1x
Live View hold SET + dial or joystick L/R to change it. Tap SET to compare.
While you compare, photos and movies also get Canon's own color.

Darkroom
--------

Load filmlook.mo and open Shoot > Darkroom in photo mode with Live View
off. Film simulation can stay off. No picture is taken.

1. Set CR2 number to the four digits of a full-size 5D4 RAW in the
   current shooting folder. Zero selects the newest CR2 and keeps its
   number for another print.
2. Pick a stock or Copy Filmlook. SET on Develop JPEG. Keep power on
   and leave both cards in place. SET again requests cancellation.
3. Wait for Saved. Change Film stock and develop again. Each JPEG has
   its own name, even when you repeat the same stock.

Darkroom adjustments
--------------------

Copy Filmlook copies the current still look, including effect levels.
Or choose an engine and stock here. Edit strength, warmth, saturation,
contrast, expiry, haze, halation, grain and monochrome independently.
Each print uses the settings at SET. Changing stocks resets the trims
and effects. Changing age or monochrome resets haze and grain.

Nonzero glow and grain print even with capture switches off. Turn them
down to zero for a clean print. Monochrome skips color grading.
WB defaults to As shot. Film uses the CR2 tungsten gains for 3200 K or
an estimate between daylight and cloudy for 5500 K on M-Film stocks.
Card LUT trims start at zero unless copied from Film simulation.

Darkroom files
--------------

On the shooting card, DARKROOM/IMG_1234/F01_0001.JPG means source
IMG_1234.CR2, stock 01, version 0001. The JPEG description includes the
source and stock names. S, L and P indicate Sony, LUT and process.
Use a card reader to view these outside DCIM.

This uses Canon's hardware RAW decoder and the full-size 6720x4480
renderer with automatic tone adjustment (up to one stop of lift).
Allow 96 MiB free.
The shutter is locked while the photo buffers are in use. If Restart
camera appears, power off and restart. Camera testing is pending.

Photos and video
----------------

Apply to > Photos and video is the default. The look replaces Canon's Picture
Style color tables in RAM, as a full 3D transform. It is meant to reach JPEG,
Canon movies and Live View in every mode. CR2 and ML RAW
keep their data. The JPEG inside a CR2 gets the look.

Choose the look before recording. Changes wait until recording ends. Use a
low-contrast style such as Neutral for the closest match. Monochrome Picture
Style stays monochrome. A user style loaded from a Picture Style file keeps
its own color. Turn Film simulation off, or restart, for Canon's color.

LCD only
--------

Apply to > LCD only changes the internal LCD and no files.
Works in 1x Photo Live View and idle FHD 25p. Check Status if the look stays
off. Photo half-press requests original color. Turn it off before capture,
recording or zoom. A movie mode change keeps it on. The look returns in FHD 25p.
If restoration fails, restart before use. This mode uses a 3x3 color matrix,
so looks and custom LUTs are approximate.

Motion
------

Motion adds dust, scratches and gate hairs of 8, 16 or 35 mm film, or the
faults of a VHS tape. Wear sets how many. It draws into the 1080p frame before
Canon encodes it, so the marks are in the movie and in Live View. 23.976, 24,
25 and 29.97p. Not 50p, 4K, ML RAW or photos. 8 mm and VHS are 4:3 with black
sides. The 8 mm picture also jumps a little in its gate. VHS softens the picture
and smears its color, and does not use the film stock.

8 mm and VHS are recorded on a camera at 25 and 29.97p. 16 mm, 35 mm, 23.976p
and long takes are not checked. VHS uses most of the processor, and USB file
listings can time out while it is on. The menu shows how many
frames of the last movie were drawn too late. If that is not 0, the marks may be
missing or cut off in those frames.
The effect is also in Live View between movies, with every 1080p movie size up to
29.97p.

Custom LUT
----------

Holds twelve built-in LUTs, five Minolta, four Konica, two Fuji and Ektar,
and LOOK1.CUBE to LOOK4.CUBE from the card. Natural+ is the more saturated 7D
look. Rokkor warms and softens color without changing focus. Infrared 750
mixes visible RGB into black and white. Leave Monochrome off for it.
Centuria Super 200 and 400, VX 400, Ektar 100, Superia Reala 100 and Pro
400H follow the makers' data sheets. The other six are creative
approximations.

Engine and stock
----------------

Engine picks M-Film, Sony inspired, Custom LUT or Color process. Each
engine has its own stocks and remembers the last one. SET + dial steps
through the stocks of the current engine. A LUT from
the card loads when picked.

M-Film has 79 stocks. The first nine keep their positions. The added
stocks include Vision3 50D, 200T, 250D and 500T, Portra 800 with separate
Push 1 and Push 2 looks, slide films, cross processing and black and white.
Push changes the color and grain. Set the shooting ISO yourself.

Picking a stock also sets Warmth, Saturation, Contrast and Halation. The
first three show what the stock does by itself, so nothing is added on top of it.
Move them to change the picture from there, until the next stock.

Color process
-------------

Trichrome follows the old process of three black and white photos through a
red, a green and a blue filter. Its color mix is calculated from the published
curves of Kodak Wratten 25, 58 and 47 and Tri-X 400, and each color gets the
HP5 tone. It uses one shot, so moving things get no color fringes.
Technicolor 3-strip is richer and warmer. 2-strip keeps only red and cyan.
Those two are creative approximations. M-Film > Kodak Kodachrome 64 comes
from a film model instead.

White balance
-------------

White balance > Film sets the Kelvin an M-Film stock is made for: 3200 K
for CineStill 800T and Vision3 200T and 500T, 5500 K for the others. You can change it by hand.
The next stock sets it again. Other engines, Camera and OFF bring back
your own setting. This is a Canon setting. After power off with a film
on, it is brought back about three seconds after the next start.
CR2 data stays the same, only its white balance tag changes.

Expired
-------

Ages the picked stock by 0 to 30 years past the date on the box, OFF by
default. It assumes storage at room temperature. Shadows turn milky and
light tones shift color, in a direction and at a rate set per stock: Konica
and Minolta to green shadows and magenta light tones (measured on scans of one
Centuria Super 200 roll), Kodak negative film to
magenta and yellow, Fuji to a weak, nearly neutral haze, slides to magenta, black and
white to gray fog. It is an estimate. Real rolls differ with storage. It assumes
the usual extra exposure for old film. It also raises Haze and Grain. Streaks
and uneven fog are not added. Ektar's aging is calculated. The setting stays when you change the stock. LCD only shows the color
shift but not the milky black.

Haze
----

Milky veil over the whole picture, OFF to 10%, as light added before the
curve. Expired sets it: the older the film, the more haze, at each stock's own
rate. Move it by hand to get less or more. The next change of stock or years sets
it again. It also works on fresh film, where it is neutral gray. LCD only
does not show it.

Grain
-----

Set by the stock, 0 to 40: one step is 0.4 rms granularity on color negative
film. Ektar 100 has 4, most ISO 400 color film 10, Tri-X 28. Expired raises it.
On the camera it is a preview only, under the same conditions as Halation,
at the strength of a full size photo viewed 1:1. The camera's color tables
cannot hold grain, so movies stay clean. Grain in JPEGs, OFF by default, adds
it to JPEG photos in memory before Canon compresses them. It takes
about 3 s for each photo. Checked with RAW+JPEG, not with JPEG only. CR2 files
stay clean. To add it to photos on a
computer: python3 grain.py "Kodak Ektar 100" IMG_0001.JPG. It writes a copy.

Halation
--------

Choose Low, Medium or High for glow around highlights. Picking a stock
resets the strength. Black and white looks use white glow.

For saved photos, choose Photos and video and turn Halation in JPEGs ON
(default OFF). It works independently of Grain in JPEGs. The camera spreads
light from bright areas into their surroundings before adding grain and
compressing the JPEG. Saving takes longer. RAW+JPEG may also show the
effect in the CR2 preview. RAW samples and movies are unchanged.
Split buffers skip glow to avoid seams. Camera validation is pending.

The LCD preview is separate and approximate. Use idle 1x FHD 25p Movie
Live View on the internal LCD with Global Draw off. Restart if glow remains.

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
use normal ML settings. Film simulation starts off after every restart.
