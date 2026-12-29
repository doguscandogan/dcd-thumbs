//! SVG drawing and zip reading for the C++ side. Never touches the network or other files (apart from installed fonts).
mod css;

use resvg::{tiny_skia, usvg};
use std::collections::HashMap;
use std::io::{Cursor, Read};
use std::panic::{catch_unwind, AssertUnwindSafe};
use std::sync::Arc;
use usvg::roxmltree::Document;

/// Hands memory to the caller. It is never freed: the program draws one picture and exits.
unsafe fn give(v: Vec<u8>, out: *mut *mut u8, len: *mut usize) {
    let b = v.into_boxed_slice();
    *len = b.len();
    *out = Box::into_raw(b) as *mut u8;
}

/// The installed fonts, under the names that browsers know them by.
fn fonts() -> Arc<usvg::fontdb::Database> {
    let mut found = usvg::fontdb::Database::new();
    found.load_system_fonts();
    let mut db = usvg::fontdb::Database::new();
    db.set_monospace_family("Consolas");
    // Names are added to a face, not faces to the list: a character that no font has is looked up in every face.
    for mut f in found.faces().cloned() {
        let (name, lang) = f.families[0].clone();
        // To fontdb "Arial Black" (Arial-Black) is Arial with weight 900. Bold and italic have no name of their own.
        if let Some((base, style)) = f.post_script_name.split_once('-') {
            let style = style.trim_end_matches("Italic");
            if base == name.replace(' ', "") && !matches!(style, "" | "Bold") {
                f.families.push((format!("{name} {style}"), lang));
            }
        }
        // Names that browsers map to another font when it is not installed.
        for (other, real) in [
            ("Helvetica", "Arial"),
            ("Courier", "Courier New"),
            ("system-ui", "Segoe UI"),
        ] {
            if name == real && !found.faces().any(|f| f.families[0].0 == other) {
                f.families.push((other.into(), lang));
            }
        }
        // CSS ignores the case of names, fontdb does not.
        for (name, lang) in f.families.clone() {
            f.families.push((name.to_lowercase(), lang));
        }
        db.push_face_info(f);
    }
    Arc::new(db)
}

extern "system" {
    fn MultiByteToWideChar(page: u32, _: u32, s: *const u8, n: i32, out: *mut u16, max: i32)
        -> i32;
}

/// Decodes text whose XML declaration names a Windows or ISO encoding, such as windows-1254.
fn named(d: &[u8]) -> Option<String> {
    let head = String::from_utf8_lossy(&d[..d.len().min(200)]).to_lowercase();
    let page = |name: &str, base: u32| {
        let (n, _) = head.split_once(name)?.1.split_once(['"', '\''])?;
        Some(base + n.parse::<u16>().ok()? as u32)
    };
    let page = page("windows-", 0).or_else(|| page("iso-8859-", 28590))?;
    let mut w = vec![0; d.len()];
    let len = d.len() as i32;
    let n = unsafe { MultiByteToWideChar(page, 0, d.as_ptr(), len, w.as_mut_ptr(), len) };
    (n > 0).then(|| String::from_utf16_lossy(&w[..n as usize]))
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
        let (pairs, _) = d[2..].as_chunks();
        String::from_utf16_lossy(&pairs.iter().map(|&c| f(c)).collect::<Vec<_>>())
    };
    Some(if d.starts_with(&[0xff, 0xfe]) {
        wide(d, u16::from_le_bytes)
    } else if d.starts_with(&[0xfe, 0xff]) {
        wide(d, u16::from_be_bytes)
    } else {
        match std::str::from_utf8(d) {
            Ok(s) => s.trim_start_matches('\u{feff}').to_owned(),
            Err(_) => named(d).unwrap_or_else(|| d.iter().map(|&b| b as char).collect()), // Latin-1
        }
    })
}

