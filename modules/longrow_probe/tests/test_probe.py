"""Run the longer-row probe against synthetic 5D4 state on x86-64 Linux."""

import os
from pathlib import Path
import shlex
import struct
import subprocess
import tempfile


# fault, status, completed phases, must remain resident
CASES = (
    (0, 0, 5, False),      # nominal, crossing the 32-bit clock boundary
    (1, 35, 3, True),      # Live View stalls on the long row
    (2, 4, 3, False),      # Live View runs, RAW writes stall
    (3, 0, 5, False),      # synthetic right strip has no texture
    (4, 26, 2, False),     # driver refuses unexpected state
    (5, 25, 0, False),     # no owned buffer in the correct bank
    (6, 101, 4, True),     # stock RAW does not recover
    (7, 20, 0, False),     # wrong starting geometry
    (8, 26, 2, False),     # EVF object replaced
    (9, 32, 2, False),     # unexpected EVF matrix
    (10, 0, 5, False),     # dimensions derived while pausing
    (11, 35, 3, True),     # Canon never calls the width hook
    (12, 35, 3, True),     # timing disagrees after restart
    (13, 46, 0, False),    # wrong stock line time
    (14, 41, 0, False),    # wrong stock timing group
    (15, 47, 0, False),    # exposure exceeds the new timing
    (16, 0, 5, False),     # one sample stalls and is retried
    (17, 34, 3, False),    # EVF table contains mixed handlers
    (18, 34, 3, False),    # unrecognized EVF wrapper
    (19, 0, 5, False),     # starts after the 32-bit clock has wrapped
    (20, 0, 5, False),     # a second request with another destination stays Canon's
)


def check_report(data, case):
    fault, status, phases, pinned = case
    report = list(struct.iter_unpack("<4I", data))
    assert all(row[0] == 0x59000000 | i for i, row in enumerate(report)), fault
    assert report[0][1] == status, (fault, report[0])
    assert report[0][2] & 0xffff == phases, (fault, report[0])
    assert bool(report[1][2] & 0x100) == pinned, (fault, report[1])
    assert report[3][1:] == (5208, 2214, 6784), (fault, report[3])

    if not status:
        assert report[6][1:] == (1160, 1724, 1160), (fault, report[6])
        assert report[1][2] & 0xe00 == 0xc00, (fault, report[1])
        words_per_sample = (4 * 6784 * 14 // 8 + 16 + 11) // 12
        stride = 1 + 3 * (6 + words_per_sample)
        assert [report[7 + i * stride][2] for i in range(5)] == [3] * 5, fault
        markers = [value & 0xffff for row in report[7 + 5 * stride:]
                   for value in row[1:]][:2214]
        assert len(markers) == 2214, fault
        assert markers.count(85) >= 2100, (fault, markers.count(85))


def main():
    source = Path(__file__).with_name("mock.c")
    compiler = shlex.split(os.environ.get("HOST_CC", "cc"))
    with tempfile.TemporaryDirectory() as directory:
        simulator = Path(directory) / "mock"
        subprocess.run([*compiler, "-O2", "-no-pie", "-Wall", "-Wextra", "-Werror",
                        "-Wno-unused-function", "-Wno-unused-parameter",
                        "-Wno-int-to-pointer-cast", "-Wno-pointer-to-int-cast",
                        source, "-o", simulator], check=True)
        for case in CASES:
            result = subprocess.run([simulator, str(case[0])], capture_output=True,
                                    timeout=15, check=False)
            assert result.returncode == 0, (case, result.returncode, result.stderr)
            check_report(result.stdout, case)
    print(f"{len(CASES)} synthetic cases passed, including timing, restoration and pinning")


if __name__ == "__main__":
    main()
