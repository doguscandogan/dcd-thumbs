//! Rewrites modern CSS that usvg does not know into what it does: custom properties, light-dark(), wide-gamut and
//! space-separated colours. Works on the text, so it is approximate: the last definition on the
//! root element wins, and those for a theme class or a media query count only when there is no other.
use std::collections::HashMap;

const MAX: usize = 48 << 20;

pub fn simplify(mut s: String) -> String {
    s = s.replace("data:img/", "data:image/"); // written by some Photoshop versions
    s = numbers(&s);
    if s.contains("var(") {
        let vars = definitions(&s);
        for _ in 0..8 {
            if !s.contains("var(") {
                break;
            }
            s = calls(&s, "var", &|a| {
                // An unknown one without a fallback is inherited, as in CSS.
                let (name, fallback) = a.split_once(',').unwrap_or((a, "inherit"));
                let v = vars.get(name.trim()).map_or(fallback.trim(), |v| v);
                Some(v.to_owned())
            });
        }
        // CDATA has no entities.
        s = s
            .split_inclusive("]]>")
            .map(|x| match x.split_once("<![CDATA[") {
                Some((a, c)) => format!("{a}<![CDATA[{}", c.replace("&quot;", "'")),
                None => x.to_owned(),
            })
            .collect();
    }
    s = s.replace("currentcolor", "currentColor");
    s = s.replace("background:", "background-color:"); // matters on the <svg> element only
    s = calls(&s, "light-dark", &|a| {
        split_top(a).map(|(l, _)| l.trim().to_owned())
    });
    // Not mixed: the colour with the larger share.
    s = calls(&s, "color-mix", &|a| {
        let (x, y) = split_top(split_top(a)?.1)?;
        let share = |c: &str| c.trim().rsplit_once(' ')?.1.strip_suffix('%')?.parse().ok();
        let x_share: f32 = share(x).or(share(y).map(|p| 100.0 - p)).unwrap_or(50.0);
        let c = if x_share < 50.0 { y } else { x }.trim();
        let share = c.rsplit_once(' ').filter(|x| x.1.ends_with('%'));
        Some(share.map_or(c, |x| x.0).to_owned())
    });
    for f in ["color", "oklch", "oklab"] {
        s = calls(&s, f, &|a| wide(f, a));
    }
    for f in ["rgb", "rgba", "hsl", "hsla"] {
        s = calls(&s, f, &|a| spaced(f, a));
    }
    s
}

/// Takes the space out of x="1 ", which is no number to usvg.
fn numbers(s: &str) -> String {
    let (mut out, mut value) = (String::with_capacity(s.len()), false);
    for x in s.split_inclusive('"') {
        let number = x.trim_end_matches([' ', '"']);
        if value && x.ends_with(" \"") && number.parse::<f32>().is_ok() {
            out += number;
            out.push('"');
        } else {
            out += x;
        }
        value = x.ends_with("=\"");
    }
    out
}

fn definitions(s: &str) -> HashMap<String, String> {
    let mut m: HashMap<String, String> = HashMap::new();
    // Without comments: they may hold old definitions.
    let s: &str = &s
        .split("/*")
        .enumerate()
        .map(|(i, x)| match x.split_once("*/") {
            Some((_, rest)) if i > 0 => rest,
            _ => x,
        })
        .collect::<String>()
        .replace("&quot;", "'");
    let (mut at, mut depth, mut plain) = (0, 0, false);
    while let Some(i) = s[at..].find("--") {
        let start = at + i;
        for (j, b) in s[at..start].bytes().enumerate() {
            match b {
                b'{' => depth += 1,
                b'}' => depth = (depth - 1).max(0),
                b'<' => depth = 0, // a tag, not a rule
                _ => continue,
            }
            plain = b == b'{' && depth == 1 && on_root(&s.as_bytes()[..at + j]);
        }
        let name_len = s[start..]
            .bytes()
            .take_while(|b| b.is_ascii_alphanumeric() || *b == b'-' || *b == b'_')
            .count();
        at = start + name_len;
        let rest = s[at..].trim_start();
        if name_len > 2 && rest.starts_with(':') {
            let v = &rest[1..];
            // A quote ends an attribute, but not a value in a rule.
            let end = v
                .bytes()
                .take(4096)
                .position(|b| b";}<&".contains(&b) || b == b'"' && depth < 1)
                .unwrap_or(0);
            let e = m.entry(s[start..at].to_owned()).or_default();
            if plain || e.is_empty() {
                *e = v[..end]
                    .trim()
                    .trim_end_matches("!important")
                    .trim()
                    .replace(['"', '\''], "&quot;"); // also safe inside an attribute
            }
        }
    }
    m
}

/// Whether the rule whose `{` follows `before` is for the root element, outside any @media block.
fn on_root(before: &[u8]) -> bool {
    let from = before.len().saturating_sub(300);
    let start = before[from..]
        .iter()
        .rposition(|b| b"{}>;[".contains(b))
        .map_or(from, |i| from + i + 1);
    String::from_utf8_lossy(&before[start..])
        .split(',')
        .all(|x| matches!(x.trim(), ":root" | "svg" | "html" | "*"))
}

