# Filmlook licenses and sources

Ship the notices in `licenses/` and this file with Filmlook. The 5D4
package puts them in `ML/NOTICE`. The program reads editable color data
from the card. The data carries its own license.

| Material | License and attribution |
| --- | --- |
| Filmlook code | GPL-2.0-or-later. Distribute the combined build under GPL v2 with matching source. |
| Model grids 0–7 and 9, HP5 tone and the NumPy CineStill adaptation | [M-Film](https://github.com/HNGSeries/mfilm-canon-film-simulation), GPL v2. See COPYING. |
| 71 settings rows | [Recipe Lab v1.7.0](https://github.com/voxivoid/recipe-lab-sony-pmca/tree/6d70495e62d4a9ec15a9c5cfcf835e775ff9c8cc), André Domingues, MIT (RecipeLab.txt). |
| Grids 8, 10, 11, 20, 31, 32 and 68–78 | [spektrafilm](https://github.com/andreavolpato/spektrafilm) by Andrea Volpato via M-Film, CC BY-SA 4.0. See SPEKTRAFILM_LICENSE.txt and CHANGELOG.txt. |
| Remaining 53 grids | Film emulations by [Pat David](https://patdavid.net), CC BY-SA 4.0. Film-Luts export by Yahia, MIT (FilmLuts.txt). |
| Spectral film and paper references | Jan Lohse, MIT (Spectral.txt). |

The saved indices in `catalog.h` are zero-based. Each LOOK entry gives the
source family, its zero-based grid number in that family and its slot in the
card file (unused for model grids). The nine model grids live in `stocks.h`
and the 71 controls in `recipes.h`. The two CC collections live in
`data/spektrafilm.csv` and `data/patdavid.csv`. Each grid spans 81 rows of
nine RGB triples with an empty final field so host C tests can include the
files directly. The camera build excludes both CSVs from the module.

The 70 [CC BY-SA 4.0](https://creativecommons.org/licenses/by-sa/4.0/)
grids form `ML/data/FILM.LUT` in catalog order, skipping the nine model
grids. Each is 729 RGB triples of unsigned bytes, red changing fastest.
You may edit or redistribute them with credit, a link to the license,
a description of changes and the same license for adaptations. Keep the
spektrafilm notice unchanged and record edits in CHANGELOG.txt.
The attribution for the 53 emulations follows [M-Film’s provenance notes](https://github.com/HNGSeries/mfilm-canon-film-simulation/blob/8b2971ad0164bb4b672ddb7e6361a97de0aa4189/THIRD_PARTY.md).
Some earlier inspirations are uncertain. The export license alone covers
only the exporter's contribution.

## Model and recipe regeneration

The first eight M-Film transforms are 9-point RGB grids sampled from the
fos_film_color reference model in mfilm-canon-film-simulation,
revision cf36cfcfda90f1707e58170533bc5f2714a5f944 (GPL v2).
For Sony-inspired controls set `ML_RECIPE_JAVA` to
`src/com/voxivoid/recipelab/Recipes.java` from the MIT revision linked above.
`python3 recipes.py "$ML_RECIPE_JAVA"` checks its digest and extracts
the rows, mapping styles to saturation factors and a sepia flag. Sony effects, absolute WB, exposure, sharpening and DRO are
excluded. Some looks therefore coincide.


The ninth, Kodak Kodachrome 64, uses a pinned table. `filmtab.py` samples M-Film's
`ml-dev/films/spektra/kodachrome64.tab`, rendered with spektrafilm by
Andrea Volpato at commit 3bb2c2d2801ff68b92019cf1dbcbb133d60832bc.
That table and the data derived from it here are CC BY-SA 4.0. Changed:
exposure times 0.62, white raised to 250 of 255, resampled to 9 points.

The source table changed exposure in a later revision. For replay, set
`ML_K64_TABLES` to a films directory with the matching spektra.sha256 and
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


## Expanded M-Film shelf

For generation use the films directory of [M-Film](https://github.com/HNGSeries/mfilm-canon-film-simulation/tree/8b2971ad0164bb4b672ddb7e6361a97de0aa4189/ml-dev/films)
as `ML_FILM_TABLES`. Run its `getluts.py` first. Keep the original
`ML_K64_TABLES` override above and set `ML_LOOKS_DIR` to the original
reference bridge directory. Run `python3 generate.py` to replace the catalog, model grids, recipes and both CSVs.
Normal builds use only Python 3 and the checked-in catalog for this step.

The 70 additions use 16 more spektrafilm grids (same attribution and
resampling as above), the public CineStill 400T model from M-Film
(fos_dev.c, GPL v2, adapted to NumPy), and 53 finished-photo LUTs.
The latter are Pat David's 2013 [film emulations](https://patdavid.net/2013/08/film-emulation-presets-in-gmic-gimp/)
via G'MIC and [Film-Luts](https://github.com/YahiaAngelo/Film-Luts/tree/af957b631a304e6be94778b96cb3395de3438e9f).
We resampled the RGB cubes to 9 points per axis and rounded to 8 bits.
Both sets of derived LUT data remain [CC BY-SA 4.0](https://creativecommons.org/licenses/by-sa/4.0/).
Grain defaults for additional stocks without measurements are estimates.


## Evidence for the 53 G'MIC grids

[Pat David](https://patdavid.net) describes his [visual approximations](https://patdavid.net/2013/08/film-emulation-presets-in-gmic-gimp/)
and [lists the presets](https://patdavid.net/2013/09/film-emulation-presets-in-gmic-gimp/).
[G'MIC](https://gmic.eu/color_presets/) credits him for the five families
used here. His [licensing page](https://patdavid.net/about/) identifies
CC BY-SA 4.0. His [later account](https://discuss.pixls.us/t/how-was-the-rawtherapee-film-simulation-collection-created-and-thanks/34265)
also mentions other contributions and uncertain earlier sources in the
wider collection. It does not identify which individual tables that affects.

The 5D4 port contributors took the 13-point G'MIC RGB exports listed below
from [Film-Luts at af957b6](https://github.com/YahiaAngelo/Film-Luts/tree/af957b631a304e6be94778b96cb3395de3438e9f).
Each cube identifies G'MIC as creator. We sampled the encoded RGB values
directly by trilinear interpolation and rounded to unsigned 8-bit values.
This path calls `apply_encoded` and skips the photo tone curve. No Canon
Picture Style, camera image, SDK or firmware data enters these 53 grids.

To reproduce, set `ML_FILM_TABLES` as above and run
`python3 tests/verify_sources.py /path/to/Film-Luts.zip` with NumPy and the
[original export archive](https://codeload.github.com/YahiaAngelo/Film-Luts/zip/af957b631a304e6be94778b96cb3395de3438e9f).
All 53 input SHA-256 values match M-Film's pinned manifest. All 115,911
output bytes match the CSV. Current G'MIC downloads differ numerically
from the archived exports. Substituting them changes the looks.

**Redistribution caveat.** Film-Luts disclaims ownership and describes
creative and educational use while also giving MIT terms. Its MIT notice
covers the exporter's contribution. Numeric matches establish the source
of these grids, not the ownership of every earlier input. Obtain clarification
from the relevant rights holders before relying on unrestricted commercial
redistribution. Preserve these credits and the CC BY-SA terms with the data.

| Saved index | Filmlook name | Archived cube |
| ---: | --- | --- |
| 12 | Kodak Portra 160NC | `luts/negative_old/kodak_portra_160_nc.cube` |
| 13 | Kodak Portra 160VC | `luts/negative_old/kodak_portra_160_vc.cube` |
| 14 | Kodak Portra 400NC | `luts/negative_old/kodak_portra_400_nc.cube` |
| 15 | Kodak Portra 400VC | `luts/negative_old/kodak_portra_400_vc.cube` |
| 16 | Kodak Portra 400UC | `luts/negative_old/kodak_portra_400_uc.cube` |
| 17 | Kodak Elite Color 200 | `luts/negative_color/kodak_elite_color_200.cube` |
| 18 | Kodak Elite Color 400 | `luts/negative_color/kodak_elite_color_400.cube` |
| 19 | Fujifilm Pro 160C | `luts/negative_new/fuji_160c.cube` |
| 21 | Fujifilm Pro 800Z | `luts/negative_new/fuji_800z.cube` |
| 22 | Fujifilm Reala 100 | `luts/negative_color/fuji_superia_reala_100.cube` |
| 23 | Fujifilm Superia 100 | `luts/negative_old/fuji_superia_100.cube` |
| 24 | Fujifilm Superia 200 | `luts/negative_color/fuji_superia_200.cube` |
| 25 | Fujifilm Superia 800 | `luts/negative_old/fuji_superia_800.cube` |
| 26 | Fujifilm Superia 1600 | `luts/negative_old/fuji_superia_1600.cube` |
| 27 | Fujifilm X-TRA 800 | `luts/negative_color/fuji_superia_x-tra_800.cube` |
| 28 | Agfa Vista 200 | `luts/negative_color/agfa_vista_200.cube` |
| 29 | Agfa Ultra 100 | `luts/negative_color/agfa_ultra_color_100.cube` |
| 30 | Lomography Redscale 100 | `luts/negative_color/lomography_redscale_100.cube` |
| 33 | Fujifilm Provia 400F | `luts/colorslide/fuji_provia_400f.cube` |
| 34 | Fujifilm Provia 400X | `luts/colorslide/fuji_provia_400x.cube` |
| 35 | Fujifilm Astia 100F | `luts/colorslide/fuji_astia_100f.cube` |
| 36 | Fujifilm Sensia 100 | `luts/colorslide/fuji_sensia_100.cube` |
| 37 | Kodak Kodachrome 25 | `luts/colorslide/kodak_kodachrome_25.cube` |
| 38 | Kodak Kodachrome 200 | `luts/colorslide/kodak_kodachrome_200.cube` |
| 39 | Kodak Ektachrome E100GX | `luts/colorslide/kodak_e-100_gx_ektachrome_100.cube` |
| 40 | Kodak Ektachrome E100VS | `luts/colorslide/kodak_ektachrome_100_vs.cube` |
| 41 | Kodak Elite Chrome 200 | `luts/colorslide/kodak_elite_chrome_200.cube` |
| 42 | Kodak Elite Chrome 400 | `luts/colorslide/kodak_elite_chrome_400.cube` |
| 43 | Kodak ExtraColor 100 | `luts/colorslide/kodak_elite_extracolor_100.cube` |
| 44 | Agfa Precisa 100 | `luts/colorslide/agfa_precisa_100.cube` |
| 45 | Kodak Elite 100 X-Pro | `luts/negative_color/kodak_elite_100_xpro.cube` |
| 46 | Fujifilm Superia 200 X-Pro | `luts/colorslide/fuji_superia_200_xpro.cube` |
| 47 | Lomography X-Pro Slide 200 | `luts/colorslide/lomography_x-pro_slide_200.cube` |
| 48 | Kodak T-MAX 100 | `luts/bw/kodak_t-max_100.cube` |
| 49 | Kodak T-MAX 400 | `luts/bw/kodak_t-max_400.cube` |
| 50 | Kodak T-MAX P3200 | `luts/bw/kodak_t-max_3200.cube` |
| 51 | Kodak BW400CN | `luts/bw/kodak_bw_400_cn.cube` |
| 52 | Kodak HIE Infrared | `luts/bw/kodak_hie_hs_infra.cube` |
| 53 | Ilford Delta 100 | `luts/bw/ilford_delta_100.cube` |
| 54 | Ilford Delta 400 | `luts/bw/ilford_delta_400.cube` |
| 55 | Ilford Delta 3200 | `luts/bw/ilford_delta_3200.cube` |
| 56 | Ilford FP4 Plus | `luts/bw/ilford_fp_4_plus_125.cube` |
| 57 | Ilford Pan F Plus | `luts/bw/ilford_pan_f_plus_50.cube` |
| 58 | Ilford HPS 800 | `luts/bw/ilford_hps_800.cube` |
| 59 | Ilford XP2 Super | `luts/bw/ilford_xp_2.cube` |
| 60 | Fujifilm Acros 100 | `luts/bw/fuji_neopan_acros_100.cube` |
| 61 | Fujifilm Neopan 1600 | `luts/bw/fuji_neopan_1600.cube` |
| 62 | Agfa APX 25 | `luts/bw/agfa_apx_25.cube` |
| 63 | Agfa APX 100 | `luts/bw/agfa_apx_100.cube` |
| 64 | Rollei Retro 80S | `luts/bw/rollei_retro_80s.cube` |
| 65 | Rollei Retro 100 Tonal | `luts/bw/rollei_retro_100_tonal.cube` |
| 66 | Rollei Ortho 25 | `luts/bw/rollei_ortho_25.cube` |
| 67 | Rollei Infrared 400 | `luts/bw/rollei_ir_400.cube` |
