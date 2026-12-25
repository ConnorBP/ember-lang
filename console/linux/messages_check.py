#!/usr/bin/env python3
# console/linux/messages_check.py - helper of test_messages.sh: looks at a window PPM (P6) of ember_pocket_native.
#   messages_check.py panel FILE X Y W H    -> prints the number of title-coloured (amber) pixels in the rectangle and the number of
#                                              near-white pixels (the panel's title and text); the game carts of the test use neither
#   messages_check.py same A B              -> prints 1 when the two files hold the same pixels, else 0
import sys


def read_ppm(path):
    with open(path, 'rb') as f:
        data = f.read()
    parts = data.split(b'\n', 3)
    if parts[0] != b'P6':
        raise SystemExit('not a P6 file: ' + path)
    w, h = map(int, parts[1].split())
    return w, h, parts[3]


def main(argv):
    if argv[1] == 'panel':
        w, h, px = read_ppm(argv[2])
        x0, y0, rw, rh = map(int, argv[3:7])
        amber = white = 0
        for y in range(max(0, y0), min(h, y0 + rh)):
            row = y * w * 3
            for x in range(max(0, x0), min(w, x0 + rw)):
                r, g, b = px[row + x * 3], px[row + x * 3 + 1], px[row + x * 3 + 2]
                if r >= 190 and 140 <= g <= 235 and b <= 150 and r - b >= 100:
                    amber += 1
                if r >= 225 and g >= 225 and b >= 225:
                    white += 1
        print(amber, white)
    elif argv[1] == 'same':
        print(1 if read_ppm(argv[2]) == read_ppm(argv[3]) else 0)
    else:
        raise SystemExit('usage')


if __name__ == '__main__':
    main(sys.argv)
