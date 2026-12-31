"""Compare byte-for-byte with CPython in separate empty working directories."""
import os


fd = os.open('overlap', os.O_CREAT | os.O_RDWR | os.O_TRUNC, 0o600)
try:
    data = bytes(range(256)) * 32
    for start, size, distance in ((0, 2, 1), (5, 31, 4), (192, 255, 11),
                                  (27, 512, 256), (4090, 512, 5), (95, 4096, 9)):
        assert os.pwrite(fd, data, 0) == len(data)
        reader, writer = os.pipe()
        try:
            assert os.splice(fd, writer, size, start) == size
            assert os.splice(reader, fd, size, None, start + distance) == size
            print(os.pread(fd, size, start + distance).hex(), os.lseek(fd, 0, os.SEEK_CUR))
        finally:
            os.close(reader)
            os.close(writer)
finally:
    os.close(fd)
    os.unlink('overlap')
