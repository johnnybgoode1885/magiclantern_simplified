# Night Sight merge for the PC

The merge of the `silent` module, built for the PC. The panel compiles it into `gui/build` when it is first used. Up to 100 shots a series, as CR2s with or without an `HDR_*.TXT` list, or as a silent series `NSGT*.MLV`.

Keep the matching `NSGT*.M00` beside the MLV for series over 78 shots.
Without it the merge can use just the first part. Use an empty, writable
output directory. Each merge produces a DNG and a `.DNG.JPG` preview.

    cd tests
    cc -O2 -fopenmp hdrplus_burst.c -lm -o hdrplus_burst
    cc -O2 hdrplus_folder.c -lm -o hdrplus_folder
    mkdir -p OUTPUT_FOLDER
    ./hdrplus_folder PHOTO_FOLDER OUTPUT_FOLDER

Needs about 63 MB of free disk per shot in the output folder while it runs. Change it together with the module, not here.
