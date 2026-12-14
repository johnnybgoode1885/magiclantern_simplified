# Optional 5D4 encoder probe

The default probe builds from source without a firmware image. For the
optional H.264 or exception variants, supply your own matching 1.3.3 ROM
through `ML_5D4_ROM`. Run `python3 generate_headers.py` in this directory
with Capstone 5 and the ARM embedded binutils available. The generator
verifies the firmware digest before processing it.

Keep the generated headers private. Do not distribute the resulting
firmware-derived module. The relocation and trace decoding tools also
read `ML_5D4_ROM`. Regeneration alone does not validate camera behavior.
