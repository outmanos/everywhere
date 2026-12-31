//! Windows programs and libraries (PE files): the version resource and the Authenticode
//! signature. Every offset comes from the file, so each one is checked before it is used.

use super::{Input, Props, clean, filetime_of, utf16};
use crate::source::{u16_at, u32_at};

/// Largest version resource and signature read.
const MAX_VERSION: usize = 64 << 10;
const MAX_SIGNATURE: usize = 1 << 20;

struct Section {
    va: u32,
    size: u32,
    raw: u32,
}

pub(crate) fn read(f: &Input<'_>, p: &mut Props) -> Option<()> {
    let dos = f.at(0, 64)?;
    if &dos[..2] != b"MZ" {
        return None;
    }
    let pe = u64::from(u32_at(&dos, 0x3c)?);
    let head = f.at(pe, 24)?;
    if &head[..4] != b"PE\0\0" {
        return None;
    }
    let sections = usize::from(u16_at(&head, 6)?).min(96);
    let opt_size = usize::from(u16_at(&head, 20)?);
    let opt = f.at(pe + 24, opt_size)?;
    let dirs_at = match u16_at(&opt, 0)? {
        0x10b => 96,
        0x20b => 112,
        _ => return None,
    };
    let dir_count = u32_at(&opt, dirs_at - 4)? as usize;
    let dir = |n: usize| -> Option<(u32, u32)> {
        if n >= dir_count {
            return None;
        }
        Some((u32_at(&opt, dirs_at + n * 8)?, u32_at(&opt, dirs_at + n * 8 + 4)?))
    };
    let table = f.at(pe + 24 + opt_size as u64, sections * 40)?;
    let sections: Vec<Section> = table
        .as_chunks::<40>()
        .0
        .iter()
        .filter_map(|s| {
            let (vsize, va, rsize, raw) = (u32_at(s, 8)?, u32_at(s, 12)?, u32_at(s, 16)?, u32_at(s, 20)?);
            Some(Section { va, size: vsize.max(rsize), raw })
        })
        .collect();
    let offset = |rva: u32| -> Option<u64> {
        let s = sections.iter().find(|s| rva >= s.va && rva - s.va < s.size)?;
        Some(u64::from(s.raw) + u64::from(rva - s.va))
    };
    if let Some((rva, _)) = dir(2).filter(|d| d.0 != 0 && d.1 != 0)
        && let Some(base) = offset(rva)
        && let Some(data) = version_resource(f, base, &offset)
    {
        version_info(&data, p);
    }
    // WIN_CERTIFICATE: length, revision, type 2 (PKCS#7), then the signature.
    if let Some((at, size)) = dir(4).filter(|d| d.0 != 0 && d.1 >= 8)
        && let Some(cert) = f.at(u64::from(at), (size as usize).min(MAX_SIGNATURE))
        && u16_at(&cert, 6) == Some(2)
        && let Some(len) = u32_at(&cert, 0)
        && let Some(der) = cert.get(8..(len as usize).min(cert.len()))
    {
        signature(der, p);
    }
    Some(())
}

/// The bytes of the first `RT_VERSION` resource, found through the three levels of the
/// resource directory (type, name, language) starting at file offset `base`.
fn version_resource(f: &Input<'_>, base: u64, offset: &dyn Fn(u32) -> Option<u64>) -> Option<Vec<u8>> {
    // An entry of the directory at `dir` (relative to the resource section): with `id`, the
    // entry with that numeric id, otherwise the first one. Returns its offset field.
    let entry = |dir: u32, id: Option<u32>| -> Option<u32> {
        let head = f.at(base + u64::from(dir), 16)?;
        let named = usize::from(u16_at(&head, 12)?);
        let count = (named + usize::from(u16_at(&head, 14)?)).min(4096);
        let list = f.at(base + u64::from(dir) + 16, count * 8)?;
        list.as_chunks::<8>().0.iter().find_map(|e| {
            let name = u32_at(e, 0)?;
            let target = u32_at(e, 4)?;
            match id {
                Some(id) => (name == id).then_some(target),
                None => Some(target),
            }
        })
    };
    let sub = |t: u32| (t & 0x8000_0000 != 0).then_some(t & 0x7fff_ffff);
    let types = sub(entry(0, Some(16))?)?;
    let names = sub(entry(types, None)?)?;
    let leaf = entry(names, None)?;
    if leaf & 0x8000_0000 != 0 {
        return None;
    }
    let data = f.at(base + u64::from(leaf), 8)?;
    let (rva, size) = (u32_at(&data, 0)?, u32_at(&data, 4)? as usize);
    f.at(offset(rva)?, size.min(MAX_VERSION))
}

