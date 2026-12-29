"""Makes a small file of every supported kind, draws it and checks the colours. Needs Python with Pillow.
Usage: build.cmd test, then python tests/run.py"""
import base64, gzip, io, itertools, os, struct, subprocess, sys, tempfile, zipfile
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
TEST = os.path.join(HERE, '..', 'build', 'test.exe')
W, H = 40, 30
MODES = {'gray': (1, 1), 'rgb': (3, 3), 'cmyk': (4, 4)}  # number in the file, colour channels
INK = {'gray': [90], 'rgb': [200, 60, 30], 'cmyk': [255, 0, 0, 255]}  # cmyk: 255 is no ink
WANT = {'gray': (90, 90, 90), 'rgb': (200, 60, 30), 'cmyk': (228, 36, 26)}  # cmyk: as Windows' SWOP profile


def profile(mode):
    """A small valid profile with a gamma of 1, so that using it is easy to tell from ignoring it."""
    def xyz(*v):
        return b'XYZ ' + bytes(4) + struct.pack('>iii', *(round(x * 65536) for x in v))
    white, curve = (0.9642, 1, 0.8249), b'curv' + bytes(4) + struct.pack('>IHH', 1, 0x0100, 0)
    name = {'gray': b'gray\0', 'rgb': b'sRGB (linear)\0'}[mode]
    parts = {b'cprt': b'text' + bytes(4) + b'none\0', b'wtpt': xyz(*white),
             b'desc': b'desc' + bytes(4) + struct.pack('>I', len(name)) + name + bytes(78)}
    parts |= {b'kTRC': curve} if mode == 'gray' else {
        b'rXYZ': xyz(0.4360, 0.2225, 0.0139), b'gXYZ': xyz(0.3851, 0.7169, 0.0971), b'bXYZ': xyz(0.1431, 0.0606, 0.7141),
        b'rTRC': curve, b'gTRC': curve, b'bTRC': curve}
    tags, body, at = b'', b'', 128 + 4 + 12 * len(parts)
    for key, data in parts.items():
        data += bytes(-len(data) % 4)
        tags += key + struct.pack('>II', at + len(body), len(data))
        body += data
    head = bytearray(128)
    head[0:4] = struct.pack('>I', at + len(body))
    head[8:12] = b'\x02\x10\0\0'
    head[12:24] = b'mntr' + mode.upper().encode().ljust(4) + b'XYZ '
    head[36:40] = b'acsp'
    head[68:80] = xyz(*white)[8:]
    return bytes(head) + struct.pack('>I', len(parts)) + tags + body


def packbits(row):
    """Eight bytes as they are, then eight equal ones as a run, and so on."""
    return b''.join(bytes([249, row[i]]) if i % 16 else b'\7' + row[i:i + 8] for i in range(0, len(row), 8))


