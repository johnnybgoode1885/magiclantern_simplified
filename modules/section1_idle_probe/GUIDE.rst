5D4.133 Live View RAW12 over USB
=================================

The experimental host recorder reads alternating 4104 x 2166 packed
RAW12 frames from idle 4K25 movie Live View. No Canon movie is started.
The combined rawusb bridge stages a small temporary rawprobe.tmp on
the card during module reload. Video is written to the computer only.
This probe uses the existing 5D4.133 core's Bayer completion count and
20-bit timestamps and leaves the camera's image processing path intact.

Use the combined PTP bridge and the tested mlv_lite configuration,
RAW enabled with the 1080p format set to 16-bit. The current build
also checks card B with over 8 GiB free. Leave Live View and the mode
unchanged during transfer. Close other camera clients. A complete
minute uses about 40 GB on the host including both source and MLV.

From the Magic Lantern repository with native libusb transport built::

    make -C modules/section1_idle_probe
    python3 -B tools/5d4_idle4.py /path/to/new/take --frames 750

The host pins the tested module digest and selects the native transport.
It checks camera state, loads the sender, requests frames, removes the
PTP handler, checks idle state and converts the capture. Keep IDLE4K.MLV
next to its .M00 and later pieces. Default DCI output uses a Bayer-aligned
4096 x 2160 crop. Use --full to retain the full raster. Output is silent
uncompressed RAW12. There is no in-camera tally or card-speed requirement
for video data. Never load a different probe while this handler is attached.
After transport loss, restart before loading another probe.

The sender accepts only the two known channel 22 terminal addresses,
checks both DMA geometries, callback generation and elapsed time, and
compares a rolling checksum of 65 sampled words before and after each
transfer. The host checks these same samples and hashes every frame.
The camera retains ownership. Sample checks cannot exclude every possible
tear. Transfer delays, unexpected timing or reuse abort the take. Review
cleanup.json and frames.jsonl before recovering an interrupted prefix.

Optional host compression
-------------------------

Build the host-only SOF3 encoder from the ML repository root::

    mkdir -p tools/build
    cc -O3 -Wall -Wextra -fPIC -shared tools/5d4_lj12.c -o tools/build/lib5d4lj12.so
    python3 -B tools/5d4_idle4.py /path/to/new/take --lj92 --frames 100

The camera still sends 4104 x 2166 packed 12-bit Bayer. The host checks
each frame's samples, crops to 4096 x 2160 unless --full is set and
compresses independent frames using predictor 1 and the two DC tables
from a verified Canon FHD take. No camera codec settings change. The
writer journals the SHA256 of the packed raster and the encoded JPEG
separately, then wraps frames.lj92 in a lossless MLV (videoClass 33).
Compression varies with the scene. The host checks disk capacity before
starting, allowing 48 MiB per frame per copy for worst-case expansion.
The two throughput fields in summary.json refer to uncompressed USB
input bytes. Use encoded_bytes divided by clip duration for disk rate.
The recording contains no audio.
