"""Score a successful --wide10 run. Timing estimates only, no camera I/O."""
import json
from pathlib import Path
import sys

FRAME = 4960 * 2616 * 10 // 8
PERIOD = 40000
ACTIVE = 38555  # modeled 1335 pairs at 1444 cycles / 50 MHz


def score(record):
    """Use inter-response service times, including waits before commands.

    Assumes alternating banks, FIFO order, one complete copy-free crop per
    frame, and buffer release on USB response. The benchmark has no sensor
    load. Estimate the slots required to avoid drops without capping queues.
    """
    times = record['end_us']
    total = record['pipeline_us']
    if (record['verified_bytes'] != 256*FRAME or record['lv'] not in (0, 1)
            or len(times) != 256 or type(total) is not int or total < times[-1]
            or not all(type(t) is int and t > p for t, p in zip(times, [0]+times))):
        raise ValueError("Expected a complete exact-length pipeline run")
    service = [t-p for t, p in zip(times, [0]+times)]
    free_at = [[], []]
    peak = [0, 0]
    finish = late = 0
    for i, duration in enumerate(service):
        bank = i % 2
        arrival = i * PERIOD
        pending = [t for t in free_at[bank] if t > arrival]
        finish = max(finish, arrival + ACTIVE) + duration
        pending.append(finish)
        free_at[bank] = pending
        peak[bank] = max(peak[bank], len(pending))
        late = max(late, finish - arrival - ACTIVE)
    return dict(lv=record['lv'], verified_MBps=round(256*FRAME/total, 3),
                within_mean_budget=total <= 256*PERIOD,
                worst_cycle_us=max(service), final_verification_us=total-times[-1],
                modeled_max_queue_and_send_us=late, modeled_slots_per_bank=peak,
                modeled_two_slots_sufficient=max(peak)<=2)


if __name__ == '__main__':
    print(json.dumps(score(json.loads(Path(sys.argv[1]).read_text())), indent=2))
