"""Exercise private terminal pairs on CPython and the same ZX image on Linux and web."""
import os
import termios
import tty


master, slave = os.openpty()
peer = os.open(os.ptsname(master), os.O_RDWR | os.O_NOCTTY)
try:
    assert os.ttyname(peer) == os.ttyname(slave) == os.ptsname(master)
    assert os.ttyname(master) != os.ttyname(slave)
    mode = termios.tcgetattr(slave)
    mode[3] &= ~termios.ECHO
    termios.tcsetattr(slave, termios.TCSANOW, mode)
    assert os.write(master, b'abc\x7fd\rsecond\n') == len(b'abc\x7fd\rsecond\n')
    assert os.read(peer, 2) == b'ab'
    assert os.read(slave, 20) == b'd\n'
    assert os.read(peer, 20) == b'second\n'
    os.write(master, b'discard\x15kept\x04\x04')
    assert os.read(slave, 10) == b'kept'
    assert os.read(slave, 10) == b''
    mode[6][termios.VEOL] = b'!'
    termios.tcsetattr(peer, termios.TCSANOW, mode)
    os.write(master, b'one!two!')
    assert os.read(slave, 10) == b'one!'
    assert os.read(peer, 10) == b'two!'
    tty.setraw(slave)
    block = bytes(range(256))
    for _ in range(70):
        assert os.write(master, block) == len(block)
        assert os.read(peer, len(block)) == block
        assert os.write(slave, block) == len(block)
        assert os.read(master, len(block)) == block
    termios.tcsetwinsize(master, (31, 112))
    assert termios.tcgetwinsize(peer) == (31, 112)
finally:
    os.close(peer)
    os.close(slave)
    os.close(master)

master, slave = os.openpty()
os.close(master)
try:
    assert os.read(slave, 1) == b''
    try:
        os.write(slave, b'x')
    except OSError as error:
        assert error.errno == 5
    else:
        raise AssertionError('write after master close')
finally:
    os.close(slave)
print('private terminal passed')
