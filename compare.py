"""Compare the generated uncompressed 32-bit BMPs without third-party packages."""
import json
import struct
import sys
from pathlib import Path


def load_bmp(path):
    b = path.read_bytes()
    offset = struct.unpack_from('<I', b, 10)[0]
    width, height, planes, bits, compression = struct.unpack_from('<iiHHI', b, 18)
    if b[:2] != b'BM' or width <= 0 or height == 0 or planes != 1 or bits != 32 or compression != 0:
        raise ValueError(f'Unsupported BMP: {path}')
    pitch = width * 4
    rows = [b[offset+y*pitch:offset+(y+1)*pitch] for y in range(abs(height))]
    if any(len(row) != pitch for row in rows):
        raise ValueError(f'Truncated BMP: {path}')
    if height > 0:
        rows.reverse()
    return width, abs(height), b''.join(rows)


def compare(a, b):
    if a[:2] != b[:2]:
        raise ValueError('Image size mismatch')
    w, h = a[:2]
    exact = over2 = over10 = peak = total = 0
    for i in range(0, len(a[2]), 4):
        d = [abs(a[2][i+c]-b[2][i+c]) for c in range(3)]
        m = max(d)
        exact += m == 0
        over2 += m > 2
        over10 += m > 10
        peak = max(peak, m)
        total += sum(d)
    return dict(width=w, height=h, exact_pixels=exact, total_pixels=w*h,
                different_pixels=w*h-exact, pixels_gt2=over2, pixels_gt10=over10,
                max_channel_error=peak, mean_abs_rgb_error=total/(w*h*3))


def main():
    root = Path(sys.argv[1])
    pc = load_bmp(root/'pc'/'frame.bmp')
    results = {name: compare(pc, load_bmp(root/name/'frame.bmp'))
               for name in ('xbox-cold', 'xbox-warm')}
    results['cold_vs_warm'] = compare(load_bmp(root/'xbox-cold'/'frame.bmp'), load_bmp(root/'xbox-warm'/'frame.bmp'))
    # Match only identical checkpoint names, never compare different frames.
    checkpoints = {}
    for ref in sorted((root/'pc').glob('frame-*.bmp')):
        checkpoint = {}
        for name in ('xbox-cold', 'xbox-warm'):
            guest = root/name/ref.name
            checkpoint[name] = compare(load_bmp(ref), load_bmp(guest)) if guest.is_file() else None
        checkpoints[ref.name] = checkpoint
    if checkpoints:
        results['checkpoints'] = checkpoints
    report = json.dumps(results, indent=2)
    (root/'image-comparison.json').write_text(report+'\n', encoding='utf-8')
    print(report)
    # Report differences rather than silently treating a tolerance as correctness.
    return 0

if __name__ == '__main__':
    sys.exit(main())
