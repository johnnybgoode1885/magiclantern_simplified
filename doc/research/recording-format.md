# Recovering split Bayer frames from unordered chunks

A recording can end halfway through a packet. It can also span two writers
whose files arrive in a different order. The experimental format makes each
band self-describing so the reader can recover later frames after a gap.
The [packet writer](../../modules/usbraw4/wide_file.h) and
[recovery tool](../../tools/5d4_wide_recover.py) define this format.
The stock RAW12 USB receiver produces a different stream.

## Locating a packet

A WJF1 chunk starts with a 4096-byte page. Its first 20 bytes contain the
four-byte tag, a 32-bit ordinal shared across writers, a nonzero 64-bit
clip ID and the CRC32 of the first 16 bytes. Integers are little-endian.
The reader can also scan headerless input. Without a valid header it loses
the independent check that a band belongs to the chunk's clip.

Each band starts with its payload. For `n` payload bytes, the writer reserves
`4096 × (ceil(n / 4096) + 1)` bytes, zeroes the unused space and puts the
footer in the final 64 bytes. For example, 4096 payload bytes occupy 8192
bytes on disk. One more payload byte raises the extent to 12288 bytes.

| Footer offset | Bytes | Meaning |
| --- | ---: | --- |
| 0 | 4 | WJB1 for a complete JPEG or WJS1 for a byte-stuffed entropy scan |
| 4 | 4 | Footer length, always 64 |
| 8 | 8 | Clip ID |
| 16 | 4 | Band sequence number |
| 20 | 8 | Frame timestamp in microseconds |
| 28, 32 | 4 each | Full frame width and height |
| 36, 40 | 4 each | Quantization factor 1–4 and Bayer pattern code 0–4 |
| 44, 48 | 4 each | Payload length and total extent including padding and footer page |
| 52, 56 | 4 each | CRC32 of the payload alone and frame rate, fixed at 25 |
| 60 | 4 | CRC32 of the first 60 footer bytes |

The [checksum implementation](../../modules/usbraw4/wide_crc.h) uses the
reflected IEEE CRC32 convention used by zlib. Start each band at zero.
For a split payload, pass the first region's result into the second.
Exclude alignment padding. The writer accepts a supplied payload CRC, so
the producer must compute it after the bytes are stable. A valid checksum
can detect corruption but cannot establish that the frame was fresh.

## Reconstructing a frame

1. Inspect the last 64 bytes before each 4096-byte boundary. Validate the
   footer, derive the start from the extent and reject overlaps. Check the
   payload CRC before accepting the band.
2. Group by clip ID and sequence. For frame `i` use bands `2i` and `2i + 1`.
   Duplicates make that band ambiguous. Both bands must agree on timestamp,
   dimensions, factor and Bayer pattern.
3. Decode the top `floor(height / 16) × 8` rows, then the remaining rows.
   For a synthetic 40-row frame this gives 16 and 24 rows. WJS1 requires
   the specific [JPEG profile](compression.md) to reconstruct the header.
4. Write a little-endian 16-bit sample per pixel. Inspect `report.json`
   for gaps, duplicates, damaged tails and decoder failures. A missing
   final chunk cannot be inferred from the preceding ordinals alone.

For a simple fault test, place bands 3, 0, 2 and 1 in separate synthetic
chunks. Both frames should recover. Duplicate band 2 and only frame 0
should survive. Changing one payload byte without updating its CRC should
also disqualify the affected pair. See the [tool guide](../../tools/5D4_TOOLS.md#experimental-4k-and-wide-captures)
for the recovery command.
