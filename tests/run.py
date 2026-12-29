"""Draws small PSD and PSB files in every supported combination and checks the colours. Needs Python with Pillow.
Usage: build.cmd test, then python tests/run.py"""
import itertools, os, struct, subprocess, sys, tempfile
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
TEST = os.path.join(HERE, '..', 'build', 'test.exe')
W, H = 40, 30
MODES = {'gray': (1, 1), 'rgb': (3, 3), 'cmyk': (4, 4), 'duotone': (8, 1)}  # number in the file, colour channels
INK = {'gray': [90], 'rgb': [200, 60, 30], 'cmyk': [255, 0, 0, 255], 'duotone': [90]}  # cmyk: 255 is no ink
WANT = {'gray': (90, 90, 90), 'rgb': (200, 60, 30), 'cmyk': (255, 0, 0), 'duotone': (90, 90, 90)}


def gray_profile():
    """A small valid profile: gray with a gamma of 1, so that using it is easy to tell from ignoring it."""
    curve = b'curv' + bytes(4) + struct.pack('>IHH', 1, 0x0100, 0)
    white = b'XYZ ' + bytes(4) + struct.pack('>iii', 0xF6D6, 0x10000, 0xD32D)
    name = b'desc' + bytes(4) + struct.pack('>I', 5) + b'gray\0' + bytes(78)
    rights = b'text' + bytes(4) + b'none\0'
    tags, body, at = b'', b'', 128 + 4 + 4 * 12
    for key, data in ((b'cprt', rights), (b'desc', name), (b'wtpt', white), (b'kTRC', curve)):
        data += bytes(-len(data) % 4)
        tags += key + struct.pack('>II', at + len(body), len(data))
        body += data
    head = bytearray(128)
    head[0:4] = struct.pack('>I', at + len(body))
    head[8:12] = b'\x02\x10\0\0'
    head[12:24] = b'mntrGRAYXYZ '
    head[36:40] = b'acsp'
    head[68:80] = struct.pack('>iii', 0xF6D6, 0x10000, 0xD32D)
    return bytes(head) + struct.pack('>I', 4) + tags + body


def packbits(row):
    return b''.join(bytes([len(row[i:i + 128]) - 1]) + row[i:i + 128] for i in range(0, len(row), 128))


def psd(mode, depth, packed, alpha, big, icc):
    number, colours = MODES[mode]
    planes = [bytes([v]) for v in INK[mode]]
    if alpha:  # half visible, blended onto white as Photoshop does
        planes = [bytes([(v[0] * 128 + 255 * 127) // 255]) for v in planes] + [b'\x80']
    rows = [p * (W * depth // 8) for p in planes for _ in range(H)]
    size = '>Q' if big else '>I'
    resources = b'8BIM' + struct.pack('>HHI', 1039, 0, len(icc)) + icc + bytes(len(icc) % 2) if icc else b''
    layers = struct.pack(size, 2) + struct.pack('>h', -1 if alpha else 0)
    data = b'\0\1' + b''.join(struct.pack('>I' if big else '>H', len(packbits(r))) for r in rows) + b''.join(map(packbits, rows)) \
        if packed else b'\0\0' + b''.join(rows)
    return b'8BPS' + struct.pack('>H6xHIIHH', 2 if big else 1, len(planes), H, W, depth, number) + bytes(4) \
        + struct.pack('>I', len(resources)) + resources + struct.pack(size, len(layers)) + layers + data


def main():
    icc = gray_profile()
    cases = [c for c in itertools.product(MODES, (8, 16), (0, 1), (0, 1), (0, 1), (0, 1)) if not c[5] or c[0] == 'gray']
    bad = 0
    with tempfile.TemporaryDirectory() as tmp:
        files = []
        for i, (mode, depth, packed, alpha, big, profile) in enumerate(cases):
            files.append(os.path.join(tmp, f'{i}.{"psb" if big else "psd"}'))
            with open(files[-1], 'wb') as f:
                f.write(psd(mode, depth, packed, alpha, big, icc if profile else b''))
        result = subprocess.run([TEST, tmp, '3', *files], capture_output=True, text=True)
        if 'no crash' not in result.stdout:
            sys.exit(f'test.exe stopped with code {result.returncode:#x}\n{result.stdout[-500:]}')
        for i, case in enumerate(cases):
            try:
                got = Image.open(os.path.join(tmp, f'{i + 1}.png')).convert('RGBA').getpixel((W // 2, H // 2))
            except OSError:
                got = None
            want = (*((160,) * 3 if case[5] else WANT[case[0]]), 128 if case[3] else 255)
            if not got or max(abs(a - b) for a, b in zip(got, want)) > 4:
                bad += 1
                print('wrong', dict(zip(('mode', 'depth', 'packed', 'alpha', 'big', 'profile'), case)), 'got', got, 'want', want)
    print(f'{len(cases) - bad} of {len(cases)} right')
    sys.exit(bad > 0)


main()
