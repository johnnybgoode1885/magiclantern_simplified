#!/usr/bin/env python3
"""Compare camera send sizes on an idle 5D4 running usbbnch.mo."""
import argparse
import importlib
import json

bench = importlib.import_module('5d4_usb_ram_bench')
OP = 0xa1eb
MAGIC = 0x424e0000


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--mib', type=int, choices=(1,4,16), default=1)
    ap.add_argument('--pairs', type=int, default=1)
    ap.add_argument('--status', action='store_true')
    args = ap.parse_args()
    if not 1 <= args.pairs <= 25:
        ap.error('use 1 to 25 pairs')
    import usb.core
    fetch = importlib.import_module('5d4_ptp_fetch')
    cameras = list(usb.core.find(find_all=True, idVendor=0x04a9))
    if len(cameras) != 1 or cameras[0].idProduct != 0x3281:
        raise RuntimeError('expected one 5D4')
    ptp = fetch.PTP()
    try:
        code, _ = ptp.call(OP, MAGIC)
        if code != 0x2001 or len(ptp.last_params) != 5 or ptp.last_params[:2] != (MAGIC,1):
            raise RuntimeError('usbbnch unavailable')
        _, _, sender, recording, lv = ptp.last_params
        print(json.dumps(dict(send_data=hex(sender), recording=recording, lv=lv)), flush=True)
        if args.status or recording:
            return
        mode = (1,4,16).index(args.mib)+1
        for seed, shift in enumerate([0,1,2,3,4,4,3,2,1,0]*args.pairs, 1):
            page = MAGIC | seed<<8 | shift<<4 | mode
            chunk = 65536 << shift
            row = bench.transfer(ptp, page, 65536, OP, chunk)
            row['send_bytes'] = chunk
            print(json.dumps(row), flush=True)
    finally:
        ptp.close()


if __name__ == '__main__':
    main()