/// After Effects exports place their shapes only by animation. This puts them where it ends.
fn placed(s: String) -> String {
    let (true, Ok(doc)) = (s.contains("<animate"), Document::parse(&s)) else {
        return s;
    };
    let mut ends: HashMap<&str, (String, String)> = HashMap::new();
    for a in doc.descendants() {
        let get = |name| a.attribute(name).unwrap_or("");
        let id = a.attribute(("http://www.w3.org/1999/xlink", "href"));
        let id = id.unwrap_or("");
        if a.tag_name().name() == "animateMotion" {
            let point = get("path").trim().rsplit([' ', 'C', 'M']).next();
            ends.entry(id).or_default().0 = format!("translate({})", point.unwrap_or("0"));
        } else if get("additive") == "sum" {
            ends.entry(id).or_default().1 += &format!(" {}({})", get("type"), get("to"));
        }
    }
    let (mut out, mut at) = (String::new(), 0);
    for n in doc.descendants() {
        let id = format!("#{}", n.attribute("id").unwrap_or(""));
        let Some((motion, rest)) = ends.get(id.as_str()) else {
            continue;
        };
        let old = n.attribute("transform").unwrap_or("");
        let tag = n.range().start;
        let name = s[tag..]
            .find([' ', '\t', '\r', '\n', '/', '>'])
            .unwrap_or(0);
        let range = n.attribute_node("transform").map(|a| a.range());
        let range = range.unwrap_or(tag + name..tag + name);
        out += &s[at..range.start];
        out += &format!(" transform=\"{motion}{old}{rest}\"");
        at = range.end;
    }
    out + &s[at..]
}

fn svg(data: &[u8], cx: u32) -> Option<(u32, u32, Vec<u8>)> {
    let source = css::simplify(placed(text(data)?));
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
    let mut area = tree.size().to_non_zero_rect(0.0, 0.0);
    // Without any size usvg shows everything from 0,0 to the end of the drawing. That may be mostly empty.
    let bare = !source.contains("viewBox")
        && Document::parse(&source).is_ok_and(|x| {
            let svg = x.root_element();
            svg.attribute("width").or(svg.attribute("height")).is_none()
        });
    if bare {
        area = tree.root().abs_layer_bounding_box()?;
    }
    let (w, h) = (area.width(), area.height());
    let scale = cx as f32 / w.max(h);
    let tw = ((w * scale).round() as u32).clamp(1, cx);
    let th = ((h * scale).round() as u32).clamp(1, cx);
    let mut px = tiny_skia::Pixmap::new(tw, th)?;
    let t = tiny_skia::Transform::from_scale(tw as f32 / w, th as f32 / h)
        .pre_translate(-area.x(), -area.y());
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
        if let Ok(mut f) = z.by_name(name) {
            let mut v = Vec::new();
            if f.read_to_end(&mut v).is_ok() && v.starts_with(b"\x89PNG") {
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

#[cfg(test)]
mod tests {
    use resvg::usvg::fontdb;
    #[test]
    fn font_names() {
        let db = super::fonts();
        for name in ["Helvetica", "Courier", "system-ui", "Arial Black", "arial"] {
            assert!(
                db.faces().any(|f| f.families.iter().any(|x| x.0 == name)),
                "{name}"
            );
        }
        // Browsers do not know this one.
        let bold = |f: &fontdb::FaceInfo| f.families.iter().any(|x| x.0 == "Segoe UI Bold");
        assert!(!db.faces().any(bold));
        // Weight 400 to fontdb, and not on every PC.
        let mut light = db
            .faces()
            .filter(|f| f.post_script_name.starts_with("Candara-Light"));
        assert!(light.all(|f| f.families.iter().any(|x| x.0 == "Candara Light")));
    }
    #[test]
    fn animated() {
        let t = |s: &str| {
            super::placed(s.replace("href", "xmlns:x='http://www.w3.org/1999/xlink' x:href"))
        };
        let a = "<animateMotion href='#a' path='M1 2 C1,2 3,4 5,6 '/><animateTransform href='#a' additive='sum' type='scale' to='7'/>";
        assert!(t(&format!("<svg>{a}<g id='a'/></svg>"))
            .ends_with("<g transform=\"translate(5,6) scale(7)\" id='a'/></svg>"));
        assert!(
            t(&format!("<svg>{a}<g id='a' transform='rotate(8)'/></svg>"))
                .ends_with("<g id='a'  transform=\"translate(5,6)rotate(8) scale(7)\"/></svg>")
        );
    }
    #[test]
    fn encodings() {
        let t = |encoding: &str| {
            let head = format!("<?xml version='1.0' encoding='{encoding}'?>");
            let s = super::text(&[head.as_bytes(), b"\xf0\xfe\xfd"].concat()).unwrap();
            s[head.len()..].to_owned()
        };
        assert_eq!(t("windows-1254"), "ğşı");
        assert_eq!(t("ISO-8859-9"), "ğşı");
        assert_eq!(t("windows-9999"), "ðþý");
        assert_eq!(t(""), "ðþý");
    }
}
