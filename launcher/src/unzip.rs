//! Unpacks a zip file: stored, deflate and LZMA entries, every one checked against its checksum.
use std::path::{Component, Path, PathBuf};

pub struct Entry { pub name: String, method: u16, crc: u32, packed: usize, size: usize, at: usize }

fn number(data: &[u8], at: usize, bytes: usize) -> Result<usize, String> {
    let part = at.checked_add(bytes).and_then(|end| data.get(at..end)).ok_or("The archive is cut off.")?;
    Ok(part.iter().rev().fold(0, |sum, b| sum << 8 | *b as usize))
}

/// The files of the archive. Folders come from the files' names.
pub fn entries(data: &[u8]) -> Result<Vec<Entry>, String> {
    let first = data.len().saturating_sub(66_000);
    let end = (first..data.len().saturating_sub(21)).rev().find(|i| data[*i..].starts_with(b"PK\x05\x06")).ok_or("This is no zip archive.")?;
    let (count, mut at) = (number(data, end + 10, 2)?, number(data, end + 16, 4)?);
    if count == 0xffff || at == 0xffff_ffff { return Err("The archive is too large.".into()); }
    let mut all = Vec::with_capacity(count);
    for _ in 0..count {
        if number(data, at, 4)? != 0x0201_4b50 { return Err("The archive's list is damaged.".into()); }
        let (name, extra, comment) = (number(data, at + 28, 2)?, number(data, at + 30, 2)?, number(data, at + 32, 2)?);
        let text = data.get(at + 46..at + 46 + name).ok_or("The archive is cut off.")?;
        let name_text = String::from_utf8_lossy(text).replace('\\', "/");
        if number(data, at + 8, 2)? & 1 != 0 { return Err("The archive is encrypted.".into()); }
        let head = number(data, at + 42, 4)?;
        if number(data, head, 4)? != 0x0403_4b50 { return Err("The archive is damaged.".into()); }
        let place = head + 30 + number(data, head + 26, 2)? + number(data, head + 28, 2)?;
        if !name_text.ends_with('/') {
            all.push(Entry { name: name_text, method: number(data, at + 10, 2)? as u16, crc: number(data, at + 16, 4)? as u32, packed: number(data, at + 20, 4)?, size: number(data, at + 24, 4)?, at: place });
        }
        at += 46 + name + extra + comment;
    }
    Ok(all)
}

/// A name as a path that cannot leave the folder it is unpacked into.
pub fn safe(name: &str) -> Result<PathBuf, String> {
    let path = Path::new(name);
    let plain = !name.is_empty() && !name.contains(':') && path.components().all(|c| matches!(c, Component::Normal(_)));
    if plain { Ok(path.to_path_buf()) } else { Err(format!("The archive holds a file with a forbidden name: {name}")) }
}

pub fn unpack(data: &[u8], entry: &Entry) -> Result<Vec<u8>, String> {
    let damaged = || format!("{} is damaged in the archive.", entry.name);
    let packed = entry.at.checked_add(entry.packed).and_then(|end| data.get(entry.at..end)).ok_or_else(damaged)?;
    let out = match entry.method {
        0 => Some(packed.to_vec()),
        8 => inflate(packed, entry.size),
        14 => lzma(packed, entry.size),
        _ => return Err("The archive uses an unknown compression.".into()),
    }.ok_or_else(damaged)?;
    if out.len() != entry.size || crc(&out) != entry.crc { return Err(damaged()); }
    Ok(out)
}

pub fn crc(data: &[u8]) -> u32 {
    static TABLES: std::sync::OnceLock<Vec<[u32; 256]>> = std::sync::OnceLock::new();
    let t = TABLES.get_or_init(|| {
        let mut t = vec![[0u32; 256]; 8];
        for i in 0..256 { t[0][i] = (0..8).fold(i as u32, |c, _| if c & 1 != 0 { c >> 1 ^ 0xedb8_8320 } else { c >> 1 }); }
        for k in 1..8 { for i in 0..256 { let c = t[k - 1][i]; t[k][i] = c >> 8 ^ t[0][(c & 255) as usize]; } }
        t
    });
    let mut sum = !0u32;
    let mut parts = data.chunks_exact(8);
    for p in &mut parts {
        let low = u32::from_le_bytes([p[0], p[1], p[2], p[3]]) ^ sum;
        sum = t[7][(low & 255) as usize] ^ t[6][(low >> 8 & 255) as usize] ^ t[5][(low >> 16 & 255) as usize] ^ t[4][(low >> 24) as usize]
            ^ t[3][p[4] as usize] ^ t[2][p[5] as usize] ^ t[1][p[6] as usize] ^ t[0][p[7] as usize];
    }
    !parts.remainder().iter().fold(sum, |c, b| c >> 8 ^ t[0][((c ^ *b as u32) & 255) as usize])
}

