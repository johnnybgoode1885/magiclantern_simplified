# Buffer ownership and two-region JPEG completion

A compressed band has an unknown size until encoding finishes. Reserving
only its expected size risks overflow. Holding the entire reservation until
the card write finishes wastes space during a stall. The offline allocator
separates the encoder's maximum extent from the writer's final packet size.

## One owner per bank

The [JPEG pool](../../modules/usbraw4/wide_jpeg.h) maintains live extents in
address order. A single owner serializes changes. Each reservation gets a
new ID so a late release cannot silently free a newer packet at the same
offset. Only one reservation per pool can be encoding at a time.

| Transition | Required evidence | Space retained |
| --- | --- | --- |
| Reserve | A contiguous gap fits the configured limit plus one page | Full reservation |
| Commit | Active ID, verified completion and a positive length within the limit | Payload rounded up to a page plus one footer page |
| Release | The writer has finished all reads of the packet | None |
| Fault during commit | Unverified completion or an invalid length for the active ID | Reservation stays pinned and the pool refuses new work |

For example, a 64 KiB limit requires 68 KiB to start. A verified 17 KiB
payload retains 24 KiB. The remaining 44 KiB is available for coalescing
with adjacent free space. Two isolated 44 KiB holes still cannot fit the
next 68 KiB reservation. The placement heuristic sometimes skips ahead
to preserve a second slot. It cannot guarantee admission.

## A second region changes the completion test

The [completion checks](../../modules/usbraw4/wide_complete.h) treat the
second descriptor as a continuation of the first. The footer page lies
outside both payload regions. A two-region result must match the active
job, the destination split, status, final region and cumulative armed
capacity. Consider a page-aligned first region of size `F`.

| Reported bytes | Expected final region | Expected armed extent |
| --- | --- | --- |
| Exactly `F` | First | `F` |
| `F + 1` through total capacity | Second | Total capacity |
| More than capacity | Reject | Invalid |

A short count after a second region was armed is inconsistent even when
the count fits. Check the event before another job can replace its state.
A count alone cannot prove that both transfers have stopped, that cached
data is coherent or that the caller still owns the memory.

## What a replay can establish

The [pool test adapter](../../modules/usbraw4/tests/jpeg_pool.c) exposes
reserve, commit and release to host tests. Useful boundary cases include
a stale ID, a release during encoding, a short verified packet and a failed
commit followed by another reservation. The [capture queue](../../modules/usbraw4/wide_ring.h)
also distinguishes ready, reading and pinned slots. Stop production before
draining and retain any grant with a pinned slot. These are ownership rules
for a model. They do not verify concurrent camera allocations or DMA timing.
