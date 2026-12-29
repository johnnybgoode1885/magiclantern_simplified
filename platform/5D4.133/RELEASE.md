# Packaging a 5D4 release

Use a reviewed Git index. The release builder exports staged and committed
sources. Unstaged edits and untracked files are excluded. Check the staged
diff and include new source files before building.

From the repository root, run these commands with the path to your local
reference 5D4 1.3.3 ROM1 image. Keep that image outside the repository.

```sh
python3 -B modules/filmlook/tests/test_pack.py
python3 -B platform/5D4.133/test_release.py
ML_5D4_ROM=/path/to/ROM1.BIN make -C platform/5D4.133 release
```

Distribute **build/5D4-release.zip** from the platform directory only
after a successful run. It pairs the installable **magiclantern.zip** with
the matching **source.zip**. Keep them together. Unpack only the inner
card ZIP onto the card. To rebuild the card ZIP, extract the source and
run `make -C platform/5D4.133` there. That build needs neither Git nor a ROM.

The release build starts in an empty directory with a fresh environment.
The encoder buffer must be uninitialized in the linked input. The camera
relocates its own encoder in RAM. The USB picker uses ML fonts. The private
ROM is checked against the platform reference digest and used only by the
release checker. The checker compares decompressed card and source files with
48-byte windows every 16 bytes in ROM1. It skips low-diversity windows
(fewer than 12 distinct bytes) and allows reviewed constants only in the
expected files. It also decodes quoted hexadecimal strings and comma-separated
numeric runs in C, headers, assembly and Python in the source ZIP. It checks
whole runs of at least eight bytes with six distinct values, excluding simple
counters, doubling sequences, the hex alphabet and reviewed shared constants.
Investigate any new match before publication. This check
cannot detect every short or transformed fragment.

Install Filmlook with its **ML/data/FILM.LUT** and **ML/NOTICE** directory.
See [Filmlook provenance](../../modules/filmlook/SOURCES.md) for licensing,
regeneration and the remaining limits on attribution. The normal developer
ZIP lacks the corresponding source bundle and full ROM comparison.


## Limits of the review

The Filmlook data build uses no Canon firmware, Picture Style file or Canon
SDK. It resamples RGB emulations. The firmware checker tests the release
archives for copied content. Shared technical constants and standard library
data can occur independently in both builds.

The camera port also interacts with firmware at runtime. For example, the
H.264 crop path relocates and modifies a copy of encoder code in the camera's
RAM. The archive checks cannot establish permission for that operation.
Review the applicable camera and firmware terms before publication.
[Canon's 1.3.3 notice](https://www.usa.canon.com/support/canon-product-advisories/firmware-notice-eos-5d-mark-iv-firmware-version-1-3-3)
identifies the release. [Canon USA's terms](https://www.usa.canon.com/terms-of-use)
refer to the license accompanying the software. This project does not
distribute a Canon firmware update or claim Canon approval.
