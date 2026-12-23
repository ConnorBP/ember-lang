#!/usr/bin/env python3
"""A reader of Standard MIDI Files that shares nothing with the writer: usage midi_read.py file.mid [more.mid ...].
Checks the header, every track's end marker, that every note-on is ended exactly once, and prints a summary line per file.
Exit 1 on any problem."""
import struct, sys

def read(path):
    d = open(path, 'rb').read()
    if d[:4] != b'MThd' or struct.unpack('>I', d[4:8])[0] != 6:
        raise ValueError('no header')
    fmt, n, ppq = struct.unpack('>HHH', d[8:14])
    p = 14
    notes = []
    names = []
    for t in range(n):
        if d[p:p + 4] != b'MTrk':
            raise ValueError('no track %d' % t)
        ln = struct.unpack('>I', d[p + 4:p + 8])[0]
        p += 8
        end = p + ln
        if end > len(d):
            raise ValueError('track %d runs past the file' % t)
        tick = 0
        run = 0
        held = {}
        ended = False
        while p < end:
            dt = 0
            while True:
                b = d[p]; p += 1
                dt = (dt << 7) | (b & 0x7F)
                if not b & 0x80:
                    break
            tick += dt
            st = d[p]
            if st == 0xFF:
                typ = d[p + 1]; l = d[p + 2]
                body = d[p + 3:p + 3 + l]
                p += 3 + l
                if typ == 0x03: names.append(body.decode('latin1'))
                if typ == 0x2F: ended = True
                continue
            if st & 0x80:
                run = st; p += 1
            else:
                st = run
            kind = st & 0xF0; ch = st & 0x0F
            if kind in (0x80, 0x90):
                pitch, vel = d[p], d[p + 1]; p += 2
                if kind == 0x90 and vel > 0:
                    if (ch, pitch) in held:
                        raise ValueError('note %d on twice on channel %d at %d' % (pitch, ch, tick))
                    held[(ch, pitch)] = tick
                else:
                    if (ch, pitch) not in held:
                        raise ValueError('note %d ended without a start on channel %d at %d' % (pitch, ch, tick))
                    notes.append((t, ch, pitch, held.pop((ch, pitch)), tick))
            elif kind in (0xC0, 0xD0):
                p += 1
            else:
                p += 2
        if held:
            raise ValueError('track %d leaves %d notes on' % (t, len(held)))
        if not ended:
            raise ValueError('track %d has no end marker' % t)
    if p != len(d):
        raise ValueError('bytes after the last track')
    return fmt, n, ppq, names, notes

bad = 0
for f in sys.argv[1:]:
    try:
        fmt, n, ppq, names, notes = read(f)
        chans = sorted(set(x[1] for x in notes))
        long = sum(1 for x in notes if x[4] <= x[3])
        if long: raise ValueError('%d notes with no length' % long)
        print('OK %s: format %d, %d tracks, %d ticks a beat, %d notes, channels %s, tracks %s' % (f, fmt, n, ppq, len(notes), chans, ','.join(names)))
    except Exception as e:
        bad += 1
        print('FAIL %s: %s' % (f, e))
sys.exit(1 if bad else 0)
