#!/usr/bin/env python3
"""Verify the proposed 5DB1 synthetic binary stream from stdin, independent of USB packet boundaries."""
import struct
import sys

HEADER = struct.Struct('<4sIII')
MAX_SIZE = 1 << 20


class Receiver:
    def __init__(self):
        self.pending = bytearray()
        self.sequence = 0
        self.total = 0
        self.ended = False

    def feed(self, block):
        if self.ended and block:
            raise ValueError('unexpected data after end')
        self.pending.extend(block)
        while len(self.pending) >= HEADER.size:
            magic, seq, size, flags = HEADER.unpack_from(self.pending)
            if magic != b'5DB1' or seq != self.sequence:
                raise ValueError('incorrect magic or sequence')
            if flags == 1 and size == 0:
                if not seq or len(self.pending) != HEADER.size:
                    raise ValueError('empty stream or trailing data')
                self.pending.clear()
                self.ended = True
                return
            if flags or size == 0 or size > MAX_SIZE or size % 4:
                raise ValueError('invalid flags or size')
            end = HEADER.size + size
            if len(self.pending) < end:
                return
            for i, (word,) in enumerate(struct.iter_unpack('<I',self.pending[HEADER.size:end])):
                if word != (seq ^ (i * 0x9e3779b1 & 0xffffffff)):
                    raise ValueError('invalid payload')
            del self.pending[:end]
            self.sequence += 1
            self.total += size

    def finish(self):
        if not self.ended:
            raise ValueError('missing end marker')
        return self.sequence, self.total


if __name__ == '__main__':
    reader = Receiver()
    while block := sys.stdin.buffer.read(65536):
        reader.feed(block)
    print('verified records and bytes', *reader.finish())
