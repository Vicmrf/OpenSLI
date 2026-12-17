"""Pixel-exact test of completed-frame ingest, midpoint warping and reset."""
import struct
import subprocess
import sys

black = bytes([0, 0, 0, 255])
red = bytes([255, 0, 0, 255])
green = bytes([0, 255, 0, 255])


def image(x, hud=black):
    return b''.join(red if i == x else hud if i == 6 else black for i in range(7))


def main():
    # Translate by two pixels, leaving the rightmost HUD fixed.
    flow = struct.pack('<hh', 32, 0) * 6 + struct.pack('<hh', -32768, 0)
    a, b, c = image(1), image(3, green), image(0)
    data = a + flow + b + flow + c + flow
    command = [sys.argv[1], '--self-test', '--play', 'post', '--pipe', '--audit',
               '--input', '7', '1', '--motion', '--blend', '--frames', '3',
               '--first', '126', '--cut', '128']
    result = subprocess.run(command, input=data, stdout=subprocess.PIPE, check=True, timeout=40)
    expected = a + image(2, green) + b + c
    if result.stdout != expected:
        raise SystemExit(f'Expected {expected.hex()}, got {result.stdout[:128].hex()}')
    truncated = subprocess.run(command, input=data[:-1], capture_output=True, timeout=40)
    if truncated.returncode != 1 or b'Incomplete input plane' not in truncated.stderr:
        raise SystemExit('Partial motion plane was not rejected')
    print('Motion, HUD, cut, frame ID wrap and truncated-input checks passed')


if __name__ == '__main__':
    main()
