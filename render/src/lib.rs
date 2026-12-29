//! SVG drawing and zip reading for the C++ side. Never touches the network or other files (apart from installed fonts).
mod css;

use resvg::{tiny_skia, usvg};
use std::io::{Cursor, Read};
use std::panic::{catch_unwind, AssertUnwindSafe};
use std::sync::{Arc, OnceLock};

/// Hands memory to the caller. It is never freed: the program draws one picture and exits.
unsafe fn give(v: Vec<u8>, out: *mut *mut u8, len: *mut usize) {
    let b = v.into_boxed_slice();
    *len = b.len();
    *out = Box::into_raw(b) as *mut u8;
}

fn fonts() -> Arc<usvg::fontdb::Database> {
    static DB: OnceLock<Arc<usvg::fontdb::Database>> = OnceLock::new();
    DB.get_or_init(|| {
        let mut db = usvg::fontdb::Database::new();
        db.load_system_fonts();
        db.set_serif_family("Times New Roman");
        db.set_sans_serif_family("Arial");
        db.set_cursive_family("Comic Sans MS");
        db.set_fantasy_family("Impact");
        db.set_monospace_family("Courier New");
        Arc::new(db)
    })
    .clone()
}

/// Unpacks SVGZ (up to 32 MB) and turns UTF-16 and old single-byte encodings into UTF-8.
fn text(data: &[u8]) -> Option<String> {
    const MAX: u64 = 32 << 20;
    let mut unpacked = Vec::new();
    let mut d = data;
    if d.starts_with(&[0x1f, 0x8b]) {
        flate2::read::GzDecoder::new(d)
            .take(MAX + 1)
            .read_to_end(&mut unpacked)
            .ok()?;
        if unpacked.len() as u64 > MAX {
            return None;
        }
        d = &unpacked;
    }
    let wide = |d: &[u8], f: fn([u8; 2]) -> u16| {
        String::from_utf16_lossy(
            &d[2..]
                .chunks_exact(2)
                .map(|c| f([c[0], c[1]]))
                .collect::<Vec<_>>(),
        )
    };
    Some(if d.starts_with(&[0xff, 0xfe]) {
        wide(d, u16::from_le_bytes)
    } else if d.starts_with(&[0xfe, 0xff]) {
        wide(d, u16::from_be_bytes)
    } else {
        match std::str::from_utf8(d) {
            Ok(s) => s.trim_start_matches('\u{feff}').to_owned(),
            Err(_) => d.iter().map(|&b| b as char).collect(), // Latin-1
        }
    })
}

fn svg(data: &[u8], cx: u32) -> Option<(u32, u32, Vec<u8>)> {
    let source = css::simplify(text(data)?);
    let font = usvg::FontdbResolver::new(fonts);
    let resolvers = usvg::Resolvers {
        image_href: usvg::ImageHrefResolver {
            resolve_data: usvg::ImageHrefResolver::default_data_resolver(),
            // Images linked by path or URL are ignored: a thumbnail must not open other files.
            resolve_string: Box::new(|_, _, _| None),
        },
        font: &font,
    };
    let tree = usvg::Tree::from_str(&source, &usvg::Options::default(), &resolvers).ok()?;
    let (w, h) = (tree.size().width(), tree.size().height());
    let scale = cx as f32 / w.max(h);
    let tw = ((w * scale).round() as u32).clamp(1, cx);
    let th = ((h * scale).round() as u32).clamp(1, cx);
    let mut px = tiny_skia::Pixmap::new(tw, th)?;
    let t = tiny_skia::Transform::from_scale(tw as f32 / w, th as f32 / h);
    resvg::render(&tree, t, &mut px.as_mut());
    Some((tw, th, px.take()))
}

/// Draws an SVG or SVGZ. Output is premultiplied RGBA. Returns 1 on success.
/// # Safety
/// `data` must point to `len` bytes; the other pointers must be valid for writing.
#[no_mangle]
pub unsafe extern "C" fn dcd_svg(
    data: *const u8,
    len: usize,
    cx: u32,
    w: *mut u32,
    h: *mut u32,
    out: *mut *mut u8,
    out_len: *mut usize,
) -> i32 {
    let data = std::slice::from_raw_parts(data, len);
    match catch_unwind(AssertUnwindSafe(|| svg(data, cx))) {
        Ok(Some((tw, th, px))) => {
            *w = tw;
            *h = th;
            give(px, out, out_len);
            1
        }
        _ => 0,
    }
}

fn preview(data: &[u8]) -> Option<Vec<u8>> {
    let mut z = zip::ZipArchive::new(Cursor::new(data)).ok()?;
    // Sketch; Krita and OpenRaster full image, then their small previews.
    for name in [
        "previews/preview.png",
        "mergedimage.png",
        "preview.png",
        "Thumbnails/thumbnail.png",
    ] {
        if let Ok(f) = z.by_name(name) {
            let mut v = Vec::new();
            if f.take(64 << 20).read_to_end(&mut v).is_ok() && v.starts_with(b"\x89PNG") {
                return Some(v);
            }
        }
    }
    None
}

/// Extracts the preview PNG of a zip-based design file. Returns 1 on success.
/// # Safety
/// As for `dcd_svg`.
#[no_mangle]
pub unsafe extern "C" fn dcd_zip_preview(
    data: *const u8,
    len: usize,
    out: *mut *mut u8,
    out_len: *mut usize,
) -> i32 {
    let data = std::slice::from_raw_parts(data, len);
    match catch_unwind(AssertUnwindSafe(|| preview(data))) {
        Ok(Some(v)) => {
            give(v, out, out_len);
            1
        }
        _ => 0,
    }
}
