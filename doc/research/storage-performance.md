# Estimating whether a split recording can survive a write stall

At 25 frames per second the producer has 40 ms per frame. Two bands arrive
per frame, each with its own padding and footer. An average write benchmark
cannot tell us whether the next reservation will fit when a write blocks.

## A reproducible synthetic example

Use two 512 KiB payloads per frame. Each occupies 516 KiB under the
[packet layout](recording-format.md). Assume a constant 32 MiB/s writer
and 1 ms of fixed overhead per band. These are illustrative inputs.

| Quantity | Calculation | Result |
| --- | --- | ---: |
| Bytes queued per frame | 2 × 516 KiB | 1032 KiB |
| Arrival rate | 25 × 1032 KiB | 25.20 MiB/s |
| Service time per frame | 1032 KiB ÷ 32768 KiB/s + 2 ms | 33.49 ms |
| Spare time per frame | 40 ms − 33.49 ms | 6.51 ms |
| Backlog after five arrivals without service | 5 × 1032 KiB | 5160 KiB |

If service resumes with five whole frames waiting, the writer owes about
167.5 ms of work. With new frames still arriving it takes roughly 26 frame
periods to catch up. A second stall within that window can accumulate on
top of the first. The 5160 KiB figure excludes active encoder reservations,
the capture buffers and any earlier backlog.

## Replaying a writer

1. Preserve arrival order, both payload lengths and the time at which each
   [reservation](buffer-management.md) begins. Vary the starting phase
   relative to the stall. A write spanning a frame boundary matters.
2. Reserve the maximum extent before encoding. Shrink only at verified
   completion. Charge the writer the padded size and per-call overhead.
3. Model a conservative release at the end of the write call. A second
   model can credit partial progress, but a live allocation must remain
   owned until the last consumer finishes. Give unknown gaps no service
   in the conservative case.
4. Charge chunk headers and close/open pauses at rollover. Stop at the
   first failed admission and drain outstanding work at the end. Record
   peak occupancy per bank, oldest age, rejected frame and quality factors.

## One writer or two?

Compare a single writer, two independent workers and two workers sharing
a serialized service. Independent workers can overlap only if the storage
path permits it. A slow writer may retain one half of a frame while the
other writer is idle. A global chunk ordinal and per-band sequence allow
[recovery](recording-format.md) to reconstruct order across files.

Use identical input lengths and stall schedules when comparing policies.
Then repeat with [adaptive compression](compression.md) and include the
precision cost. Passing a finite replay establishes admission for that
workload only. It gives no sustained card speed, hardware concurrency
guarantee or assurance that an interrupted write reached durable storage.
