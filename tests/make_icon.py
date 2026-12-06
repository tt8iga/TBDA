"""Create the original tessera mark as an ICO using only the standard library."""
import pathlib
import struct
import zlib

def png(n):
    vertices = [
        ([(8, 16), (16, 10), (30, 20), (22, 26)], (249, 166, 132)),
        ([(22, 27), (30, 21), (44, 31), (36, 37)], (196, 174, 241)),
        ([(12, 29), (20, 23), (34, 33), (26, 39)], (126, 211, 189)),
    ]
    def inside(x, y, polygon):
        return all((b[0] - a[0]) * (y - a[1]) - (b[1] - a[1]) * (x - a[0]) >= 0
                   for a, b in zip(polygon, polygon[1:] + polygon[:1]))
    def color(x, y):
        if (max(5 - x, 0, x - 47)**2 + max(5 - y, 0, y - 47)**2) > 25:
            return (0, 0, 0, 0)
        for shape, fill in reversed(vertices):
            if inside(x, y, shape):
                return (*fill, 255)
        return (34, 29, 42, 255)
    pixels = bytearray()
    for y in range(n):
        pixels.append(0)
        for x in range(n):
            samples = [color((x + a) * 52 / n, (y + b) * 52 / n)
                       for a in (.125, .375, .625, .875) for b in (.125, .375, .625, .875)]
            pixels.extend(sum(p[c] for p in samples) // 16 for c in range(4))
    def chunk(kind, payload):
        return struct.pack('>I', len(payload)) + kind + payload + struct.pack('>I', zlib.crc32(kind + payload))
    return (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', n, n, 8, 6, 0, 0, 0))
            + chunk(b'IDAT', zlib.compress(pixels, 9)) + chunk(b'IEND', b''))

sizes = [16, 24, 32, 48, 64, 128, 256]
images = [png(n) for n in sizes]
offset = 6 + 16 * len(sizes)
entries = bytearray(struct.pack('<HHH', 0, 1, len(sizes)))
for n, image in zip(sizes, images):
    entries += struct.pack('<BBBBHHII', n % 256, n % 256, 0, 0, 1, 32, len(image), offset)
    offset += len(image)
pathlib.Path(__file__).resolve().parents[1].joinpath('src/tbda.ico').write_bytes(entries + b''.join(images))