/// One block of a version resource: its value and its children, as ranges of `data`.
struct Block {
    key: String,
    value: std::ops::Range<usize>,
    /// Whether the value is text (its length counts UTF-16 units).
    text: bool,
    children: std::ops::Range<usize>,
}

fn block(data: &[u8], at: usize) -> Option<Block> {
    let len = usize::from(u16_at(data, at)?);
    let value_len = usize::from(u16_at(data, at + 2)?);
    let text = u16_at(data, at + 4)? == 1;
    let end = at.checked_add(len).filter(|&e| e <= data.len() && len >= 6)?;
    let mut key_end = at + 6;
    while key_end + 1 < end && (data[key_end] != 0 || data[key_end + 1] != 0) {
        key_end += 2;
    }
    let key = utf16(data.get(at + 6..key_end)?, false);
    let value_start = (key_end + 2 + 3) & !3;
    let value_bytes = if text { value_len * 2 } else { value_len };
    let value_end = value_start.saturating_add(value_bytes).min(end);
    let children_start = ((value_end + 3) & !3).min(end);
    Some(Block { key, value: value_start.min(value_end)..value_end, text, children: children_start..end })
}

/// The blocks directly inside `range`.
fn children(data: &[u8], range: std::ops::Range<usize>) -> Vec<Block> {
    let mut out = Vec::new();
    let mut at = range.start;
    while at + 6 <= range.end && out.len() < 256 {
        let Some(b) = block(&data[..range.end], at) else { break };
        let len = usize::from(u16_at(data, at).unwrap_or(0));
        out.push(b);
        at = (at + len + 3) & !3;
    }
    out
}

/// `VS_VERSIONINFO`: the fixed file version and the strings of the first string table.
pub(crate) fn version_info(data: &[u8], p: &mut Props) {
    let Some(root) = block(data, 0).filter(|b| b.key == "VS_VERSION_INFO") else { return };
    if let Some(fixed) =
        data.get(root.value.clone()).filter(|v| v.len() >= 52 && u32_at(v, 0) == Some(0xfeef04bd))
    {
        let (ms, ls) = (u32_at(fixed, 8).unwrap_or(0), u32_at(fixed, 12).unwrap_or(0));
        if ms != 0 || ls != 0 {
            p.file_version =
                Some(format!("{}.{}.{}.{}", ms >> 16, ms & 0xffff, ls >> 16, ls & 0xffff).into());
        }
    }
    for info in children(data, root.children) {
        if info.key != "StringFileInfo" {
            continue;
        }
        let Some(table) = children(data, info.children).into_iter().next() else { continue };
        for s in children(data, table.children) {
            if !s.text {
                continue;
            }
            let value = clean(&utf16(data.get(s.value.clone()).unwrap_or_default(), false));
            let slot = match s.key.as_str() {
                "ProductName" => &mut p.product_name,
                "ProductVersion" => &mut p.product_version,
                "LegalTrademarks" => &mut p.trademarks,
                "CompanyName" => &mut p.company,
                "LegalCopyright" => &mut p.copyright,
                "FileVersion" if p.file_version.is_none() => &mut p.file_version,
                _ => continue,
            };
            if value.is_some() {
                *slot = value;
            }
        }
        break;
    }
}

// ---- Authenticode -----------------------------------------------------------------------

/// A DER element: tag, and the ranges of its contents and of the whole element.
#[derive(Clone)]
struct Tlv {
    tag: u8,
    body: std::ops::Range<usize>,
    end: usize,
}

fn tlv(d: &[u8], at: usize) -> Option<Tlv> {
    let tag = *d.get(at)?;
    let first = *d.get(at + 1)?;
    let (len, start) = if first < 0x80 {
        (usize::from(first), at + 2)
    } else {
        let n = usize::from(first & 0x7f);
        if n == 0 || n > 4 {
            return None;
        }
        let mut len = 0usize;
        for i in 0..n {
            len = (len << 8) | usize::from(*d.get(at + 2 + i)?);
        }
        (len, at + 2 + n)
    };
    let end = start.checked_add(len).filter(|&e| e <= d.len())?;
    Some(Tlv { tag, body: start..end, end })
}

