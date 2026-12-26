# Look data used by filmlook

The built-in M-Film transforms are 9-point RGB grids sampled from the
fos_film_color reference model in mfilm-canon-film-simulation,
revision cf36cfcfda90f1707e58170533bc5f2714a5f944 (GPL v2).
The Sony-inspired control data comes from Recipes.java in
recipe-lab-sony-pmca, revision da4e4253cb689d6b74a25c5838d36b7f1c77e96a
(GPL v3). Sony effects, absolute WB, exposure, sharpening and DRO are
excluded. Some looks therefore coincide. Separate derived data and
review both licenses before redistribution. Local test build only.


Kodak Kodachrome 64 is different: `filmtab.py` samples M-Film's
`ml-dev/films/spektra/kodachrome64.tab`, rendered with spektrafilm by
Andrea Volpato at commit 3bb2c2d2801ff68b92019cf1dbcbb133d60832bc.
That table and the data derived from it here are CC BY-SA 4.0. Changed:
exposure times 0.62, white raised to 250 of 255, resampled to 9 points.

The source table changed exposure in a later revision. For replay, set
`ML_FILM_TABLES` to a films directory with the matching spektra.sha256 and
spektra/kodachrome64.tab from fffbf08. The table SHA-256 is
`4b21eee8be81cc15c8a223026243da8211262aebaaff4701b4d4816204b4f4ab`.

## Color process

The two Technicolor mixes in `minolta.h` are original creative choices, not
measured from prints.

