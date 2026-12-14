"""In-process PTP transport to the C card service and temporary FIO shims."""
import ctypes as c
import errno


class Transfer(c.Structure):
    _fields_ = [("params", c.c_uint32 * 5), ("code", c.c_int), ("count", c.c_int),
                ("n", c.c_int), ("remaining", c.c_int), ("data", c.c_ubyte * (1 << 20)),
                ("source", c.c_void_p)]


class Camera:
    def __init__(self, media):
        self.media = media
        self.transfer = Transfer()
        self.closed = self.abandoned = self.disconnected = False
        self.calls = []

    def call(self, op, cmd, *, upload=None, download=False):
        assert op == 0xa1ea and not self.closed and not self.abandoned
        self.calls.append(cmd)
        if self.disconnected:
            raise OSError(errno.ENODEV, "cable removed")
        t = self.transfer
        self.media.execute(cmd, upload, len(upload or b""), c.byref(t))
        self.last_params = tuple(t.params[:t.count])
        return t.code, c.string_at(t.data, t.n)

    def close(self):
        assert not self.closed
        self.closed = True

    def abandon(self):
        assert not self.abandoned
        self.abandoned = True
