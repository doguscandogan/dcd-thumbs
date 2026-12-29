# DCD Thumbs

See your design files in Windows Explorer without opening them. Free for personal and commercial use, open source, no settings, no network access.

| Format | What you see |
|---|---|
| **PSD, PSB, PSDT** | The full image, sharp at large icon sizes. RGB, CMYK and grayscale (through the file's own colour profile), indexed, bitmap, 8 and 16 bit, transparency |
| **AI, AIT** | The first artboard, or the stored preview for older files |
| **PDF** | The first page |
| **SVG, SVGZ** | The drawing, including text and common CSS |
| **EPS, INDD, INDT, Sketch, KRA, ORA** | The preview stored inside the file |

Dark artwork on a transparent background gets white behind it, and white artwork a gray checkerboard, so both stay visible in either Windows theme.

## Install

Windows 10 or 11, 64-bit Intel or AMD (x64).

1. Download the zip from **Releases** and extract all of it.
2. Double-click `Install.cmd` and accept the administrator prompt.
3. Press F5 in open folders. Keep View set to medium icons or larger.

Windows may warn you because the files are not signed.

A format that another program already handles for all users is left alone. To choose formats or take them over, open PowerShell as administrator in the extracted folder:

```powershell
Set-ExecutionPolicy -Scope Process Bypass
.\install.ps1 -Formats .psd,.psb,.ai
.\install.ps1 -Force
```

The first line allows scripts in that window only. Some programs, PowerToys for example, can register for your user account only. Windows prefers those, so the installer tells you and you turn the format off in that program.

To remove it, double-click `Uninstall.cmd`. With `-Force`, the previous handlers are put back.

## Limits

- EPS, INDD and older AI files saved without a preview keep their normal icon, and so do EPS files with only a WMF or EPSI preview.
- AI files saved without "Create PDF Compatible File" show the small preview Illustrator stores, or its notice page.
- PDF and AI files are drawn by Windows' own PDF engine, which leaves out a few kinds of images (JPEG 2000 ones about once in 500 times) and, rarely, text or a fill, shows some CMYK colours duller than Adobe apps, draws the titles in about 1 in 200 PDFs with another font, and ignores some masks and blend modes, so a background can be too dark or colours wrong. A nearly blank page can get a checkerboard border at small sizes.
- PDFs with a password keep their normal icon, and so do PDFs with AES-256 editing restrictions, which Windows' PDF engine does not open.
- White artwork in EPS and older AI files is on white, as in the stored preview, so it can look blank.
- Very large files (PDF, Sketch, KRA and ORA over 400 MB, SVG over 32 MB) and drawings that need more than 10 seconds or 2 GB of memory keep their normal icon, or come out incomplete. AI files show the stored preview then, if they have one.
- PSDs saved without "Maximize Compatibility" have no full image inside, so they show the small preview, or nothing. So do the rare PSDs whose full image is ZIP-compressed.
- An animated SVG shows a still. Shapes in it can overlap, be out of place or have another colour. CSS that depends on the page (media queries, positions set in CSS) is ignored. Mixed and calculated colours are approximate, and a few fonts, such as Arial Narrow, are replaced.
- HTML inside an SVG is not drawn. So angular gradients from Figma are missing, and some draw.io files show the line "Viewer does not support full SVG 1.1". Text is wrong in old Asian encodings, such as Shift_JIS.
- Lab, multichannel, duotone and 32-bit PSDs use the small preview Photoshop stores in the file.
- Inside a OneDrive folder, Windows asks OneDrive for the thumbnail instead of this program. OneDrive handles PSD, PDF and SVG, but EPS, Sketch and older AI files stay without one there. Copies outside OneDrive work.
- KRA and ORA files show the picture stored inside. A few hold one that does not match the canvas, and Krita files in an HDR colour space look gray.
- A completely transparent file, such as an empty Krita template, keeps its normal icon.
- INDD has been tested with only two real files that have a preview (InDesign CS2 and CS6). About 1 in 400 may keep its normal icon because of how the preview is stored. Reports are welcome.

## Privacy and safety

The DLL reads the file Explorer hands it and returns a picture. It does not use the network, does not collect anything and does not write files. Images that an SVG links to are not opened. Windows runs it outside Explorer. PDFs, SVGs and embedded previews are drawn by `DcdThumbsWorker.exe`, a helper that starts for one picture, has a time and memory limit, and then exits, so a bad file cannot take Explorer down.

## Build

Needs Visual Studio 2022 or newer with "Desktop development with C++", and Rust 1.89 or newer. The first build downloads the Rust libraries.

```bat
build.cmd
```

`build.cmd test` also builds `build\test.exe`, which draws the files you give it and then feeds the decoders damaged copies: `build\test.exe <output folder> <seconds> <files>`. `python tests\run.py` then draws a small file of every supported kind and checks the colours. GitHub runs all of this, and an install and uninstall, for every change.

- `src/main.cpp`: the Explorer side
- `src/psd.cpp`: PSD and PSB
- `src/colour.cpp`, `src/image.cpp`: colour profiles and backgrounds
- `src/documents.cpp`: finds what to draw in the other formats
- `src/launch.cpp`, `src/worker.cpp`: starts the helper program that draws it, and that program
- `render/`: SVG drawing ([resvg](https://github.com/linebender/resvg)) and zip reading, in Rust

## Code signing

Releases are not signed yet.

## Credits

The code was written with Claude (Anthropic). No code was copied from other thumbnail projects. These were read along the way:

- [psd-thumbnail-provider](https://github.com/Agamnentzar/psd-thumbnail-provider) by Agamnentzar: source code, before writing the PSD part.
- [resvg and usvg](https://github.com/linebender/resvg): source code, to use the library. It draws the SVGs.
- [ai-psd-thumbnails](https://github.com/teexiii/ai-psd-thumbnails) and [SageThumbs-2k](https://github.com/LunarWerxs/SageThumbs-2k): READMEs, to see which formats they cover and how.
- [PowerToys File Explorer add-ons](https://learn.microsoft.com/en-us/windows/powertoys/file-explorer): documentation, to avoid conflicts.

The libraries inside the helper program are listed in `THIRD-PARTY-NOTICES.txt`.

MIT licence. Provided as is, without a promise of support.