Trichrome is calculated. Filters: Wratten 25, 58 and 47 from Kodak publication
B-3 (1990), transcribed by Paul Repacholi. Film: Kodak Tri-X 400 spectral
sensitivity from [spectral_film_lut](https://github.com/JanLohse/spectral_film_lut)
(MIT). Both read from [PoLUT](https://github.com/TomPoczos/PoLUT) at 8172157b.
Observer: CIE 1931 fit by Wyman, Sloan and Shirley (2013). The three exposures of
4000 random smooth surfaces in 5500 K light were fitted with a mix of linear
sRGB that keeps gray neutral. Remaining error 1.7, 0.4 and 1.6 percent of white
in red, green and blue. No HP5 sensitivity was found, so Tri-X stands in for it.
The tone is M-Film's HP5 table, stretched to full black and white, with mid gray
kept at the HP5 level. That stretch is a choice. The input is taken as sRGB:
Canon's own color rendering is not removed. Not compared with a real trichrome.

## Expired film

`expired.h` models fog as extra exposure and speed loss as a gain, per layer.

Measured: [US4962015](https://patents.google.com/patent/US4962015A/en), Fuji,
Table 4. ISO 500 class color negative film, one year at room temperature.
Average of the six comparison samples, red, green, blue: fog +0.073, +0.080,
+0.087 and log speed -0.059, -0.077, -0.079. It names natural radiation as the
main cause. This sets the layer order of the general case. Its first-year rate is
not extrapolated to decades. No measured per-year rate for a named stock was
found, nor any for Konica.

Rule of thumb: one stop per decade at room temperature, less when cold, more
for fast film ([Brooklyn Film Camera](https://brooklynfilmcamera.com/blogs/guides/welcome-to-the-expired-film-club)).
The same guide gives the directions for Kodak Gold (magenta, yellow), Fuji
negative film (cyan, green) and slides (cyan or magenta).

Konica and Minolta: fitted to lab scans of one Centuria Super 200 roll, about 17
years past its date. Unexposed film sets the fog, blown skies set the speed loss, and
the fade between them checks the curve. The Haze setting starts at the average fog of
the stock at its age, 2.5% here. Storage is unknown and the scans include the lab's own
color balance. One roll only. The scans are not published.

Web reports disagree with each other, for example [Konica 160](https://www.flickr.com/groups/67377471@N00/discuss/72157711526401017/),
green when overexposed, and [VX200](https://casualphotophile.com/2019/08/27/konica-vx200-film/),
heavy magenta. The scans decide. Two videos show the same colors on other rolls, read from
film frames, dark then light: [Centuria Super 200](https://www.youtube.com/watch?v=8P5XE6ynKR8),
best before 2004, shot 2023, 1, 48, 44 and 237, 224, 222, weaker than the
scans, and [VX 100](https://www.youtube.com/watch?v=qpmRtOsj0Io), expired 2009, shot
2024, 4, 48, 19 and 229, 198, 211. VX 100 at 15 years matches the model at 11,
so VX 400 uses 75% of the rate. That it equals VX 100 is an assumption.

Fuji negative film: the unexposed gaps between frames in the film strips of
[FLAVR](https://www.scribd.com/document/897884338/FLAVR-Film-lovers-analogue-visual-reference-One)
(Gustav Kollar, 2017) read 20, 20, 13 for NPS 160, expired 2006, and 15, 18, 12 for
Pro 800Z, expired 2010. Fresh films read 9 to 16, 8 to 14, 7 to 10. So Fuji fog is weak and nearly
neutral. It is set to give 19, 21, 14 at 11 years for Pro 400H. The earlier cyan
fog came from a report. In the same book Centuria Super 100, expired 2009, reads
23, 34, 17. The Konica values give 6, 36, 20 at 7 years. The book's scans had black, middle and
white points set by hand, so these numbers show direction better than amount.

Ektar is calculated: US6811963 radiation tests, 88 mR a year, through Ektar's own
curves and dyes, taken at 10 years. Not compared with real expired Ektar.

Chosen by eye within the reports: amounts and rates of all other stocks. Kodachrome
has no source and ages like a slow slide film. Digital camera looks age like
film of the same brand, or like the general case. No preset or LUT data was
used: the ones found publish no numbers and do not say they were measured.

## Minolta and Konica

Konica Centuria Super 200 and 400, VX 400, Kodak Ektar 100, Fuji Superia Reala 100
and Pro 400H are simulated: layer
sensitivities, interlayer inhibition, dyes and a print on Endura Premier paper. The
result is `filmsim.json`, a mix of linear RGB and a tone curve per color. Konica data:
sheets for [Centuria Super 200](https://125px.com/docs/film/konica/csuper200.pdf) and
[VX400](https://125px.com/docs/film/konica/VX400.pdf), and
[Centuria Super 400](https://125px.com/docs/film/konica/csuper400.pdf). Fuji: sheets AF3-967E for
[Reala](https://125px.com/docs/film/fuji/superia_reala_datasheet.pdf) and AF3-176E for
[Pro 400H](https://asset.fujifilm.com/master/emea/files/2020-10/a6cb96275e4957ddc7b3ca932b7755e5/films_pro-400h_datasheet_01.pdf),
without their fourth, cyan-sensitive layer, whose strength is not published. Kodak film and paper curves:
[spectral_film_lut](https://github.com/JanLohse/spectral_film_lut) (MIT). Only the
difference from ordinary film is used in full. Compared with one Konica plot of
Centuria 800, not with real prints of these films.

## Grain

`grain.h` holds rms granularity and Print Grain Index values from the makers' data
sheets, in steps of 0.4 rms. Its last rows had no sheet and copy a similar film. The
change with age follows Kodak's radiation tests in
[US6811963](https://patents.google.com/patent/US6811963B2/en). Cloud size and color
correlation in `grain.py` are measured on the same Centuria scans.

The other six mixes in `generate_luts.py` are original creative choices. They were
not derived from measured camera responses, scans or manufacturer LUTs.
The following references can guide future side-by-side comparisons.

- [7D review](https://www.dpreview.com/reviews/1430251523/konicaminolta7d/)
  covers Natural and the stronger Natural+ mode.
- [5D review announcement](https://www.imaging-resource.com/news/full-review-posted-for-konica-minolta-5d-slr/)
  and [DiMAGE A2 review](https://www.dpreview.com/reviews/8812350078/konicaminoltaa2/)
  provide background for the warm 5D and cooler A2 interpretations.
- [Rokkor 58 mm gallery](https://www.flickr.com/groups/minolta58mm12/)
  includes varied bodies and processing. The mix models color only.
- [Centuria 200 scans](https://www.lomography.com/films/871926737-konica-centuria-200-35mm-200-iso/photos)
  and [expired VX 400 scans](https://www.lomography.com/films/871955667-konica-vx-400-expired/photos)
  vary with storage, development and scanning.
- [Infrared 750 data sheet](https://125px.com/docs/film/konica/INF750.pdf)
  describes filter use. The visible-light mix suppresses blue and favors
  red and green. Actual near-infrared reflectance cannot be recovered.
