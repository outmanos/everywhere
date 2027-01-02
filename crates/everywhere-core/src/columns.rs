//! The arrays of an index that would mostly say the same thing over and over, in less room: names beside their folded
//! forms (`Names`), sizes (`Sizes`), dates (`Dates`) and small values that few entries have or many share (`Paged`).

use std::collections::HashMap;

use rayon::prelude::*;

/// Every entry's name, as it is on the disk and folded for searches (`fold`). The folded names are one pool, each followed
/// by a NUL, that one scan can run over. Most names are their own folded form and are in it once; the others are in a
/// second pool as well, as they are written.
#[derive(Debug, Clone, PartialEq, Eq)]
pub(crate) struct Names {
    folded: Vec<u8>,
    /// Start of each folded name; one more at the end.
    off: Vec<u32>,
    /// A bit for each entry that is written otherwise than it is folded.
    differs: Vec<u64>,
    /// How many of these there are before each word of `differs`.
    before: Vec<u32>,
    /// Their names, without anything between them, and where each starts; one more at the end.
    own: Vec<u8>,
    own_off: Vec<u32>,
    /// What all the names as written take, with a NUL each.
    bytes: usize,
}

impl Default for Names {
    fn default() -> Self {
        Self {
            folded: Vec::new(),
            off: vec![0],
            differs: Vec::new(),
            before: Vec::new(),
            own: Vec::new(),
            own_off: vec![0],
            bytes: 0,
        }
    }
}

/// Lets go of room that is a good deal more than what is used. A little stays: an index that follows changes has every
/// array copied each time one is too small.
fn trim<T>(v: &mut Vec<T>) {
    if v.capacity() - v.len() > v.len() / 16 + 4096 {
        v.shrink_to_fit();
    }
}

fn room<T>(v: &mut Vec<T>, more: usize) {
    if v.capacity() - v.len() < more {
        v.reserve_exact(more + v.len() / 32);
    }
}

impl Names {
    pub fn len(&self) -> usize {
        self.off.len() - 1
    }

    /// What the names as written take, with a NUL each.
    pub fn bytes(&self) -> usize {
        self.bytes
    }

    pub fn heap_bytes(&self) -> usize {
        self.folded.capacity()
            + self.own.capacity()
            + self.differs.capacity() * 8
            + (self.off.capacity() + self.before.capacity() + self.own_off.capacity()) * 4
    }

    #[inline]
    pub fn folded(&self, i: usize) -> &[u8] {
        &self.folded[self.off[i] as usize..self.off[i + 1] as usize - 1]
    }

    /// The name as it is written.
    #[inline]
    pub fn get(&self, i: usize) -> &[u8] {
        let (word, bit) = (self.differs[i / 64], i % 64);
        if word >> bit & 1 == 0 {
            return self.folded(i);
        }
        let at = (self.before[i / 64] + (word & ((1 << bit) - 1)).count_ones()) as usize;
        &self.own[self.own_off[at] as usize..self.own_off[at + 1] as usize]
    }

    /// The folded names and where each starts.
    pub fn pool(&self) -> (&[u8], &[u32]) {
        (&self.folded, &self.off)
    }

    /// Adds a name. False, and nothing added, when there is no room for it: the pools hold 4 GiB each.
    pub fn push(&mut self, name: &[u8]) -> bool {
        const MOST: usize = u32::MAX as usize;
        if self.bytes + name.len() + 1 > MOST {
            return false;
        }
        let start = self.folded.len();
        crate::fold::fold_into(name, &mut self.folded);
        if self.folded.len() + 1 > MOST {
            self.folded.truncate(start);
            return false;
        }
        let i = self.len();
        if i.is_multiple_of(64) {
            self.differs.push(0);
            self.before.push(self.own_off.len() as u32 - 1);
        }
        if &self.folded[start..] != name {
            self.differs[i / 64] |= 1 << (i % 64);
            self.own.extend_from_slice(name);
            self.own_off.push(self.own.len() as u32);
        }
        self.folded.push(0);
        self.off.push(self.folded.len() as u32);
        self.bytes += name.len() + 1;
        true
    }