/// The elements inside `t`.
fn items(d: &[u8], t: &Tlv) -> Vec<Tlv> {
    let mut out = Vec::new();
    let mut at = t.body.start;
    while at < t.body.end && out.len() < 4096 {
        let Some(item) = tlv(&d[..t.body.end], at) else { break };
        at = item.end;
        out.push(item);
    }
    out
}

const OID_SIGNING_TIME: &[u8] = &[0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x09, 0x05];
const OID_COUNTERSIGNATURE: &[u8] = &[0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x09, 0x06];
const OID_TIMESTAMP_TOKEN: &[u8] = &[0x2b, 0x06, 0x01, 0x04, 0x01, 0x82, 0x37, 0x03, 0x03, 0x01];
const OID_COMMON_NAME: &[u8] = &[0x55, 0x04, 0x03];

/// The `SignedData` inside a `ContentInfo`.
fn signed_data(d: &[u8], content_info: &Tlv) -> Option<Vec<Tlv>> {
    let parts = items(d, content_info);
    let explicit = parts.get(1).filter(|t| t.tag == 0xa0)?;
    let inner = items(d, explicit).into_iter().next().filter(|t| t.tag == 0x30)?;
    Some(items(d, &inner))
}

/// Reads the signer's name and the signing time of a PKCS#7 signature.
pub(crate) fn signature(d: &[u8], p: &mut Props) {
    let Some(root) = tlv(d, 0).filter(|t| t.tag == 0x30) else { return };
    let Some(sd) = signed_data(d, &root) else { return };
    let certificates = sd.iter().find(|t| t.tag == 0xa0).map(|t| items(d, t)).unwrap_or_default();
    let Some(signer) = sd.last().filter(|t| t.tag == 0x31).and_then(|set| items(d, set).into_iter().next())
    else {
        return;
    };
    let fields = items(d, &signer);
    // IssuerAndSerialNumber: the serial picks the signer's certificate out of the set.
    if let Some(serial) = fields.get(1).map(|sid| items(d, sid)).and_then(|sid| sid.get(1).cloned()) {
        let serial = &d[serial.body];
        for cert in &certificates {
            let Some(tbs) = items(d, cert).into_iter().next() else { continue };
            let tbs = items(d, &tbs);
            let skip = usize::from(tbs.first().is_some_and(|t| t.tag == 0xa0));
            if tbs.get(skip).is_some_and(|s| &d[s.body.clone()] == serial)
                && let Some(subject) = tbs.get(skip + 4)
            {
                p.signature_name = common_name(d, subject);
                break;
            }
        }
    }
    if let Some(unsigned) = fields.iter().find(|t| t.tag == 0xa1) {
        p.signature_time = signing_time(d, unsigned);
    }
}

/// The common name in an X.501 name.
fn common_name(d: &[u8], name: &Tlv) -> Option<Box<str>> {
    for rdn in items(d, name) {
        for pair in items(d, &rdn) {
            let parts = items(d, &pair);
            if let [oid, value, ..] = parts.as_slice()
                && &d[oid.body.clone()] == OID_COMMON_NAME
            {
                let bytes = &d[value.body.clone()];
                return clean(&match value.tag {
                    0x1e => utf16(bytes, true),
                    _ => String::from_utf8_lossy(bytes).into_owned(),
                });
            }
        }
    }
    None
}

/// The time in the unsigned attributes: a countersignature's signing time, or the time of an
/// RFC 3161 timestamp token.
fn signing_time(d: &[u8], attributes: &Tlv) -> i64 {
    for attr in items(d, attributes) {
        let parts = items(d, &attr);
        let [oid, values, ..] = parts.as_slice() else { continue };
        let Some(value) = items(d, values).into_iter().next() else { continue };
        let oid = &d[oid.body.clone()];
        let time = if oid == OID_COUNTERSIGNATURE {
            items(d, &value).iter().find(|t| t.tag == 0xa0).and_then(|a| attribute_time(d, a))
        } else if oid == OID_TIMESTAMP_TOKEN {
            token_time(d, &value)
        } else {
            None
        };
        if let Some(t) = time.filter(|&t| t != 0) {
            return t;
        }
    }
    0
}

