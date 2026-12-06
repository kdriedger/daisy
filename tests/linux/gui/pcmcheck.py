#!/usr/bin/env python3
"""Judge e3's captured PCM by rebuilding the samples the program asked for.

    pcmcheck.py capture.raw CHANNELS

The disk audio driver writes what the device was fed, in the device's format - 44100 Hz, 16-bit,
and whatever channel count SDL picked (it duplicates a mono source, so L == R for every frame).
The program wrote two sawtooths with nothing but integer arithmetic, so the expected bytes are
rebuilt here with nothing but Python:

    wave1  4096 frames, period 128, step 256    -> (i % 128) * 256 - 16384
    wave2  2048 frames, period  64, step 512    -> (i %  64) * 512 - 16384

wave1 goes through waveOutWrite, wave2 through a DirectSound buffer that loops. So the capture
must contain wave1 byte for byte, then wave2 byte for byte at least twice in a row: the mixer
advanced through the program's own memory at the right rate, in the right order, without
resampling, gain or a dropped frame. Anything else fails here rather than being called "sound".
"""
import struct
import sys

RATE = 44100
N1, P1, S1 = 4096, 128, 256
N2, P2, S2 = 2048, 64, 512
LAPS = 2


def wave(n, period, step):
    return [(i % period) * step - 16384 for i in range(n)]


def find(hay, sub, start=0):
    """the first frame index whose samples equal sub, or -1: a list compare, so a near match is no match"""
    n = len(sub)
    for i in range(start, len(hay) - n + 1):
        if hay[i:i + n] == sub:
            return i
    return -1


def main(argv):
    if len(argv) < 3:
        raise SystemExit('usage: pcmcheck.py capture.raw CHANNELS')
    path, ch = argv[1], int(argv[2])
    data = open(path, 'rb').read()
    bad = 0

    def say(ok, what):
        nonlocal bad
        print('%s  %s' % ('ok  ' if ok else 'FAIL', what))
        if not ok:
            bad += 1

    if ch < 1 or ch > 2:
        raise SystemExit('FAIL  %s: %d channels is not a format this test plays' % (path, ch))
    if not data or len(data) % (2 * ch):
        raise SystemExit('FAIL  %s: %d bytes is not whole %d-byte frames' % (path, len(data), 2 * ch))

    frames = [struct.unpack_from('<%dh' % ch, data, o) for o in range(0, len(data), 2 * ch)]
    say(len(frames) >= N1 + N2, '%d frames captured at %d Hz' % (len(frames), RATE))
    if ch == 2:
        split = sum(1 for f in frames if f[0] != f[1])
        say(split == 0, 'a mono source reaches a stereo device as L == R in all %d frames (%d differ)' % (len(frames), split))
    mono = [f[0] for f in frames]

    w1, w2 = wave(N1, P1, S1), wave(N2, P2, S2)
    i1 = find(mono, w1)
    say(i1 >= 0, 'waveOut: 4096 frames of period 128 step 256 are in the capture byte for byte (at frame %d)' % i1)
    if i1 < 0:
        return 1
    i2 = find(mono, w2, i1 + N1)
    say(i2 >= 0, 'DirectSound: 2048 frames of period 64 step 512 follow it in order (at frame %d)' % i2)
    if i2 < 0:
        return 1
    laps = 0
    while mono[i2 + laps * N2:i2 + (laps + 1) * N2] == w2:
        laps += 1
    say(laps >= LAPS, 'the looping buffer comes back round: %d full laps of wave2 in a row' % laps)
    print('      wave2 starts %d frames after wave1 ends' % (i2 - (i1 + N1)))
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