/// Repeats what was written `distance` bytes ago.
fn repeat(out: &mut Vec<u8>, distance: usize, length: usize, limit: usize) -> Option<()> {
    if distance == 0 || distance > out.len() || length > limit - out.len() { return None; }
    let from = out.len() - distance;
    if distance >= length { out.extend_from_within(from..from + length); } else { for i in 0..length { out.push(out[from + i]); } }
    Some(())
}

struct Bits<'a> { data: &'a [u8], at: usize, hold: u64, count: u32 }

impl Bits<'_> {
    fn need(&mut self, n: u32) {
        while self.count < n { self.hold |= (self.data.get(self.at).copied().unwrap_or(0) as u64) << self.count; self.at += 1; self.count += 8; }
    }
    fn take(&mut self, n: u32) -> usize {
        if n == 0 { return 0; }
        self.need(n);
        let value = self.hold & ((1 << n) - 1);
        self.hold >>= n; self.count -= n;
        value as usize
    }
}

struct Huffman { counts: [u16; 16], symbols: Vec<u16>, quick: Vec<u16> }

const QUICK: u32 = 10;

impl Huffman {
    fn new(lengths: &[u8]) -> Self {
        let mut counts = [0u16; 16];
        for l in lengths { counts[*l as usize] += 1; }
        counts[0] = 0;
        let mut starts = [0u16; 17];
        for i in 1..16 { starts[i + 1] = starts[i] + counts[i]; }
        let mut symbols = vec![0u16; lengths.len()];
        for (s, l) in lengths.iter().enumerate() { if *l != 0 { symbols[starts[*l as usize] as usize] = s as u16; starts[*l as usize] += 1; } }
        // Short codes are looked up at once: symbol and length by the next bits.
        let mut quick = vec![0u16; 1 << QUICK];
        let (mut code, mut index) = (0u32, 0usize);
        for length in 1..=QUICK {
            for _ in 0..counts[length as usize] {
                let turned = code.reverse_bits() >> (32 - length);
                let mut at = turned as usize;
                while at < quick.len() { quick[at] = symbols[index] << 4 | length as u16; at += 1 << length; }
                code += 1; index += 1;
            }
            code <<= 1;
        }
        Huffman { counts, symbols, quick }
    }
    fn next(&self, bits: &mut Bits) -> Option<usize> {
        bits.need(15);
        let quick = self.quick[(bits.hold & ((1 << QUICK) - 1)) as usize];
        if quick != 0 { let length = (quick & 15) as u32; bits.hold >>= length; bits.count -= length; return Some((quick >> 4) as usize); }
        let (mut code, mut first, mut index) = (0i32, 0i32, 0i32);
        for length in 1..16 {
            code |= bits.take(1) as i32;
            let count = self.counts[length] as i32;
            if code - count < first { return self.symbols.get((index + code - first) as usize).map(|s| *s as usize); }
            index += count; first = (first + count) << 1; code <<= 1;
        }
        None
    }
}

pub fn inflate(data: &[u8], size: usize) -> Option<Vec<u8>> {
    const LENGTH: [usize; 29] = [3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258];
    const LENGTH_BITS: [u32; 29] = [0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0];
    const FAR: [usize; 30] = [1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577];
    const ORDER: [usize; 19] = [16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15];
    let mut bits = Bits { data, at: 0, hold: 0, count: 0 };
    let mut out = Vec::with_capacity(size);
    loop {
        let last = bits.take(1) == 1;
        let (codes, distances) = match bits.take(2) {
            0 => {
                bits.take(bits.count % 8);
                let (length, inverse) = (bits.take(16), bits.take(16));
                if length ^ 0xffff != inverse || length > size - out.len() { return None; }
                let start = bits.at - (bits.count / 8) as usize;
                out.extend_from_slice(data.get(start..start + length)?);
                (bits.at, bits.hold, bits.count) = (start + length, 0, 0);
                if last { return Some(out); }
                continue;
            }
            1 => {
                let mut lengths = [8u8; 288];
                lengths[144..256].fill(9); lengths[256..280].fill(7);
                (Huffman::new(&lengths), Huffman::new(&[5; 30]))
            }
            2 => {
                let (codes, distances, meta) = (bits.take(5) + 257, bits.take(5) + 1, bits.take(4) + 4);
                let mut lengths = [0u8; 19];
                for place in &ORDER[..meta] { lengths[*place] = bits.take(3) as u8; }
                let table = Huffman::new(&lengths);
                let mut all = Vec::with_capacity(codes + distances);
                while all.len() < codes + distances {
                    let (value, times) = match table.next(&mut bits)? {
                        16 => (*all.last()?, 3 + bits.take(2)),
                        17 => (0, 3 + bits.take(3)),
                        18 => (0, 11 + bits.take(7)),
                        length => (length as u8, 1),
                    };
                    all.extend(std::iter::repeat_n(value, times));
                }
                if all.len() != codes + distances { return None; }
                (Huffman::new(&all[..codes]), Huffman::new(&all[codes..]))
            }
            _ => return None,
        };
        loop {
            match codes.next(&mut bits)? {
                256 => break,
                byte @ 0..=255 => { if out.len() == size { return None; } out.push(byte as u8); }
                long => {
                    let length = LENGTH.get(long - 257)? + bits.take(LENGTH_BITS[long - 257]);
                    let far = distances.next(&mut bits)?;
                    let distance = FAR.get(far)? + bits.take((far as u32 / 2).saturating_sub(1));
                    repeat(&mut out, distance, length, size)?;
                }
            }
            if bits.at > data.len() + 16 { return None; }
        }
        if last { return Some(out); }
    }
}

