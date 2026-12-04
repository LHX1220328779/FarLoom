"""Coordinate participating private UI and WAN test runners; no product or host-wide lock."""
from contextlib import contextmanager
import fcntl
import os
import stat


@contextmanager
def slot(build, *, exclusive):
    if build.resolve() != build or not build.is_dir():
        raise ValueError('Expected the private build directory')
    descriptor = os.open(build / '.workspace-measurement.lock',
                         os.O_CREAT | os.O_RDWR | os.O_CLOEXEC | os.O_NOFOLLOW | os.O_NONBLOCK, 0o600)
    try:
        info = os.fstat(descriptor)
        if not stat.S_ISREG(info.st_mode) or info.st_uid != os.getuid() or info.st_nlink != 1 or info.st_mode & 0o077:
            raise ValueError('Unexpected workspace measurement lock ownership or mode')
        try:
            fcntl.flock(descriptor, (fcntl.LOCK_EX if exclusive else fcntl.LOCK_SH) | fcntl.LOCK_NB)
        except BlockingIOError as error:
            raise RuntimeError('Another workspace test occupies the measurement slot; start after it exits') from error
        yield descriptor
    finally:
        os.close(descriptor)
