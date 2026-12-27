# Night Sight merge for the PC

The merge of the `silent` module, built for the PC. The panel compiles it into `gui/build` when it is first used. Up to 100 shots a series, as CR2s with or without an `HDR_*.TXT` list, or as a silent series `NSGT_*.MLV`.

    cd tests
    cc -O2 -fopenmp hdrplus_burst.c -lm -o hdrplus_burst
    cc -O2 hdrplus_folder.c -lm -o hdrplus_folder
    ./hdrplus_folder PHOTO_FOLDER OUTPUT_FOLDER

Needs about 63 MB of free disk per shot in the output folder while it runs. Change it together with the module, not here.