    /// The names in `pool`, each followed by a NUL and starting at `starts`, which has one more at the end.
    pub fn of_pool(pool: &[u8], starts: &[u32]) -> Option<Self> {
        const CHUNK: usize = 1 << 16;
        let n = starts.len() - 1;
        let parts: Vec<Option<Self>> = (0..n)
            .into_par_iter()
            .step_by(CHUNK)
            .map(|from| {
                let to = (from + CHUNK).min(n);
                let mut part = Self::default();
                part.reserve(to - from, (starts[to] - starts[from]) as usize);
                let mut names = starts[from..=to].windows(2);
                names.all(|at| part.push(&pool[at[0] as usize..at[1] as usize - 1])).then_some(part)
            })
            .collect();
        let parts: Vec<Self> = parts.into_iter().collect::<Option<_>>()?;
        let folded: usize = parts.iter().map(|part| part.folded.len()).sum();
        if folded > u32::MAX as usize {
            return None;
        }
        let mut all = Self::default();
        all.folded.reserve_exact(folded);
        all.off.reserve_exact(n);
        all.own.reserve_exact(parts.iter().map(|part| part.own.len()).sum());
        all.own_off.reserve_exact(parts.iter().map(|part| part.own_off.len() - 1).sum());
        all.differs.reserve_exact(n.div_ceil(64));
        all.before.reserve_exact(n.div_ceil(64));
        for part in parts {
            // Every part but the last has whole words of `differs`.
            let (folded, own, count) =
                (all.folded.len() as u32, all.own.len() as u32, all.own_off.len() as u32 - 1);
            all.folded.extend_from_slice(&part.folded);
            all.off.extend(part.off[1..].iter().map(|at| at + folded));
            all.differs.extend_from_slice(&part.differs);
            all.before.extend(part.before.iter().map(|before| before + count));
            all.own.extend_from_slice(&part.own);
            all.own_off.extend(part.own_off[1..].iter().map(|at| at + own));
            all.bytes += part.bytes;
        }
        Some(all)
    }

    pub fn reserve(&mut self, entries: usize, bytes: usize) {
        self.folded.reserve_exact(bytes);
        self.off.reserve_exact(entries);
    }

    /// Room for `entries` more with `bytes` more bytes, and for some after them.
    pub fn make_room(&mut self, entries: usize, bytes: usize) {
        room(&mut self.folded, bytes);
        room(&mut self.off, entries);
        room(&mut self.own, bytes);
        room(&mut self.own_off, entries);
    }

    pub fn trim(&mut self) {
        trim(&mut self.folded);
        trim(&mut self.off);
        trim(&mut self.differs);
        trim(&mut self.before);
        trim(&mut self.own);
        trim(&mut self.own_off);
    }
}

/// A number of bytes for each entry. Hardly any is 4 GiB or more; those are kept apart.
#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub struct Sizes {
    low: Vec<u32>,
    large: HashMap<u32, u64>,
}

impl Sizes {
    const LARGE: u32 = u32::MAX;

    pub fn zeros(len: usize) -> Self {
        Self { low: vec![0; len], large: HashMap::new() }
    }

    pub fn len(&self) -> usize {
        self.low.len()
    }

    pub fn is_empty(&self) -> bool {
        self.low.is_empty()
    }

    /// The number of entry `i`, which must be there.
    #[inline]
    pub fn at(&self, i: usize) -> u64 {
        match self.low[i] {
            Self::LARGE => self.large[&(i as u32)],
            low => u64::from(low),
        }
    }

    #[inline]
    pub fn get(&self, i: usize) -> Option<u64> {
        (i < self.len()).then(|| self.at(i))
    }

    /// Changes the number of entry `i`; nothing when there is none.
    pub fn set(&mut self, i: usize, size: u64) {
        let Some(low) = self.low.get_mut(i) else { return };
        let was = std::mem::replace(low, u32::try_from(size).unwrap_or(Self::LARGE));
        if *low == Self::LARGE {
            self.large.insert(i as u32, size);
        } else if was == Self::LARGE {
            self.large.remove(&(i as u32));
        }
    }

    pub fn push(&mut self, size: u64) {
        self.low.push(0);
        self.set(self.len() - 1, size);
    }

    pub fn resize(&mut self, len: usize) {
        if len < self.len() {
            self.large.retain(|&i, _| (i as usize) < len);
        }
        self.low.resize(len, 0);
    }

