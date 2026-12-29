"""Makes a small file of every supported kind, draws it and checks the colours. Needs Python with Pillow.
Usage: build.cmd test, then python tests/run.py"""
import base64, gzip, io, itertools, os, struct, subprocess, sys, tempfile, zipfile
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


def psd_cases():
    icc = gray_profile()
    for mode, depth, packed, alpha, big, profile in itertools.product(MODES, (8, 16), (0, 1), (0, 1), (0, 1), (0, 1)):
        if profile and mode != 'gray':
            continue
        name = f'{mode} {depth} bit{" packed" * packed}{" alpha" * alpha}{" profile" * profile}.{"psb" if big else "psd"}'
        want = (160,) * 3 if profile else WANT[mode]
        yield name, psd(mode, depth, packed, alpha, big, icc if profile else b''), (*want, 128 if alpha else 255)


RED, GREEN, WHITE = (200, 40, 30, 255), (30, 150, 60, 255), (255, 255, 255, 255)


def picture(colour, kind):
    f = io.BytesIO()
    im = Image.new('RGBA', (64, 48), colour)
    im.save(f, 'PNG') if kind == 'PNG' else im.convert('RGB').save(f, kind, quality=95)
    return f.getvalue()


def pdf(drawing, comment=b''):
    """One 200 x 100 page."""
    objects = [b'<</Type/Catalog/Pages 2 0 R>>', b'<</Type/Pages/Kids[3 0 R]/Count 1>>',
               b'<</Type/Page/Parent 2 0 R/MediaBox[0 0 200 100]/Contents 4 0 R/Resources<<>>>>',
               b'<</Length %d>>stream\n%s\nendstream' % (len(drawing), drawing)]
    out, at = b'%PDF-1.5\n' + comment, []
    for n, o in enumerate(objects, 1):
        at.append(len(out))
        out += b'%d 0 obj%s endobj\n' % (n, o)
    table = b''.join(b'%010d 00000 n \n' % a for a in at)
    return out + b'xref\n0 5\n0000000000 65535 f \n' + table + b'trailer<</Size 5/Root 1 0 R>>\nstartxref\n%d\n%%%%EOF' % len(out)


def xmp(colour, tag=b'xmpGImg'):
    text = base64.b64encode(picture(colour, 'JPEG'))
    lines = b'&#xA;'.join(text[i:i + 76] for i in range(0, len(text), 76))
    return b'<' + tag + b':image>' + lines + b'</' + tag + b':image>'


def indd(colour, tag):
    """InDesign files are made of 4 KB blocks, and the last 144 bytes of each are not part of the content."""
    content = bytes.fromhex('0606edf5d81d46e5bd31efe7fe74b71d') + b' ' * 3700 + xmp(colour, tag)
    return b''.join(content[i:i + 3952].ljust(3952, b' ') + bytes(139) + b'\x08abc\xe2' for i in range(0, len(content), 3952))


def packed_files(**files):
    f = io.BytesIO()
    with zipfile.ZipFile(f, 'w', zipfile.ZIP_DEFLATED) as z:
        for name, data in files.items():
            z.writestr(name.replace('__', '/') + '.png', data)
    return f.getvalue()


def svg(style, more=b''):
    return b'<svg xmlns="http://www.w3.org/2000/svg" width="40" height="30">' + more + b'<rect width="40" height="30" style="' + style + b'"/></svg>'


def document_cases():
    """Name, content, and the colour in the middle, or None where the normal icon has to stay."""
    fill = b'fill:#c8281e'
    yield 'plain.svg', svg(fill), RED
    yield 'packed.svgz', gzip.compress(svg(fill)), RED
    yield 'utf16.svg', svg(fill).decode().encode('utf-16'), RED
    yield 'variable.svg', svg(b'fill:var(--a)', b'<style>:root{--a:#c8281e}</style>'), RED
    yield 'modern colour.svg', svg(b'fill:rgb(200 40 30 / 100%)'), RED
    yield 'linked file.svg', svg(b'fill:none', b'<image href="file:///C:/Windows/Web/Screen/img100.jpg" width="40" height="30"/>'), None
    yield 'empty.svg', svg(b'fill:none'), None
    yield 'bomb.svgz', gzip.compress(svg(fill, b' ' * (40 << 20))), None

    red_page = b'0.7843 0.1569 0.1176 rg 0 0 200 100 re f'
    yield 'page.pdf', pdf(red_page), RED
    yield 'broken.pdf', pdf(red_page)[:60], None
    yield 'page.ai', pdf(red_page, b'%Adobe Illustrator\n'), RED
    yield 'white logo.ai', pdf(b'1 g 80 30 40 40 re f', b'%Adobe Illustrator\n'), WHITE
    yield 'stored preview.ai', pdf(red_page, b'%Adobe Illustrator\n' + xmp(GREEN).replace(b'\n', b'') + b'\n'), GREEN

    yield 'preview.eps', b'%!PS-Adobe-3.1 EPSF-3.0\n' + xmp(RED), RED
    yield 'no preview.eps', b'%!PS-Adobe-3.1 EPSF-3.0\nshowpage\n', None
    tiff = picture(RED, 'TIFF')
    head = struct.pack('<7IH', 0xC6D3D0C5, 30, 10, 0, 0, 40, len(tiff), 0xFFFF)
    yield 'tiff.eps', head + b'%!PS-Adobe' + tiff, RED
    yield 'cs6.indd', indd(RED, b'xmpGImg'), RED
    yield 'cs2.indd', indd(RED, b'xapGImg'), RED

    yield 'full.kra', packed_files(mergedimage=picture(RED, 'PNG'), preview=picture(GREEN, 'PNG')), RED
    yield 'small.kra', packed_files(preview=picture(RED, 'PNG')), RED
    yield 'empty.kra', packed_files(mergedimage=picture((0, 0, 0, 0), 'PNG')), None
    yield 'thumbnail.ora', packed_files(Thumbnails__thumbnail=picture(RED, 'PNG')), RED
    yield 'preview.sketch', packed_files(previews__preview=picture(RED, 'PNG')), RED
    yield 'no preview.sketch', packed_files(other=picture(RED, 'PNG')), None
    yield 'nothing.pdf', b'', None
    yield 'text.psd', b'not a picture', None


def main():
    cases = [*psd_cases(), *document_cases()]
    bad = 0
    with tempfile.TemporaryDirectory() as tmp:
        files = [os.path.join(tmp, name) for name, _, _ in cases]
        for path, (_, content, _) in zip(files, cases):
            with open(path, 'wb') as f:
                f.write(content)
        # A few seconds of damaged copies follow the pictures.
        result = subprocess.run([TEST, tmp, '10', *files], capture_output=True, text=True)
        if 'no crash; live objects 0;' not in result.stdout:
            sys.exit(f'test.exe stopped with code {result.returncode:#x}\n{result.stdout[-500:]}')
        for i, (name, _, want) in enumerate(cases, 1):
            got = corner = None
            if os.path.exists(path := os.path.join(tmp, f'{i}.png')):
                im = Image.open(path).convert('RGBA')
                got, corner = im.getpixel((im.width // 2, im.height // 2)), im.getpixel((1, 1))
            right = got == want if None in (got, want) else max(abs(a - b) for a, b in zip(got, want)) <= 4
            if name == 'white logo.ai':  # has to be on the checkerboard
                right = right and corner[0] in (92, 116)
            if not right:
                bad += 1
                print('wrong:', name, 'got', got, 'want', want)
        print(result.stdout.splitlines()[-1])
    print(f'{len(cases) - bad} of {len(cases)} right')
    sys.exit(bad > 0)


main()