struct Range<'a> { data: &'a [u8], at: usize, range: u32, code: u32 }

impl Range<'_> {
    #[inline(always)]
    fn normal(&mut self) {
        if self.range < 1 << 24 { self.range <<= 8; self.code = self.code << 8 | self.data.get(self.at).copied().unwrap_or(0) as u32; self.at += 1; }
    }
    #[inline(always)]
    fn bit(&mut self, chance: &mut u16) -> usize {
        self.normal();
        let bound = (self.range >> 11) * *chance as u32;
        if self.code < bound { self.range = bound; *chance += (2048 - *chance) >> 5; 0 }
        else { self.range -= bound; self.code -= bound; *chance -= *chance >> 5; 1 }
    }
    fn tree(&mut self, chances: &mut [u16], bits: u32) -> usize {
        let mut m = 1;
        for _ in 0..bits { m = m << 1 | self.bit(&mut chances[m]); }
        m - (1 << bits)
    }
    fn reverse(&mut self, chances: &mut [u16], base: usize, bits: u32) -> usize {
        let (mut m, mut value) = (1, 0);
        for i in 0..bits { let b = self.bit(&mut chances[base + m]); m = m << 1 | b; value |= b << i; }
        value
    }
    fn direct(&mut self, bits: u32) -> usize {
        let mut value = 0;
        for _ in 0..bits { self.normal(); self.range >>= 1; let b = (self.code >= self.range) as u32; if b == 1 { self.code -= self.range; } value = value << 1 | b as usize; }
        value
    }
}

struct Lengths { choice: [u16; 2], low: [[u16; 8]; 16], middle: [[u16; 8]; 16], high: [u16; 256] }

impl Lengths {
    fn new() -> Self { Lengths { choice: [1024; 2], low: [[1024; 8]; 16], middle: [[1024; 8]; 16], high: [1024; 256] } }
    fn next(&mut self, r: &mut Range, place: usize) -> usize {
        if r.bit(&mut self.choice[0]) == 0 { return 2 + r.tree(&mut self.low[place], 3); }
        if r.bit(&mut self.choice[1]) == 0 { return 10 + r.tree(&mut self.middle[place], 3); }
        18 + r.tree(&mut self.high, 8)
    }
}