    pub fn iter(&self) -> impl Iterator<Item = u64> + '_ {
        (0..self.len()).map(|i| self.at(i))
    }

    pub fn heap_bytes(&self) -> usize {
        self.low.capacity() * 4 + self.large.capacity() * 17
    }

    pub(crate) fn of(sizes: &[u64]) -> Self {
        let low = sizes.par_iter().map(|&size| u32::try_from(size).unwrap_or(Self::LARGE)).collect();
        let large = sizes.iter().enumerate().filter(|&(_, &size)| size >= u64::from(Self::LARGE));
        Self { low, large: large.map(|(i, &size)| (i as u32, size)).collect() }
    }

    pub(crate) fn reserve(&mut self, more: usize) {
        self.low.reserve_exact(more);
    }

    pub(crate) fn make_room(&mut self, more: usize) {
        room(&mut self.low, more);
    }

    pub(crate) fn trim(&mut self) {
        trim(&mut self.low);
    }
}

const DATES: usize = 64;

/// A date for each entry. Files that were made together are beside each other and have nearly the same dates, so 64 of them
/// are kept as what each is later than one of them, in as few bytes as most of them need.
#[derive(Debug, Clone, Default)]
pub(crate) struct Dates {
    pages: Vec<Dated>,
    /// Those after the last whole page.
    tail: Vec<i64>,
}

#[derive(Debug, Clone)]
struct Dated {
    first: i64,
    /// A byte that says how many bytes each difference to `first` has, the 64 differences, and for each date that is
    /// too far away its place and the date, then `SPARE` bytes, so that eight can be read from anywhere. Its difference is the largest number there is, but with no bytes at all only the
    /// place says so.
    rest: Box<[u8]>,
}

impl Dated {
    const APART: usize = 9;
    const SPARE: usize = 7;

    fn of(dates: &[i64; DATES]) -> Self {
        let mut sorted = *dates;
        sorted.sort_unstable();
        let mut best = (DATES * 8, 8, sorted[0]);
        for width in 0..8 {
            // The largest number with so many bytes says that a date is kept apart.
            let span = if width == 0 { 0 } else { (1u64 << (8 * width)) - 2 };
            let (mut low, mut most, mut first) = (0, 0, sorted[0]);
            for high in 0..DATES {
                while sorted[high].wrapping_sub(sorted[low]) as u64 > span {
                    low += 1;
                }
                if high + 1 - low > most {
                    (most, first) = (high + 1 - low, sorted[low]);
                }
            }
            let bytes = width * DATES + (DATES - most) * Self::APART;
            if bytes < best.0 {
                best = (bytes, width, first);
            }
            if most == DATES {
                break;
            }
        }
        let (bytes, width, first) = best;
        let span = if width == 0 { 0 } else { u64::MAX >> (64 - 8 * width) };
        let mut rest = Vec::with_capacity(1 + bytes + Self::SPARE);
        rest.push(width as u8);
        let far = |date: i64| width < 8 && (date < first || date.wrapping_sub(first) as u64 >= span.max(1));
        for &date in dates {
            let more = if far(date) { span } else { date.wrapping_sub(first) as u64 };
            rest.extend_from_slice(&more.to_le_bytes()[..width]);
        }
        for (i, &date) in dates.iter().enumerate().filter(|&(_, &date)| far(date)) {
            rest.push(i as u8);
            rest.extend_from_slice(&date.to_le_bytes());
        }
        rest.extend_from_slice(&[0; Self::SPARE]);
        Self { first, rest: rest.into() }
    }

    fn apart(&self, width: usize, i: usize) -> Option<i64> {
        let apart = self.rest[1 + width * DATES..].as_chunks::<{ Self::APART }>().0;
        let date = &apart.iter().find(|date| usize::from(date[0]) == i)?[1..];
        Some(i64::from_le_bytes(date.try_into().ok()?))
    }

    #[inline]
    fn at(&self, i: usize) -> i64 {
        let width = usize::from(self.rest[0]);
        if width == 0 {
            return self.apart(0, i).unwrap_or(self.first);
        }
        // Eight bytes at once and what is too much cut off: no copy of a length that is known only here.
        let all = u64::MAX >> (64 - 8 * width);
        let Some(more) = self.rest.get(1 + i * width..).and_then(|rest| rest.first_chunk()) else { return 0 };
        let more = u64::from_le_bytes(*more) & all;
        if width < 8 && more == all {
            return self.apart(width, i).unwrap_or(self.first);
        }
        self.first.wrapping_add(more as i64)
    }