/// Splits at the first comma outside parentheses.
fn split_top(a: &str) -> Option<(&str, &str)> {
    let mut depth = 0;
    for (i, c) in a.char_indices() {
        match c {
            '(' => depth += 1,
            ')' => depth -= 1,
            ',' if depth == 0 => return Some((&a[..i], &a[i + 1..])),
            _ => {}
        }
    }
    None
}

/// Replaces every `name(...)` for which `f` returns something.
fn calls(s: &str, name: &str, f: &dyn Fn(&str) -> Option<String>) -> String {
    let open = format!("{name}(");
    let mut out = String::with_capacity(s.len());
    let mut at = 0;
    while let Some(i) = s[at..].find(&open) {
        let start = at + i;
        let args = start + open.len();
        let word = s[..start]
            .bytes()
            .next_back()
            .is_some_and(|b| b.is_ascii_alphanumeric() || b == b'-');
        // Arguments are short; not looking far keeps this linear.
        let mut depth = 1;
        let end = s.as_bytes()[args..].iter().take(4096).position(|b| {
            match b {
                b'(' => depth += 1,
                b')' => depth -= 1,
                _ => {}
            }
            depth == 0
        });
        let new = match end {
            Some(e) if !word => f(&s[args..args + e]).map(|n| (n, args + e + 1)),
            _ => None,
        };
        match new {
            Some((n, next)) => {
                out.push_str(&s[at..start]);
                out.push_str(&n);
                at = next;
            }
            None => {
                out.push_str(&s[at..args]);
                at = args;
            }
        }
        if out.len() > MAX {
            return s.to_owned();
        }
    }
    out.push_str(&s[at..]);
    out
}

fn number(t: &str, percent_of: f64) -> Option<f64> {
    if t == "none" {
        return Some(0.0);
    }
    match t.strip_suffix('%') {
        Some(p) => p.parse::<f64>().ok().map(|v| v / 100.0 * percent_of),
        None => t.trim_end_matches("deg").parse().ok(),
    }
}

/// "a b c / d" to its parts.
fn parts(a: &str) -> Option<([&str; 3], Option<&str>)> {
    let (c, alpha) = match a.split_once('/') {
        Some((c, x)) => (c, Some(x.trim())),
        None => (a, None),
    };
    let v: Vec<&str> = c.split_whitespace().collect();
    Some((v.try_into().ok()?, alpha))
}

fn encode(v: f64) -> f64 {
    if v <= 0.0031308 {
        v * 12.92
    } else {
        1.055 * v.powf(1.0 / 2.4) - 0.055
    }
}
fn decode(v: f64) -> f64 {
    if v <= 0.04045 {
        v / 12.92
    } else {
        ((v + 0.055) / 1.055).powf(2.4)
    }
}

fn rgba(linear: [f64; 3], alpha: Option<&str>) -> Option<String> {
    let [r, g, b] = linear.map(|x| (encode(x.clamp(0.0, 1.0)) * 255.0).round() as u8);
    Some(match alpha {
        Some(a) => format!("rgba({r},{g},{b},{})", number(a, 1.0)?.clamp(0.0, 1.0)),
        None => format!("rgb({r},{g},{b})"),
    })
}

fn wide(f: &str, a: &str) -> Option<String> {
    if f == "color" {
        let (space, rest) = a.trim().split_once(char::is_whitespace)?;
        let (c, alpha) = parts(rest)?;
        let v = [number(c[0], 1.0)?, number(c[1], 1.0)?, number(c[2], 1.0)?];
        let l = v.map(decode);
        let linear = match space {
            "srgb-linear" => v,
            "srgb" => l,
            "display-p3" => [
                1.2249 * l[0] - 0.2249 * l[1],
                -0.0420 * l[0] + 1.0420 * l[1],
                -0.0196 * l[0] - 0.0786 * l[1] + 1.0982 * l[2],
            ],
            _ => return None,
        };
        return rgba(linear, alpha);
    }
    let (c, alpha) = parts(a)?;
    let l = number(c[0], 1.0)?;
    let (x, y) = if f == "oklch" {
        let (r, h) = (number(c[1], 0.4)?, number(c[2], 360.0)?.to_radians());
        (r * h.cos(), r * h.sin())
    } else {
        (number(c[1], 0.4)?, number(c[2], 0.4)?)
    };
    let q = [
        l + 0.3963377774 * x + 0.2158037573 * y,
        l - 0.1055613458 * x - 0.0638541728 * y,
        l - 0.0894841775 * x - 1.2914855480 * y,
    ]
    .map(|v| v * v * v);
    rgba(
        [
            4.0767416621 * q[0] - 3.3077115913 * q[1] + 0.2309699292 * q[2],
            -1.2684380046 * q[0] + 2.6097574011 * q[1] - 0.3413193965 * q[2],
            -0.0041960863 * q[0] - 0.7034186147 * q[1] + 1.7076147010 * q[2],
        ],
        alpha,
    )
}

