# Look data used by filmlook

The built-in M-Film transforms are 9-point RGB grids sampled from the
fos_film_color reference model in mfilm-canon-film-simulation,
revision cf36cfcfda90f1707e58170533bc5f2714a5f944 (GPL v2).
The Sony-inspired control data comes from Recipes.java in
recipe-lab-sony-pmca, revision da4e4253cb689d6b74a25c5838d36b7f1c77e96a
(GPL v3). Sony effects, absolute WB, exposure, sharpening and DRO are
excluded. Some looks therefore coincide. Separate derived data and
review both licenses before redistribution. Local test build only.


## Minolta and Konica

The eight mixes in `minolta.h` are original creative choices. They were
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