    fn all(&self) -> [i64; DATES] {
        std::array::from_fn(|i| self.at(i))
    }
}

impl Dates {
    pub fn len(&self) -> usize {
        self.pages.len() * DATES + self.tail.len()
    }

    /// The date of entry `i`, which must be there.
    #[inline]
    pub fn at(&self, i: usize) -> i64 {
        match self.pages.get(i / DATES) {
            Some(page) => page.at(i % DATES),
            None => self.tail[i - self.pages.len() * DATES],
        }
    }

    #[inline]
    pub fn get(&self, i: usize) -> Option<i64> {
        (i < self.len()).then(|| self.at(i))
    }

    /// Changes the date of entry `i`; nothing when there is none.
    pub fn set(&mut self, i: usize, date: i64) {
        let whole = self.pages.len() * DATES;
        if let Some(page) = self.pages.get_mut(i / DATES) {
            let mut dates = page.all();
            if dates[i % DATES] != date {
                dates[i % DATES] = date;
                *page = Dated::of(&dates);
            }
        } else if let Some(slot) = self.tail.get_mut(i - whole) {
            *slot = date;
        }
    }

    pub fn push(&mut self, date: i64) {
        self.tail.push(date);
        if let Ok(dates) = self.tail[..].try_into() {
            self.pages.push(Dated::of(dates));
            self.tail.clear();
        }
    }

    pub fn of(dates: &[i64]) -> Self {
        let (pages, tail) = dates.as_chunks::<DATES>();
        Self { pages: pages.par_iter().with_min_len(1 << 8).map(Dated::of).collect(), tail: tail.to_vec() }
    }

    pub fn iter(&self) -> impl Iterator<Item = i64> + '_ {
        self.pages.iter().flat_map(Dated::all).chain(self.tail.iter().copied())
    }

    /// The entries whose date `is` says yes to.
    #[cfg(target_os = "linux")]
    pub fn those(&self, is: impl Fn(i64) -> bool + Sync) -> Vec<u32> {
        let whole = self.pages.par_iter().with_min_len(1 << 10).enumerate().flat_map_iter(|(at, page)| {
            let dates = page.all().into_iter().enumerate().filter(|&(_, date)| is(date));
            dates.map(move |(i, _)| (at * DATES + i) as u32).collect::<Vec<_>>()
        });
        let mut all: Vec<u32> = whole.collect();
        let rest = self.tail.iter().enumerate().filter(|&(_, &date)| is(date));
        all.extend(rest.map(|(i, _)| (self.pages.len() * DATES + i) as u32));
        all
    }

    pub fn heap_bytes(&self) -> usize {
        self.pages.capacity() * size_of::<Dated>()
            + self.pages.iter().map(|page| page.rest.len()).sum::<usize>()
    }

    pub fn reserve(&mut self, more: usize) {
        self.pages.reserve_exact(more / DATES + 1);
    }

    pub fn make_room(&mut self, more: usize) {
        room(&mut self.pages, more / DATES + 1);
    }

    pub fn trim(&mut self) {
        trim(&mut self.pages);
    }
}

const PAGE: usize = 1024;
/// So many values can be named by half a byte.
const FEW: usize = 16;

#[derive(Debug, Clone)]
enum Page<T> {
    /// Every entry has this one.
    Same(T),
    /// The values, and which of them each entry has, two to a byte.
    Few(Vec<T>, Box<[u8; PAGE / 2]>),
    Each(Box<[T; PAGE]>),
}

/// A small value for each entry, kept a page at a time in as little as that page's values need.
#[derive(Debug, Clone)]
pub(crate) struct Paged<T> {
    pages: Vec<Page<T>>,
    len: usize,
}

impl<T> Default for Paged<T> {
    fn default() -> Self {
        Self { pages: Vec::new(), len: 0 }
    }
}

impl<T: Copy + Default + PartialEq> PartialEq for Paged<T> {
    fn eq(&self, other: &Self) -> bool {
        self.len == other.len && self.iter().eq(other.iter())
    }
}

impl<T: Copy + Default + PartialEq> Paged<T> {
    #[cfg(test)]
    pub fn len(&self) -> usize {
        self.len
    }