def psd(mode, depth, packed, alpha, big, icc):
    number, colours = MODES[mode]
    planes = [bytes([v]) for v in INK[mode]]
    if alpha:  # half visible, blended onto white as Photoshop does
        planes = [bytes([(v[0] * 128 + 255 * 127) // 255]) for v in planes] + [b'\x80']
    rows = [p * (W * depth // 8) for p in planes for _ in range(H)]
    size = '>Q' if big else '>I'
    resources = b'8BIM' + struct.pack('>HHI', 1039, 0, len(icc)) + icc + bytes(len(icc) % 2) if icc else b''
    layers = struct.pack(size, 2) + struct.pack('>h', -1 if alpha else 0)
    if depth == 16:  # Photoshop keeps the layers of these in a block of their own
        layers = struct.pack(size, 0) + bytes(4) + b'8BIMLr16' + layers
    data = b'\0\1' + b''.join(struct.pack('>I' if big else '>H', len(packbits(r))) for r in rows) + b''.join(map(packbits, rows)) \
        if packed else b'\0\0' + b''.join(rows)
    return b'8BPS' + struct.pack('>H6xHIIHH', 2 if big else 1, len(planes), H, W, depth, number) + bytes(4) \
        + struct.pack('>I', len(resources)) + resources + struct.pack(size, len(layers)) + layers + data


def psd_cases():
    linear = {'gray': (160,) * 3, 'rgb': (228, 133, 96)}  # WANT, read as linear light
    for mode, depth, packed, alpha, big, icc in itertools.product(MODES, (8, 16), (0, 1), (0, 1), (0, 1), (0, 1)):
        if icc and mode not in linear:
            continue
        name = f'{mode} {depth} bit{" packed" * packed}{" alpha" * alpha}{" profile" * icc}.{"psb" if big else "psd"}'
        want = linear[mode] if icc else WANT[mode]
        yield name, psd(mode, depth, packed, alpha, big, profile(mode) if icc else b''), (*want, 128 if alpha else 255)


RED, GREEN, WHITE = (200, 40, 30, 255), (30, 150, 60, 255), (255, 255, 255, 255)


def picture(colour, kind, size=(64, 48)):
    f = io.BytesIO()
    im = Image.new('RGBA', size, colour)
    im.save(f, 'PNG') if kind == 'PNG' else im.convert('RGB').save(f, kind, quality=95)
    return f.getvalue()


def flat_psd(number, depth, channels, data, w=W, h=H, palette=b'', alpha=False, **resources):
    ids = {'preview': 1036, 'clear': 1047, 'version': 1057}
    res = b''.join(b'8BIM' + struct.pack('>HHI', ids[k], 0, len(d)) + d + bytes(len(d) % 2) for k, d in resources.items())
    return b'8BPS' + struct.pack('>H6xHIIHH', 1, channels, h, w, depth, number) + struct.pack('>I', len(palette)) + palette \
        + struct.pack('>I', len(res)) + res + struct.pack('>IIh', 6, 2, -1 if alpha else 1) + b'\0\0' + data


def special_psd_cases():
    green, white = (bytes(28) + picture(c, 'JPEG') for c in (GREEN, WHITE))
    dots, red = W * H, b''.join(bytes([v]) * (W * H) for v in RED[:3])
    yield 'cut off.psd', flat_psd(3, 8, 3, red[:-9], preview=green), GREEN
    yield 'duotone.psd', flat_psd(8, 8, 1, bytes(dots), preview=green), GREEN
    yield 'lab.psd', flat_psd(9, 8, 3, red, preview=green), GREEN
    yield 'not merged.psd', flat_psd(3, 8, 3, red, version=bytes(5)), None
    yield 'not merged, preview.psd', flat_psd(3, 8, 3, red, version=bytes(5), preview=green), GREEN
    yield 'transparent.psd', flat_psd(3, 8, 4, b'\xff' * 3 * dots + bytes(dots), alpha=True, preview=white), None
    yield 'not from photoshop.psd', flat_psd(3, 8, 4, red + b'\x80' * dots), (*RED[:3], 128)
    yield 'saved selection.psd', flat_psd(3, 8, 4, red + b'\x80' * dots, version=b'\0\0\0\1\1'), RED
    palette = b''.join(bytes([v]) * 256 for v in RED[:3])
    yield 'wrong profile.psd', psd('cmyk', 8, 0, 0, 0, profile('rgb')), (*WANT['cmyk'], 255)
    yield 'indexed.psd', flat_psd(2, 8, 1, b'\7' * dots, palette=palette, clear=b'\0\6'), RED
    yield 'indexed transparent.psd', flat_psd(2, 8, 1, b'\7' * dots, palette=palette, clear=b'\0\7'), None
    yield 'bitmap.psd', flat_psd(0, 1, 1, b'\xff' * (dots // 8)), (0, 0, 0, 255)
    # Column 128 of 256 covers 1000.5 to 1008.3 of 2001, and the edge is at 1004.
    edge = b''.join((bytes([a]) * 1004 + bytes([b]) * 997) * 20 for a, b in zip(RED[:3], GREEN))
    yield 'large.psd', flat_psd(3, 8, 3, edge, 2001, 20), (106, 101, 47, 255)
    edge = b''.join(bytes([a]) * 20 * 1004 + bytes([b]) * 20 * 997 for a, b in zip(RED[:3], GREEN))
    yield 'tall.psd', flat_psd(3, 8, 3, edge, 20, 2001), (106, 101, 47, 255)


def pdf(drawing, comment=b''):
    """A 200 x 100 page, and an empty one."""
    objects = [b'<</Type/Catalog/Pages 2 0 R>>', b'<</Type/Pages/Kids[3 0 R 5 0 R]/Count 2>>',
               b'<</Type/Page/Parent 2 0 R/MediaBox[0 0 200 100]/Contents 4 0 R/Resources<<>>>>',
               b'<</Length %d>>stream\n%s\nendstream' % (len(drawing), drawing),
               b'<</Type/Page/Parent 2 0 R/MediaBox[0 0 200 100]/Resources<<>>>>']
    out, at = b'%PDF-1.5\n' + comment, []
    for n, o in enumerate(objects, 1):
        at.append(len(out))
        out += b'%d 0 obj%s endobj\n' % (n, o)
    table = b''.join(b'%010d 00000 n \n' % a for a in at)
    return out + b'xref\n0 6\n0000000000 65535 f \n' + table + b'trailer<</Size 6/Root 1 0 R>>\nstartxref\n%d\n%%%%EOF' % len(out)


def xmp(colour, tag=b'xmpGImg', size=(64, 48)):
    text = base64.b64encode(picture(colour, 'JPEG', size))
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
    yield 'unknown variable.svg', b'<svg xmlns="http://www.w3.org/2000/svg" width="40" height="30" fill="#c8281e"><rect width="40" height="30" fill="var(--a)"/></svg>', RED
    yield 'text.svg', svg(b'fill:none', '<text x="-10" y="50" font-size="99" font-family="Arial" fill="#c8281e">\u25a0</text>'.encode()), RED
    yield 'dark.svg', svg(b'fill:none', b'<rect width="40" height="9"/>'), WHITE  # the middle shows what is behind it
    yield 'light.svg', svg(b'fill:none', b'<rect width="40" height="9" fill="#fff"/>'), (116, 116, 116, 255)
    yield 'linked file.svg', svg(b'fill:none', b'<image href="plain.svg" width="40" height="30"/>'), None
    yield 'background.svg', b'<svg xmlns="http://www.w3.org/2000/svg" width="40" height="30" style="background: #c8281e"><path d="M0 0h9v9"/></svg>', RED
    yield 'no size.svg', b'<svg xmlns="http://www.w3.org/2000/svg"><rect x="900" y="-90" width="40" height="30" fill="#c8281e"/></svg>', RED
    yield 'faint.svg', svg(b'opacity:.1'), (229, 229, 229, 255)
    yield 'empty.svg', svg(b'fill:none'), None
    yield 'bomb.svgz', gzip.compress(svg(fill, b' ' * (40 << 20))), None

    red_page = b'0.7843 0.1569 0.1176 rg 0 0 200 100 re f'
    yield 'page.pdf', pdf(red_page), RED
    yield 'broken.pdf', pdf(red_page)[:60], None
    yield 'page.ai', pdf(red_page, b'%Adobe Illustrator\n'), RED
    yield 'white logo.ai', pdf(b'1 g 80 30 40 40 re f', b'%Adobe Illustrator\n'), WHITE
    yield 'white logo.pdf', pdf(b'1 g 80 30 40 40 re f'), WHITE
    yield 'white logo, gray dot.pdf', pdf(b'1 g 80 30 40 40 re f .5 g 100 60 .5 .5 re f'), WHITE
    yield 'white boxes.ai', pdf(b'1 g 20 20 160 60 re f 0 g 20 5 60 6 re f', b'%Adobe Illustrator\n'), WHITE
    yield 'stored preview.ai', pdf(red_page, b'%Adobe Illustrator\n' + xmp(GREEN).replace(b'\n', b'') + b'\n'), RED

    previews = (xmp(GREEN) + xmp(RED, size=(128, 96))).replace(b'\n', b'')
    notice = previews + b' ' * 5000 + b'<dc:format>application/vnd.adobe.illustrator\n'  # saved without PDF content
    yield 'notice.ai', pdf(red_page, b'%Adobe Illustrator <x:xmpmeta>' + notice), GREEN
    yield 'placed notice.pdf', pdf(red_page, b'%' + b' ' * 5000 + b'<x:xmpmeta>' + notice), RED
    yield 'broken.ai', pdf(red_page, b'%Adobe Illustrator\n' + xmp(GREEN).replace(b'\n', b'') + b'\n')[:-200], GREEN
    placed = b'%' + b' ' * 5000 + b'Adobe Illustrator' + xmp(GREEN).replace(b'\n', b'') + b'\n'
    yield 'placed picture.pdf', pdf(red_page, placed)[:-200], None

    yield 'preview.eps', b'%!PS-Adobe-3.1 EPSF-3.0\n' + xmp(RED), RED
    yield 'two previews.eps', b'%!PS-Adobe-3.1 EPSF-3.0\n' + xmp(GREEN) + xmp(RED, size=(128, 96)), RED
    yield 'attribute.eps', b'%!PS-Adobe-3.1 EPSF-3.0\n<rdf:li xmpGImg:image="' + base64.b64encode(picture(RED, 'JPEG')) + b'"/>', RED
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
    cases = [*psd_cases(), *special_psd_cases(), *document_cases()]
    bad = 0
    with tempfile.TemporaryDirectory() as tmp:
        files = [os.path.join(tmp, name) for name, _, _ in cases]
        for path, (_, content, _) in zip(files, cases):
            with open(path, 'wb') as f:
                f.write(content)
        # A few seconds of damaged copies follow the pictures.
        result = subprocess.run([TEST, tmp, '10', *files], cwd=tmp, capture_output=True, text=True)
        if 'no crash; live objects 0;' not in result.stdout:
            sys.exit(f'test.exe stopped with code {result.returncode:#x}\n{result.stdout[-500:]}')
        for i, (name, _, want) in enumerate(cases, 1):
            got = corner = None
            if os.path.exists(path := os.path.join(tmp, f'{i}.png')):
                im = Image.open(path).convert('RGBA')
                got, corner = im.getpixel((im.width // 2, im.height // 2)), im.getpixel((1, 1))
            right = got == want if None in (got, want) else max(abs(a - b) for a, b in zip(got, want)) <= 4
            if name in ('white logo.ai', 'white logo.pdf', 'white logo, gray dot.pdf', 'white boxes.ai'):  # only a logo has to be on the checkerboard
                right = right and (corner[0] in (92, 116)) == name.startswith('white logo')
            if name == 'plain.svg':
                right = right and im.size == (256, 192)
            if not right:
                bad += 1
                print('wrong:', name, 'got', got, 'want', want)
        print(result.stdout.splitlines()[-1])
    print(f'{len(cases) - bad} of {len(cases)} right')
    sys.exit(bad > 0)


main()