/// An LZMA stream as zip files hold it, with its small head.
pub fn lzma(data: &[u8], size: usize) -> Option<Vec<u8>> {
    let head = 4 + *data.get(2)? as usize;
    let settings = *data.get(4)? as usize;
    if head < 9 || settings >= 225 { return None; }
    let (lc, lp, pb) = (settings % 9, settings / 9 % 5, settings / 45);
    let body = data.get(head..)?;
    if body.first() != Some(&0) { return None; }
    let mut r = Range { data: body, at: 5, range: !0, code: u32::from_be_bytes(body.get(1..5)?.try_into().ok()?) };
    let mut literal = vec![1024u16; 0x300 << (lc + lp)];
    let mut is_match = [[1024u16; 16]; 12];
    let (mut is_rep, mut rep0_is, mut rep1_is, mut rep2_is, mut rep0_long) = ([1024u16; 12], [1024u16; 12], [1024u16; 12], [1024u16; 12], [[1024u16; 16]; 12]);
    let (mut slots, mut special, mut align) = ([[1024u16; 64]; 4], [1024u16; 128], [1024u16; 16]);
    let (mut lengths, mut rep_lengths) = (Lengths::new(), Lengths::new());
    let (mut state, mut rep) = (0usize, [0usize; 4]);
    let mut out = Vec::with_capacity(size);
    while out.len() < size {
        if r.at > body.len() + 8 { return None; }
        let place = out.len() & ((1 << pb) - 1);
        if r.bit(&mut is_match[state][place]) == 0 {
            let before = out.last().copied().unwrap_or(0) as usize;
            let set = ((out.len() & ((1 << lp) - 1)) << lc) + (before >> (8 - lc));
            let chances = &mut literal[set * 0x300..][..0x300];
            let mut symbol = 1;
            if state >= 7 {
                let mut expected = *out.get(out.len().checked_sub(rep[0] + 1)?)? as usize;
                while symbol < 0x100 {
                    let want = expected >> 7 & 1;
                    expected <<= 1;
                    let bit = r.bit(&mut chances[(1 + want) << 8 | symbol]);
                    symbol = symbol << 1 | bit;
                    if want != bit { break; }
                }
            }
            while symbol < 0x100 { symbol = symbol << 1 | r.bit(&mut chances[symbol]); }
            out.push(symbol as u8);
            state = match state { 0..=3 => 0, 4..=9 => state - 3, _ => state - 6 };
            continue;
        }
        let length = if r.bit(&mut is_rep[state]) == 0 {
            rep = [rep[0], rep[0], rep[1], rep[2]];
            let length = lengths.next(&mut r, place);
            state = if state < 7 { 7 } else { 10 };
            let slot = r.tree(&mut slots[(length - 2).min(3)], 6);
            rep[0] = if slot < 4 { slot } else {
                let bits = (slot >> 1) as u32 - 1;
                let base = (2 | slot & 1) << bits;
                if slot < 14 { base + r.reverse(&mut special, base - slot, bits) } else { base + (r.direct(bits - 4) << 4) + r.reverse(&mut align, 0, 4) }
            };
            if rep[0] == 0xffff_ffff { break; }
            length
        } else {
            if r.bit(&mut rep0_is[state]) == 0 {
                if r.bit(&mut rep0_long[state][place]) == 0 {
                    state = if state < 7 { 9 } else { 11 };
                    repeat(&mut out, rep[0] + 1, 1, size)?;
                    continue;
                }
            } else if r.bit(&mut rep1_is[state]) == 0 { rep.swap(0, 1); }
            else if r.bit(&mut rep2_is[state]) == 0 { rep = [rep[2], rep[0], rep[1], rep[3]]; }
            else { rep = [rep[3], rep[0], rep[1], rep[2]]; }
            state = if state < 7 { 8 } else { 11 };
            rep_lengths.next(&mut r, place)
        };
        let length = length.min(size - out.len());
        repeat(&mut out, rep[0] + 1, length, size)?;
    }
    Some(out)
}

#[cfg(test)]
mod tests {
    use super::*;
    /// Set RECOMP_TEST_ZIPS to archives, separated by semicolons: every file in them must come out whole.
    #[test]
    fn whole_archives() {
        for file in std::env::var("RECOMP_TEST_ZIPS").unwrap_or_default().split(';').filter(|f| !f.is_empty()) {
            let data = std::fs::read(file).unwrap();
            let started = std::time::Instant::now();
            let all = entries(&data).unwrap();
            let bytes: usize = all.iter().map(|e| { safe(&e.name).unwrap(); unpack(&data, e).unwrap_or_else(|e| panic!("{file}: {e}")).len() }).sum();
            println!("{file}: {} files, {bytes} bytes, {:?}", all.len(), started.elapsed());
        }
    }
    #[test]
    fn known_checksum() { assert_eq!(crc(b"123456789"), 0xcbf4_3926); }
    #[test]
    fn names_stay_inside() {
        for bad in ["../a", "a/../../b", "/a", "C:/a", "c:a", "", "a/./../b"] { assert!(safe(bad).is_err(), "{bad}"); }
        assert!(safe("toolkit/libs/a.prx").is_ok());
    }
    #[test]
    fn damage_is_refused() {
        let zip = |data: &[u8]| Entry { name: "x".into(), method: 14, crc: 0, packed: data.len(), size: 1000, at: 0 };
        for seed in 0..2000u32 {
            let noise: Vec<u8> = (0..200u32).map(|i| (seed.wrapping_mul(2654435761).wrapping_add(i.wrapping_mul(40503)) >> 7) as u8).collect();
            assert!(unpack(&noise, &zip(&noise)).is_err());
            let _ = inflate(&noise, 5000);
            let mut head = vec![9, 20, 5, 0, 0x5d, 0, 0, 1, 0, 0]; head.extend(&noise);
            let _ = lzma(&head, 5000);
        }
    }
}