/// rgb(1 2 3 / 50%) and rgba(1, 2, 3, 50%) to rgba(1,2,3,0.5).
fn spaced(f: &str, a: &str) -> Option<String> {
    let v: Vec<&str> = a
        .split([',', '/', ' ', '\t', '\r', '\n'])
        .filter(|x| !x.is_empty())
        .collect();
    let base = f.trim_end_matches('a');
    let pc = |x: &str| {
        if base == "hsl" && !x.ends_with('%') {
            "%"
        } else {
            ""
        }
    };
    match v[..] {
        [x, y, z] => Some(format!("{base}({x},{y}{},{z}{})", pc(y), pc(z))),
        [x, y, z, o] => Some(format!(
            "{base}a({x},{y}{},{z}{},{})",
            pc(y),
            pc(z),
            number(o, 1.0)?.clamp(0.0, 1.0)
        )),
        _ => None,
    }
}

#[cfg(test)]
mod tests {
    use super::simplify;
    fn t(a: &str) -> String {
        simplify(a.to_owned())
    }
    #[test]
    fn colours() {
        assert_eq!(t("fill:color(display-p3 1 1 1)"), "fill:rgb(255,255,255)");
        assert_eq!(t("color(display-p3 0.5 0.3 0.2)"), "rgb(136,73,45)");
        assert_eq!(t("data:img/png"), "data:image/png");
        assert_eq!(t("cx=\"12 \" r=\"1\""), "cx=\"12\" r=\"1\"");
        assert_eq!(t("<!ENTITY st0 \"a\">"), "<!ENTITY st0 \"a\">");
        assert_eq!(t("rgb(255 0 0 / 50%)"), "rgba(255,0,0,0.5)");
        assert_eq!(t("rgb(1, 2, 3)"), "rgb(1,2,3)");
        assert_eq!(t("rgba(1, 2, 3, 50%)"), "rgba(1,2,3,0.5)");
        assert_eq!(t("hsl(240 100 50)"), "hsl(240,100%,50%)");
        assert_eq!(t("hsl(240 100 50%)"), "hsl(240,100%,50%)");
        assert_eq!(t("hsl(240 100 50 / 50%)"), "hsla(240,100%,50%,0.5)");
        assert_eq!(t("oklch(0.628 0.2577 29.23)"), "rgb(255,0,0)");
        assert_eq!(t("color-mix(in srgb, #00f 58%, transparent)"), "#00f");
        assert_eq!(t("color-mix(in srgb, #00f 10%, white)"), "white");
        assert_eq!(t("currentcolor"), "currentColor");
        assert_eq!(t("background:red"), "background-color:red");
        assert_eq!(t("stop-color(1 2 3)"), "stop-color(1 2 3)");
        assert_eq!(t("light-dark(rgb(1, 2, 3), #fff)"), "rgb(1,2,3)");
    }
    #[test]
    fn variables() {
        assert_eq!(t(":root{--a: var(--b);--b:#123}x{fill:var(--a)}y{fill:var(--c, red)}z{fill:var(--d)}"), ":root{--a: #123;--b:#123}x{fill:#123}y{fill:red}z{fill:inherit}");
        assert!(t(
            "<style>:root,svg{--a:#111}@media x{:root{--a:#222}}.dark{--a:#333}y{fill:var(--a)}"
        )
        .contains("fill:#111"));
        assert!(
            t("<style>:root{--a:#111}/* x */ :root{--a:#222}[t=d]{--a:#333}y{fill:var(--a)}")
                .contains("fill:#222")
        );
        assert!(t("--a:var(--a)var(--a);x:var(--a)").len() < 100_000);
        assert_eq!(t("çvar(--ğ"), "çvar(--ğ");
        // Only the root counts: not a comment, a media query, a child element.
        for other in [
            ":root{--a:#111;/* --a:#222; */}",
            ":root{--a:#111}@media x{/* y */ :root{--a:#222}}",
            ":root{--a:#111}@media x{z{b:c}:root{--a:#222}}",
            "@property --a{syntax:'<color>'}.b{--a:#222}:root{--a:#111}",
            "</style><desc>{</desc><style>.b{--a:#222}:root{--a:#111}",
            ":root{--a:#111}</style><g style=\"--a:#222\"/><style>",
        ] {
            assert!(t(&format!("<style>{other}y{{fill:var(--a)}}")).contains("fill:#111"));
        }
        assert!(t("<style>:root{--f:\"A 3\",B}y{font-family:var(--f)}")
            .contains("family:&quot;A 3&quot;,B"));
        assert!(t("<g style='--f:&#39;A&#39;;fill:var(--f)'/>").ends_with(";fill:'/>"));
        assert!(t("<![CDATA[:root{--f:'A 3'}a<b&c{f:var(--f)}]]><y/>")
            .ends_with("}a<b&c{f:'A 3'}]]><y/>"));
        assert!(
            t("<style>:root{--f:'A',B}</style><y font-family='var(--f)'/>")
                .contains("='&quot;A&quot;,B'")
        );
    }
}
