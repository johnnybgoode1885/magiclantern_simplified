#!/usr/bin/env python3
"""Compare Linux read sizes with the same 4 MiB synthetic 5D4 sender."""
import importlib
import json
import usb.core

bench = importlib.import_module('5d4_usb_ram_bench')
fetch = importlib.import_module('5d4_ptp_fetch')


def main():
    cameras = list(usb.core.find(find_all=True, idVendor=0x04a9))
    if len(cameras) != 1 or cameras[0].idProduct != 0x3281:
        raise RuntimeError('expected one 5D4')
    ptp = fetch.PTP()
    try:
        code, _ = ptp.call(bench.OP, bench.CAPS)
        if code != 0x2001 or len(ptp.last_params) < 2 or ptp.last_params[0] != bench.CAPS or not ptp.last_params[1] & 1024:
            raise RuntimeError('RAM benchmark unavailable')
        # Include room for the 12-byte PTP header in the single-read case.
        sizes = (64, 256, 1024, 4097)
        for i, kib in enumerate((sizes + sizes[::-1]) * 8):
            page = bench.BASE | ((i+1) << 8) | 2
            print(json.dumps(bench.transfer(ptp, page, kib * 1024)), flush=True)
    finally:
        ptp.close()


if __name__ == '__main__':
    main()