/// `signingTime` among authenticated attributes.
fn attribute_time(d: &[u8], attributes: &Tlv) -> Option<i64> {
    items(d, attributes).iter().find_map(|attr| {
        let parts = items(d, attr);
        let [oid, values, ..] = parts.as_slice() else { return None };
        if &d[oid.body.clone()] != OID_SIGNING_TIME {
            return None;
        }
        let t = items(d, values).into_iter().next()?;
        der_time(t.tag, &d[t.body])
    })
}

/// The `genTime` of the `TSTInfo` in a timestamp token.
fn token_time(d: &[u8], token: &Tlv) -> Option<i64> {
    let sd = signed_data(d, token)?;
    let encap = sd.iter().find(|t| t.tag == 0x30 && items(d, t).first().is_some_and(|o| o.tag == 0x06))?;
    let explicit = items(d, encap).into_iter().find(|t| t.tag == 0xa0)?;
    let octets = items(d, &explicit).into_iter().next().filter(|t| t.tag == 0x04)?;
    let info = tlv(&d[..octets.body.end], octets.body.start).filter(|t| t.tag == 0x30)?;
    items(d, &info).into_iter().find(|t| t.tag == 0x18).and_then(|t| der_time(t.tag, &d[t.body]))
}

/// A UTCTime or GeneralizedTime as FILETIME.
fn der_time(tag: u8, b: &[u8]) -> Option<i64> {
    let s = std::str::from_utf8(b).ok()?;
    let digits: String = s.chars().take_while(char::is_ascii_digit).collect();
    let n = |r: std::ops::Range<usize>| digits.get(r).and_then(|v| v.parse::<i64>().ok());
    let (y, rest) = match tag {
        0x17 => {
            let yy = n(0..2)?;
            (if yy < 50 { 2000 + yy } else { 1900 + yy }, 2)
        }
        0x18 => (n(0..4)?, 4),
        _ => return None,
    };
    let at = |i: usize| n(rest + i * 2..rest + i * 2 + 2);
    let t = filetime_of(y, at(0)?, at(1)?, at(2)?, at(3)?, at(4).unwrap_or(0));
    (t != 0).then_some(t)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn wide(s: &str) -> Vec<u8> {
        s.encode_utf16().chain([0]).flat_map(u16::to_le_bytes).collect()
    }

    fn pad(v: &mut Vec<u8>) {
        while !v.len().is_multiple_of(4) {
            v.push(0);
        }
    }

    /// A version resource block.
    fn ver(key: &str, value: &[u8], text: bool, children: &[Vec<u8>]) -> Vec<u8> {
        let mut b = vec![0; 6];
        b.extend(wide(key));
        pad(&mut b);
        b.extend_from_slice(value);
        for c in children {
            pad(&mut b);
            b.extend_from_slice(c);
        }
        let value_len = if text { value.len() / 2 } else { value.len() };
        let total = b.len() as u16;
        b[0..2].copy_from_slice(&total.to_le_bytes());
        b[2..4].copy_from_slice(&(value_len as u16).to_le_bytes());
        b[4..6].copy_from_slice(&u16::from(text).to_le_bytes());
        b
    }

    fn version_resource() -> Vec<u8> {
        let mut fixed = vec![0; 52];
        fixed[0..4].copy_from_slice(&0xfeef04bdu32.to_le_bytes());
        fixed[8..12].copy_from_slice(&((3u32 << 16) | 1).to_le_bytes());
        fixed[12..16].copy_from_slice(&((4u32 << 16) | 15).to_le_bytes());
        let s = |k: &str, v: &str| ver(k, &wide(v), true, &[]);
        let table = ver(
            "040904b0",
            &[],
            false,
            &[
                s("CompanyName", "Example Ltd"),
                s("FileVersion", "ignored"),
                s("ProductName", "Example Tool"),
                s("ProductVersion", "3.1 beta"),
                s("LegalTrademarks", "Example is a mark"),
                s("LegalCopyright", "(c) Example"),
            ],
        );
        let info = ver("StringFileInfo", &[], false, &[table]);
        let var = ver("VarFileInfo", &[], false, &[ver("Translation", &[9, 4, 0xb0, 4], false, &[])]);
        ver("VS_VERSION_INFO", &fixed, false, &[var, info])
    }

    fn der(tag: u8, parts: &[Vec<u8>]) -> Vec<u8> {
        let body: Vec<u8> = parts.concat();
        let mut out = vec![tag];
        if body.len() < 0x80 {
            out.push(body.len() as u8);
        } else {
            out.extend([0x82, (body.len() >> 8) as u8, body.len() as u8]);
        }
        out.extend(body);
        out
    }

    fn raw(tag: u8, bytes: &[u8]) -> Vec<u8> {
        der(tag, &[bytes.to_vec()])
    }

    fn name(cn: &str) -> Vec<u8> {
        der(0x30, &[der(0x31, &[der(0x30, &[raw(0x06, OID_COMMON_NAME), raw(0x0c, cn.as_bytes())])])])
    }

    fn cert(serial: u8, subject: &str) -> Vec<u8> {
        let tbs = der(
            0x30,
            &[
                der(0xa0, &[raw(0x02, &[2])]),
                raw(0x02, &[serial]),
                der(0x30, &[]),
                name("CA"),
                der(0x30, &[]),
                name(subject),
            ],
        );
        der(0x30, &[tbs])
    }

    /// A PKCS#7 signature by the certificate with serial 7, with `unsigned` attributes.
    fn pkcs7(unsigned: Vec<u8>) -> Vec<u8> {
        let signer = der(
            0x30,
            &[
                raw(0x02, &[1]),
                der(0x30, &[name("CA"), raw(0x02, &[7])]),
                der(0x30, &[]),
                der(0x30, &[]),
                raw(0x04, &[1, 2, 3]),
                der(0xa1, &[unsigned]),
            ],
        );
        let sd = der(
            0x30,
            &[
                raw(0x02, &[1]),
                der(0x31, &[]),
                der(0x30, &[raw(0x06, &[1])]),
                der(0xa0, &[cert(5, "Intermediate"), cert(7, "Example Signer")]),
                der(0x31, &[signer]),
            ],
        );
        der(0x30, &[raw(0x06, &[0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x07, 0x02]), der(0xa0, &[sd])])
    }

    fn countersignature(time: &str) -> Vec<u8> {
        let auth =
            der(0xa0, &[der(0x30, &[raw(0x06, OID_SIGNING_TIME), der(0x31, &[raw(0x17, time.as_bytes())])])]);
        let counter = der(0x30, &[raw(0x02, &[1]), der(0x30, &[]), der(0x30, &[]), auth]);
        der(0x30, &[raw(0x06, OID_COUNTERSIGNATURE), der(0x31, &[counter])])
    }

    fn timestamp_token(time: &str) -> Vec<u8> {
        let info = der(
            0x30,
            &[raw(0x02, &[1]), raw(0x06, &[1]), der(0x30, &[]), raw(0x02, &[5]), raw(0x18, time.as_bytes())],
        );
        let encap = der(0x30, &[raw(0x06, &[2]), der(0xa0, &[raw(0x04, &info)])]);
        let sd = der(0x30, &[raw(0x02, &[3]), der(0x31, &[]), encap, der(0x31, &[])]);
        let token = der(0x30, &[raw(0x06, &[1]), der(0xa0, &[sd])]);
        der(0x30, &[raw(0x06, OID_TIMESTAMP_TOKEN), der(0x31, &[token])])
    }

    /// A minimal PE32 file with one section holding the version resource, then the signature.
    fn program(signature: &[u8]) -> Vec<u8> {
        let ver = version_resource();
        let mut rsrc = vec![0u8; 0x58];
        let dir = |r: &mut Vec<u8>, at: usize, id: u32, target: u32| {
            r[at + 14..at + 16].copy_from_slice(&1u16.to_le_bytes());
            r[at + 16..at + 20].copy_from_slice(&id.to_le_bytes());
            r[at + 20..at + 24].copy_from_slice(&target.to_le_bytes());
        };
        dir(&mut rsrc, 0, 16, 0x8000_0018);
        dir(&mut rsrc, 0x18, 1, 0x8000_0030);
        dir(&mut rsrc, 0x30, 0x409, 0x48);
        rsrc[0x48..0x4c].copy_from_slice(&(0x1000u32 + 0x58).to_le_bytes());
        rsrc[0x4c..0x50].copy_from_slice(&(ver.len() as u32).to_le_bytes());
        rsrc.extend(&ver);
        pad(&mut rsrc);
        let mut f = vec![0u8; 0x200];
        f[0..2].copy_from_slice(b"MZ");
        f[0x3c..0x40].copy_from_slice(&64u32.to_le_bytes());
        f[64..68].copy_from_slice(b"PE\0\0");
        f[70..72].copy_from_slice(&1u16.to_le_bytes());
        f[84..86].copy_from_slice(&224u16.to_le_bytes());
        let opt = 88;
        f[opt..opt + 2].copy_from_slice(&0x10bu16.to_le_bytes());
        f[opt + 92..opt + 96].copy_from_slice(&16u32.to_le_bytes());
        f[opt + 96 + 16..opt + 96 + 20].copy_from_slice(&0x1000u32.to_le_bytes());
        f[opt + 96 + 20..opt + 96 + 24].copy_from_slice(&(rsrc.len() as u32).to_le_bytes());
        let cert_at = 0x200 + rsrc.len();
        let mut cert = vec![0u8; 8];
        cert.extend_from_slice(signature);
        let total = cert.len() as u32;
        cert[0..4].copy_from_slice(&total.to_le_bytes());
        cert[4..6].copy_from_slice(&0x200u16.to_le_bytes());
        cert[6..8].copy_from_slice(&2u16.to_le_bytes());
        if !signature.is_empty() {
            f[opt + 96 + 32..opt + 96 + 36].copy_from_slice(&(cert_at as u32).to_le_bytes());
            f[opt + 96 + 36..opt + 96 + 40].copy_from_slice(&(cert.len() as u32).to_le_bytes());
        }
        let sec = opt + 224;
        f[sec + 8..sec + 12].copy_from_slice(&(rsrc.len() as u32).to_le_bytes());
        f[sec + 12..sec + 16].copy_from_slice(&0x1000u32.to_le_bytes());
        f[sec + 16..sec + 20].copy_from_slice(&(rsrc.len() as u32).to_le_bytes());
        f[sec + 20..sec + 24].copy_from_slice(&0x200u32.to_le_bytes());
        f.extend(rsrc);
        if !signature.is_empty() {
            f.extend(cert);
        }
        f
    }

    struct Mem(Vec<u8>);
    impl crate::ReadAt for Mem {
        fn read_exact_at(&self, buf: &mut [u8], off: u64) -> std::io::Result<()> {
            let off = off as usize;
            buf.copy_from_slice(self.0.get(off..off + buf.len()).ok_or(std::io::ErrorKind::UnexpectedEof)?);
            Ok(())
        }
    }

    fn props_of(file: Vec<u8>) -> Props {
        let len = file.len() as u64;
        super::super::extract(&Mem(file), len, b"exe").expect("read")
    }

    #[test]
    fn the_version_resource_gives_product_version_and_trademarks() {
        let p = props_of(program(&[]));
        assert_eq!(p.product_name.as_deref(), Some("Example Tool"));
        assert_eq!(p.product_version.as_deref(), Some("3.1 beta"));
        // The fixed part wins over the FileVersion string.
        assert_eq!(p.file_version.as_deref(), Some("3.1.4.15"));
        assert_eq!(p.trademarks.as_deref(), Some("Example is a mark"));
        assert_eq!(p.company.as_deref(), Some("Example Ltd"));
        assert_eq!(p.copyright.as_deref(), Some("(c) Example"));
        assert_eq!(p.signature_name, None);
        assert_eq!(p.signature_time, 0);
    }

    #[test]
    fn the_signature_gives_the_signer_and_the_timestamp() {
        let p = props_of(program(&pkcs7(countersignature("240708091011Z"))));
        assert_eq!(p.signature_name.as_deref(), Some("Example Signer"));
        assert_eq!(p.signature_time, filetime_of(2024, 7, 8, 9, 10, 11));
        assert_eq!(p.product_name.as_deref(), Some("Example Tool"));
        let p = props_of(program(&pkcs7(timestamp_token("20251231235958.5Z"))));
        assert_eq!(p.signature_name.as_deref(), Some("Example Signer"));
        assert_eq!(p.signature_time, filetime_of(2025, 12, 31, 23, 59, 58));
    }

    #[test]
    fn damaged_programs_are_read_without_panicking() {
        let good = program(&pkcs7(countersignature("240708091011Z")));
        for cut in (0..good.len()).step_by(7) {
            let mut bad = good.clone();
            bad.truncate(cut);
            let len = bad.len() as u64;
            let _ = super::super::extract(&Mem(bad), len, b"exe");
        }
        for at in (0..good.len()).step_by(3) {
            let mut bad = good.clone();
            bad[at] ^= 0xff;
            let len = bad.len() as u64;
            let _ = super::super::extract(&Mem(bad), len, b"exe");
        }
    }
}