    /// The value of entry `i`, which must be there.
    #[inline]
    pub fn at(&self, i: usize) -> T {
        assert!(i < self.len, "entry {i} of {}", self.len);
        let place = i % PAGE;
        match &self.pages[i / PAGE] {
            Page::Same(value) => *value,
            Page::Few(values, which) => values[usize::from(which[place / 2] >> (place % 2 * 4) & 15)],
            Page::Each(values) => values[place],
        }
    }

    #[inline]
    pub fn get(&self, i: usize) -> Option<T> {
        (i < self.len).then(|| self.at(i))
    }

    /// Changes the value of entry `i`; nothing when there is none.
    pub fn set(&mut self, i: usize, value: T) {
        if i < self.len && self.at(i) != value {
            self.put(i, value);
        }
    }

    fn put(&mut self, i: usize, value: T) {
        let place = i % PAGE;
        let page = &mut self.pages[i / PAGE];
        if let Page::Same(same) = page {
            *page = Page::Few(vec![*same], Box::new([0; PAGE / 2]));
        }
        if let Page::Few(values, which) = page {
            let at = values.iter().position(|v| *v == value).unwrap_or_else(|| {
                values.push(value);
                values.len() - 1
            });
            if at < FEW {
                let (byte, shift) = (&mut which[place / 2], place % 2 * 4);
                *byte = *byte & !(15 << shift) | (at as u8) << shift;
                return;
            }
            let mut each = Box::new([T::default(); PAGE]);
            for (i, slot) in each.iter_mut().enumerate() {
                *slot = values[usize::from(which[i / 2] >> (i % 2 * 4) & 15)];
            }
            *page = Page::Each(each);
        }
        if let Page::Each(values) = page {
            values[place] = value;
        }
    }

    pub fn push(&mut self, value: T) {
        let i = self.len;
        self.len += 1;
        if i.is_multiple_of(PAGE) {
            self.pages.push(Page::Same(value));
        } else {
            self.set(i, value);
        }
    }

    pub fn iter(&self) -> impl Iterator<Item = T> + '_ {
        (0..self.len).map(|i| self.at(i))
    }

    pub fn heap_bytes(&self) -> usize {
        let of = |page: &Page<T>| match page {
            Page::Same(_) => 0,
            Page::Few(values, _) => values.capacity() * size_of::<T>() + PAGE / 2,
            Page::Each(_) => PAGE * size_of::<T>(),
        };
        self.pages.capacity() * size_of::<Page<T>>() + self.pages.iter().map(of).sum::<usize>()
    }
}

impl<T: Copy + Default + PartialEq + Send + Sync> Paged<T> {
    pub fn of(values: &[T]) -> Self {
        let page = |values: &[T]| {
            if values.iter().all(|value| *value == values[0]) {
                return Page::Same(values[0]);
            }
            let mut page: Self = values.iter().copied().collect();
            page.pages.swap_remove(0)
        };
        Self { pages: values.par_chunks(PAGE).with_min_len(1 << 4).map(page).collect(), len: values.len() }
    }
}

