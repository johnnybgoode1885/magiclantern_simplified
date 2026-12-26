# HDR+ and Night Sight

The EOS 5D Mark IV 1.3.3 build adds **Shoot > HDR+ / Night Sight**.
Both workflows keep the original CR2 files and write a full-resolution
HDR_####.DNG to the current photo folder. Keep the camera on until it finishes.

## Shoot Night Sight

This experimental action operates the mechanical shutter. It is separate from
the commands for merging existing photos. It never starts when the module loads.

1. Choose M mode, fixed ISO, full-size RAW only, Single drive and manual focus.
   Turn off Live View, mirror lockup, bracketing, interval shooting and image
   review. Frame and focus first. Keep the camera steady through the sequence.
2. Choose **Shots** from 2 to 8. Highlight **Shoot Night Sight** and press
   **Q** once. SET shows help. Q closes the menu, requests one exposure at a
   time, then uses Quick with brightening enabled for this run only.
3. To stop, hold the shutter halfway until cancellation is acknowledged.
   An exposure already requested may finish before cancellation takes effect.
   Do not use another remote or change cards during the sequence.

The camera must confirm a new, complete, uniquely numbered CR2 before the
next release. If it cannot, the sequence stops without retrying or substituting
older photos. Use an existing numbered folder with a previous shot. The
sequence will not cross a folder boundary or overwrite an existing output.
Allow 80 MiB per planned shot plus 128 MiB for the merge.

## Merge existing photos

Use continuous drive, manual exposure and full-size RAW. After shooting, leave
Live View and select **Merge last burst**. Choose it again to cancel.

* Quick merges up to 100 shots.
* Careful uses up to 16 shots and also makes a JPEG. Allow scratch space on the card.
* Brighten dark scenes sets the DNG exposure tag without changing the RAW samples.
* First CR2 number and Merge pair process a specific consecutive pair.
* USB merge requests only process existing files.

## Offline checks

Build the dedicated module from `modules/silent` with
`make SILENT_5D4=1 BUILD_DIR=build_5d4`. The default build keeps the portable
Silent Pictures module and its original 5D4 pair command.

Run `tests/check_burst.sh` from the same directory on Linux with the ARM
bare-metal toolchain, Python 3 and qemu-arm installed. The tests compare
native and emulated ARM processing and exercise the Q action, shutter
refusals, file confirmation, asynchronous reads, delayed allocation,
cancellation and synchronous fallback with simulated inputs. They do not
validate physical shutter timing, Canon file events, hardware decoding,
memory allocation or the second processor on a real camera.