impl<T: Copy + Default + PartialEq> FromIterator<T> for Paged<T> {
    fn from_iter<I: IntoIterator<Item = T>>(values: I) -> Self {
        let mut all = Self::default();
        values.into_iter().for_each(|value| all.push(value));
        all
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// A number that looks random, from the one before.
    fn next(seed: &mut u64) -> u64 {
        *seed = seed.wrapping_mul(6_364_136_223_846_793_005).wrapping_add(1_442_695_040_888_963_407);
        *seed >> 33
    }

    #[test]
    fn names_come_back_as_written_and_folded() {
        let kinds: [&[u8]; 8] = [
            b"plain",
            b"README",
            "\u{c4}rger".as_bytes(),
            "stra\u{df}e".as_bytes(),
            b"bad\xffByte",
            b"a",
            b"Z",
            "\u{fb01}le".as_bytes(),
        ];
        let mut seed = 1;
        // More than one part of `of_pool`, and an end within a word.
        let written: Vec<Vec<u8>> = (0..150_001u32)
            .map(|i| {
                let mut name = kinds[next(&mut seed) as usize % kinds.len()].to_vec();
                name.extend_from_slice((i % 977).to_string().as_bytes());
                name
            })
            .collect();
        let (mut pushed, mut pool, mut starts) = (Names::default(), Vec::new(), vec![0u32]);
        for name in &written {
            assert!(pushed.push(name));
            pool.extend_from_slice(name);
            pool.push(0);
            starts.push(pool.len() as u32);
        }
        let read = Names::of_pool(&pool, &starts).unwrap();
        assert!(read == pushed, "the names read at once are those added one by one");
        assert_eq!((read.len(), read.bytes()), (written.len(), pool.len()));
        for (i, name) in written.iter().enumerate() {
            assert_eq!(read.get(i), &name[..]);
            assert_eq!(read.folded(i), &crate::fold::fold(name)[..]);
        }
        assert!(
            read.heap_bytes() < pool.len() * 2 + starts.len() * 8,
            "less than two pools with their offsets"
        );
    }

    #[test]
    fn dates_keep_what_an_array_keeps() {
        let mut seed = 3;
        let (mut dates, mut array) = (Dates::default(), Vec::new());
        let now = 133_800_000_000_000_000i64;
        for round in 0..40_000usize {
            // All the same, close together, some far away, anything at all.
            let date = match round / 640 % 7 {
                0 => now,
                1 => now + next(&mut seed) as i64 % 250,
                2 => now - next(&mut seed) as i64 % 70_000,
                3 if !next(&mut seed).is_multiple_of(9) => now + next(&mut seed) as i64 % 5_000_000,
                4 if !next(&mut seed).is_multiple_of(20) => now,
                5 => now + next(&mut seed) as i64 * 10_000,
                _ => [0, 1, -1, i64::MAX, i64::MIN, now + 255, now + 256][next(&mut seed) as usize % 7],
            };
            if round % 4 == 3 {
                let i = next(&mut seed) as usize % array.len();
                dates.set(i, date);
                array[i] = date;
            } else {
                dates.push(date);
                array.push(date);
            }
        }
        assert!(dates.iter().eq(array.iter().copied()) && (0..array.len()).all(|i| dates.at(i) == array[i]));
        assert!(Dates::of(&array).iter().eq(array.iter().copied()));
        assert_eq!((dates.len(), dates.get(array.len())), (array.len(), None));
        dates.set(array.len(), 1);
        #[cfg(target_os = "linux")]
        {
            let want: Vec<u32> = (0..array.len() as u32).filter(|&i| array[i as usize] == now).collect();
            assert_eq!(dates.those(|date| date == now), want);
        }
        let near: Vec<i64> = (0..6400).map(|i| now + i * 3).collect();
        assert!(Dates::of(&near).heap_bytes() < near.len() * 2);
    }

    #[test]
    fn sizes_and_pages_keep_what_an_array_keeps() {
        let mut seed = 7;
        let (mut sizes, mut array) = (Sizes::default(), Vec::new());
        let (mut paged, mut values) = (Paged::<u32>::default(), Vec::<u32>::new());
        for round in 0..60_000usize {
            let size = match next(&mut seed) % 5 {
                0 => u64::from(u32::MAX) - 1 + next(&mut seed) % 3,
                1 => next(&mut seed) << 20,
                _ => next(&mut seed) % 9000,
            };
            // Pages with one value, with few, and with many.
            let value = match round / 5000 % 3 {
                0 => 7,
                1 => next(&mut seed) as u32 % 16,
                _ => next(&mut seed) as u32,
            };
            if round % 3 == 2 {
                let i = next(&mut seed) as usize % array.len();
                sizes.set(i, size);
                array[i] = size;
                paged.set(i, value);
                values[i] = value;
            } else {
                sizes.push(size);
                array.push(size);
                paged.push(value);
                values.push(value);
            }
        }
        assert!(sizes.iter().eq(array.iter().copied()) && paged.iter().eq(values.iter().copied()));
        assert_eq!(sizes.large.len(), array.iter().filter(|&&size| size >= u64::from(u32::MAX)).count());
        assert_eq!((sizes.get(array.len()), paged.get(values.len())), (None, None));
        assert!(Sizes::of(&array) == sizes && Paged::of(&values) == paged);
        sizes.set(array.len(), 1);
        paged.set(values.len(), 1);
        sizes.resize(array.len() / 2);
        sizes.resize(array.len());
        let half = array.len() / 2;
        array[half..].fill(0);
        // `len / 2` is where the zeros begin in both.
        assert!(sizes.iter().eq(array.iter().copied()));
        let same: Paged<u32> = std::iter::repeat_n(3, 100_000).collect();
        assert!(same.heap_bytes() < 10_000 && same.len() == 100_000 && same.at(99_999) == 3);
    }
}
