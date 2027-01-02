//! The properties found so far, kept apart from the index. Records are keyed by path, which
//! survives a rescan or compaction renumbering the entries; `attach` finds each record's entry
//! in the current index and searches look properties up by entry number.
//!
//! On disk (all integers little-endian):
//! `"EVWPRP\0\0" | version u32 | count u32`, then per record `path_len u32 | path | marks u32 | fields`,
//! where fields are written by `put_props`. A loaded file is checked as it is read.

use rayon::prelude::*;
use std::collections::{HashMap, HashSet};
use std::io;
use std::path::Path;
use std::sync::Arc;

use super::packed::{Packed, PackedRef};
use super::{Props, PropsRef};
use crate::Index;

/// Where the query engine gets properties from.
pub trait PropSource: Sync {
    /// The entries whose properties satisfy `test`, in no order. `test` runs on several threads.
    fn matching(&self, test: &(dyn Fn(u32, PropsRef<'_>) -> bool + Sync)) -> Vec<u32>;
    fn get(&self, id: u32) -> Option<PropsRef<'_>>;
}

/// `Record::id` of a record that belongs to no entry (any more).
const NO_ENTRY: u32 = u32::MAX;

#[derive(Debug, Clone)]
struct Record {
    /// The entry `by_id` finds this record for.
    id: u32,
    /// `Marks::stamp` of the tags, rating and comment the desktop gave the file when the record was made.
    marks: u32,
    /// Where its path is: the number of the folder in `Folders`, and its name there.
    folder: u32,
    name: Box<[u8]>,
    props: Packed,
    /// Who the file belongs to, who the record is counted for.
    owner: u32,
}

impl Record {
    /// What it is counted for: with the path of the folder, which it may be the only one in.
    fn bytes(&self, folders: &Folders) -> usize {
        let path = folders.list[self.folder as usize].len() + self.name.len();
        std::mem::size_of::<Record>() + 9 + path + self.props.heap_bytes()
    }

    fn path(&self, folders: &Folders) -> Vec<u8> {
        [&folders.list[self.folder as usize], &*self.name].concat()
    }
}

/// The folders the recorded files are in, each once: most of a path is its folder, which many files share.
#[derive(Debug, Clone, Default)]
struct Folders {
    /// With the separator at the end.
    list: Vec<Arc<[u8]>>,
    numbers: HashMap<Arc<[u8]>, u32>,
}

impl Folders {
    /// The folder and the name of `path`, for a record.
    fn split(&mut self, path: &[u8]) -> (u32, Box<[u8]>) {
        let (folder, name) = path.split_at(path.iter().rposition(|&b| b == b'/').map_or(0, |at| at + 1));
        let number = self.numbers.get(folder).copied().unwrap_or_else(|| {
            let (folder, number) = (Arc::from(folder), self.list.len() as u32);
            self.list.push(Arc::clone(&folder));
            self.numbers.insert(folder, number);
            number
        });
        (number, name.into())
    }

    /// Lets go of the folders none of `records` is in.
    fn tidy(&mut self, records: &mut [Record]) {
        let old = std::mem::take(self);
        let mut to = vec![u32::MAX; old.list.len()];
        for record in records {
            let number = &mut to[record.folder as usize];
            if *number == u32::MAX {
                *number = self.list.len() as u32;
                self.list.push(Arc::clone(&old.list[record.folder as usize]));
            }
            record.folder = *number;
        }
        self.list.shrink_to_fit();
        self.numbers = self.list.iter().zip(0..).map(|(folder, n)| (Arc::clone(folder), n)).collect();
    }

    fn heap_bytes(&self) -> usize {
        // (An `Arc` keeps two counts beside what it holds.)
        self.list.iter().map(|folder| folder.len() + 16).sum::<usize>()
            + self.list.capacity() * std::mem::size_of::<Arc<[u8]>>()
            + self.numbers.capacity() * (std::mem::size_of::<(Arc<[u8]>, u32)>() + 1)
    }
}

#[derive(Debug, Clone)]
pub struct PropStore {
    records: Vec<Record>,
    folders: Folders,
    /// Entry number to position in `records`, for the index last attached.
    by_id: HashMap<u32, u32>,
    /// What the records of each owner's files take, those of `NO_ENTRY` included, and what these take together.
    used: HashMap<u32, usize>,
    dead: usize,
    /// The owners for whom a record had no room since the last `attach`.
    full: HashSet<u32>,
    /// What the records of one owner may take: other accounts' files keep their room, whatever one account makes.
    limit: usize,
}

/// `PropStore::limit`: about 1.4 million media files, at some 190 bytes each.
const LIMIT: usize = 256 << 20;

impl Default for PropStore {
    fn default() -> Self {
        PropStore {
            records: Vec::new(),
            folders: Folders::default(),
            by_id: HashMap::new(),
            used: HashMap::new(),
            dead: 0,
            full: HashSet::new(),
            limit: LIMIT,
        }
    }
}

const MAGIC: [u8; 8] = *b"EVWPRP\0\0";
/// Raised as well when the readers of files find more than before: what is kept would stay without it.
const VERSION: u32 = 20;

impl PropStore {
    pub fn new() -> Self {
        Self::default()
    }

    pub fn len(&self) -> usize {
        self.records.len()
    }

    pub fn is_empty(&self) -> bool {
        self.records.is_empty()
    }

    /// What the records take in memory.
    pub fn heap_bytes(&self) -> usize {
        self.records.capacity() * std::mem::size_of::<Record>()
            + self.by_id.capacity() * 9
            + self.folders.heap_bytes()
            + self.records.iter().map(|r| r.name.len() + r.props.heap_bytes()).sum::<usize>()
    }

    /// Records held, those of files that changed since the last `attach` included.
    pub fn held(&self) -> usize {
        self.records.len()
    }

    /// Matches the records to the entries of `index`. Records whose path is gone are dropped.
    /// A path recorded twice (a file made again gets a new entry, and its properties a new record) keeps the later one.
    pub fn attach(&mut self, index: &Index) {
        // So many at a time: all of the paths can be more than the records.
        const PART: usize = 1 << 16;
        let mut found = Vec::with_capacity(self.records.len());
        for part in self.records.chunks(PART) {
            let paths: Vec<Vec<u8>> = part.iter().map(|r| r.path(&self.folders)).collect();
            found.extend(index.find_paths(&paths.iter().map(Vec::as_slice).collect::<Vec<_>>()));
        }
        let mut seen = HashSet::new();
        for slot in found.iter_mut().rev() {
            if slot.is_some_and(|id| !seen.insert(id)) {
                *slot = None;
            }
        }
        let mut keep = found.iter();
        self.records.retain(|_| keep.next().is_some_and(Option::is_some));
        self.records.shrink_to_fit();
        self.folders.tidy(&mut self.records);
        self.by_id.clear();
        self.used.clear();
        self.full.clear();
        self.dead = 0;
        for (pos, id) in found.into_iter().flatten().enumerate() {
            let record = &mut self.records[pos];
            (record.id, record.owner) = (id, index.perm(id).uid);
            *self.used.entry(record.owner).or_default() += record.bytes(&self.folders);
            self.by_id.insert(id, pos as u32);
        }
    }

    /// Takes the records of no entry away, as the next `attach` would.
    fn drop_dead(&mut self) {
        let (used, folders) = (&mut self.used, &self.folders);
        self.records.retain(|record| {
            if record.id == NO_ENTRY
                && let Some(used) = used.get_mut(&record.owner)
            {
                *used = used.saturating_sub(record.bytes(folders));
            }
            record.id != NO_ENTRY
        });
        self.folders.tidy(&mut self.records);
        self.dead = 0;
        self.by_id = self.records.iter().enumerate().map(|(pos, record)| (record.id, pos as u32)).collect();
    }

    /// Whether `more` bytes for a file of `owner` are within the limit. Root can fill the memory anyway, and the files of
    /// the system are its.
    fn has_room(&mut self, owner: u32, more: usize) -> bool {
        let over = |store: &Self| store.used.get(&owner).copied().unwrap_or(0) + more > store.limit;
        if owner == 0 || !over(self) {
            return true;
        }
        if self.dead > self.limit / 8 {
            self.drop_dead();
        }
        !over(self)
    }

    /// The owners some of whose files have no record because the others take all the room an owner has.
    pub fn full(&self) -> impl Iterator<Item = u32> + '_ {
        self.full.iter().copied()
    }

    /// Follows `index` when it is a later version of the one last attached, changed only by `Index::apply` (entries keep
    /// their numbers, removed ones are marked, new ones come after): the records of removed entries are let go, without
    /// looking every path up again as `attach` does. Their records stay until the next `attach`.
    pub fn follow(&mut self, index: &Index) {
        let (records, dead, folders) = (&mut self.records, &mut self.dead, &self.folders);
        self.by_id.retain(|&id, &mut pos| {
            let there = (id as usize) < index.len() && !index.is_deleted(id);
            if !there {
                let record = &mut records[pos as usize];
                record.id = NO_ENTRY;
                *dead += record.bytes(folders);
            }
            there
        });
    }

    /// Gives the records that `follow` let go to the entries their files have since a folder above them was renamed or
    /// moved, so they are not read again. `moves` are old and new paths as `find_paths` takes them, in the order they
    /// happened. Left to be read are a file that was renamed itself (programs that write tags rename files as well, and may
    /// set the date back), one whose size or date is another one now, and one `keep` refuses (by its old path and its
    /// entry). Returns how many were found again.
    pub fn follow_moves(
        &mut self,
        index: &Index,
        moves: &[(Vec<u8>, Vec<u8>)],
        keep: impl Fn(&[u8], u32) -> bool,
    ) -> usize {
        let mut from: HashMap<&[u8], Vec<(usize, &[u8])>> = HashMap::new();
        for (n, (old, new)) in moves.iter().enumerate() {
            from.entry(old).or_default().push((n, new));
        }
        let moved = |path: &[u8]| -> Option<Vec<u8>> {
            let (mut at, mut next) = (path.to_vec(), 0);
            // The first move from here on of the file or of a folder it is in, then the next one after that.
            loop {
                let ends = (1..at.len()).filter(|&end| at[end] == b'/').chain([at.len()]);
                let first = ends
                    .filter_map(|end| {
                        let all = from.get(&at[..end])?;
                        all.iter().find(|&&(n, _)| n >= next).map(|&(n, new)| (n, end, new))
                    })
                    .min_by_key(|&(n, ..)| n);
                let Some((n, end, new)) = first else { break };
                if end == at.len() {
                    return None;
                }
                at = [new, &at[end..]].concat();
                next = n + 1;
            }
            (next > 0).then_some(at)
        };
        let gone: Vec<(usize, Vec<u8>)> = self
            .records
            .par_iter()
            .enumerate()
            .filter(|(_, record)| record.id == NO_ENTRY)
            .filter_map(|(pos, record)| Some((pos, moved(&record.path(&self.folders))?)))
            .collect();
        let paths: Vec<&[u8]> = gone.iter().map(|(_, path)| path.as_slice()).collect();
        let mut count = 0;
        for (id, &(pos, _)) in index.find_paths(&paths).into_iter().zip(&gone) {
            let Some(id) = id.filter(|&id| !index.is_deleted(id) && !index.is_dir(id)) else { continue };
            let record = &self.records[pos];
            if (record.props.size, record.props.mtime) != (index.size(id), index.content_date(id))
                || !self.is_stale(index, id)
                || !keep(&record.path(&self.folders), id)
            {
                continue;
            }
            self.forget(id);
            let record = &mut self.records[pos];
            let before = record.bytes(&self.folders);
            let owner = std::mem::replace(&mut record.owner, index.perm(id).uid);
            record.id = id;
            (record.folder, record.name) = self.folders.split(&index.lookup_path(id));
            let after = record.bytes(&self.folders);
            self.dead = self.dead.saturating_sub(before);
            let used = self.used.entry(owner).or_default();
            *used = used.saturating_sub(before);
            *self.used.entry(self.records[pos].owner).or_default() += after;
            self.by_id.insert(id, pos as u32);
            count += 1;
        }
        count
    }

    /// Lets go of the record of entry `id`, so it is read again (its `.metadata.efu` changed). The record itself stays
    /// until the next `attach`, which keeps the later one of a path recorded twice.
    pub fn forget(&mut self, id: u32) {
        if let Some(pos) = self.by_id.remove(&id) {
            let record = &mut self.records[pos as usize];
            record.id = NO_ENTRY;
            self.dead += record.bytes(&self.folders);
        }
    }

    /// Whether entry `id` has no up-to-date record and there is room for one.
    pub fn is_stale(&self, index: &Index, id: u32) -> bool {
        match self.get(id) {
            Some(props) => props.stamp() != (index.size(id), index.content_date(id)),
            None => self.takes(index, id),
        }
    }

    /// Whether a record may be made for entry `id`: not when its owner's files have used up their room.
    pub fn takes(&self, index: &Index, id: u32) -> bool {
        self.full.is_empty() || self.by_id.contains_key(&id) || !self.full.contains(&index.perm(id).uid)
    }

    /// `Marks::stamp` of what the desktop gave entry `id` when its record was made; 0 without a record.
    pub fn marks(&self, id: u32) -> u32 {
        self.by_id.get(&id).map_or(0, |&pos| self.records[pos as usize].marks)
    }

    /// Records the properties of entry `id`, replacing an older record.
    pub fn insert(&mut self, index: &Index, id: u32, props: Props) {
        self.insert_marked(index, id, props, 0);
    }

    /// The same, with the stamp of the `Marks` that are among them.
    pub fn insert_marked(&mut self, index: &Index, id: u32, props: Props, marks: u32) {
        let packed = Packed::new(&props);
        let owner = index.perm(id).uid;
        if let Some(&pos) = self.by_id.get(&id) {
            let more = packed.heap_bytes().saturating_sub(self.records[pos as usize].props.heap_bytes());
            let packed = if self.has_room(owner, more) {
                packed
            } else {
                self.full.insert(owner);
                Packed::new(&Props { size: props.size, mtime: props.mtime, ..Props::default() })
            };
            let record = &mut self.records[self.by_id[&id] as usize];
            let before = record.bytes(&self.folders);
            (record.props, record.marks) = (packed, marks);
            let used = self.used.entry(record.owner).or_default();
            *used = (*used + record.bytes(&self.folders)).saturating_sub(before);
            return;
        }
        // Kept in the form `attach` finds paths by, or on Windows every record was dropped at the next attach.
        let (folder, name) = self.folders.split(&index.lookup_path(id));
        let record = Record { id, marks, folder, name, props: packed, owner };
        let bytes = record.bytes(&self.folders);
        if !self.has_room(owner, bytes) {
            self.full.insert(owner);
            return;
        }
        *self.used.entry(owner).or_default() += bytes;
        self.by_id.insert(id, self.records.len() as u32);
        self.records.push(record);
    }

    pub fn save(&self, path: &Path) -> io::Result<()> {
        crate::savefile::save(path, |out| {
            out.write_all(&MAGIC)?;
            out.write_all(&VERSION.to_le_bytes())?;
            out.write_all(&(self.records.len() as u32).to_le_bytes())?;
            let mut record = Vec::new();
            for r in &self.records {
                record.clear();
                let folder = &self.folders.list[r.folder as usize];
                record.extend_from_slice(&((folder.len() + r.name.len()) as u32).to_le_bytes());
                record.extend_from_slice(folder);
                record.extend_from_slice(&r.name);
                record.extend_from_slice(&r.marks.to_le_bytes());
                put_props(&mut record, &r.props.unpack());
                out.write_all(&record)?;
            }
            Ok(())
        })
    }

    /// Reads a saved store. Call `attach` before searching with it.
    pub fn load(path: &Path) -> io::Result<PropStore> {
        let data = crate::savefile::load(path, 1 << 31)?;
        let bad = || io::Error::new(io::ErrorKind::InvalidData, "properties file is damaged");
        let mut r = Cursor(&data);
        if r.take(8).ok_or_else(bad)? != MAGIC {
            return Err(bad());
        }
        let version = r.u32().ok_or_else(bad)?;
        if version != VERSION {
            let why = "another version of Everywhere wrote them; they are read again";
            return Err(io::Error::new(io::ErrorKind::InvalidData, why));
        }
        let count = r.u32().ok_or_else(bad)? as usize;
        // A record is at least its path length and the fixed fields.
        let mut records = Vec::with_capacity(count.min(data.len() / 64));
        let mut folders = Folders::default();
        for _ in 0..count {
            let len = r.u32().ok_or_else(bad)? as usize;
            let (folder, name) = folders.split(r.take(len).ok_or_else(bad)?);
            let marks = r.u32().ok_or_else(bad)?;
            let props = Packed::new(&get_props(&mut r).ok_or_else(bad)?);
            records.push(Record { id: NO_ENTRY, marks, folder, name, props, owner: 0 });
        }
        if !r.0.is_empty() {
            return Err(bad());
        }
        Ok(PropStore { records, folders, ..PropStore::default() })
    }
}

impl PropSource for PropStore {
    fn matching(&self, test: &(dyn Fn(u32, PropsRef<'_>) -> bool + Sync)) -> Vec<u32> {
        // In the order of the records, which is about that of their memory.
        self.records
            .par_iter()
            .with_min_len(1024)
            .filter(|r| r.id != NO_ENTRY && test(r.id, PropsRef::Packed(PackedRef(&r.props))))
            .map(|r| r.id)
            .collect()
    }

    fn get(&self, id: u32) -> Option<PropsRef<'_>> {
        self.by_id.get(&id).map(|&pos| PropsRef::Packed(PackedRef(&self.records[pos as usize].props)))
    }
}

impl Props {
    /// The fields as bytes, for the saved file and the wire.
    pub fn encode(&self, out: &mut Vec<u8>) {
        put_props(out, self);
    }

    /// Reads what `encode` wrote; `None` if the bytes are not exactly one record.
    pub fn decode(data: &[u8]) -> Option<Props> {
        let mut r = Cursor(data);
        let p = get_props(&mut r)?;
        r.0.is_empty().then_some(p)
    }

    /// Whether anything was found (a record may only mark a file as looked at).
    pub fn is_empty(&self) -> bool {
        let blank = Props { size: self.size, mtime: self.mtime, ..Props::default() };
        *self == blank
    }
}

struct Cursor<'a>(&'a [u8]);

impl<'a> Cursor<'a> {
    fn take(&mut self, n: usize) -> Option<&'a [u8]> {
        let (head, rest) = self.0.split_at_checked(n)?;
        self.0 = rest;
        Some(head)
    }

    fn u8(&mut self) -> Option<u8> {
        self.take(1).map(|b| b[0])
    }

    fn u32(&mut self) -> Option<u32> {
        self.take(4).map(|b| u32::from_le_bytes([b[0], b[1], b[2], b[3]]))
    }

    fn u64(&mut self) -> Option<u64> {
        self.take(8).map(|b| u64::from_le_bytes(b.try_into().unwrap_or([0; 8])))
    }

    fn text(&mut self) -> Option<Option<Box<str>>> {
        let len = self.u32()?;
        if len == u32::MAX {
            return Some(None);
        }
        let b = self.take(len as usize)?;
        Some(Some(String::from_utf8_lossy(b).into_owned().into_boxed_str()))
    }
}

fn put_text(out: &mut Vec<u8>, t: &Option<Box<str>>) {
    match t {
        Some(s) => {
            out.extend_from_slice(&(s.len() as u32).to_le_bytes());
            out.extend_from_slice(s.as_bytes());
        }
        None => out.extend_from_slice(&u32::MAX.to_le_bytes()),
    }
}

fn put_props(out: &mut Vec<u8>, p: &Props) {
    out.extend_from_slice(&p.size.to_le_bytes());
    out.extend_from_slice(&p.mtime.to_le_bytes());
    for t in [
        &p.title,
        &p.artist,
        &p.album,
        &p.album_artist,
        &p.genre,
        &p.comment,
        &p.camera_maker,
        &p.camera_model,
        &p.audio_format,
        &p.lens_model,
        &p.video_format,
        &p.authors,
        &p.last_author,
        &p.company,
        &p.orientation,
        &p.subject,
        &p.keywords,
        &p.category,
    ] {
        put_text(out, t);
    }
    for n in [p.track, p.year, p.audio_bitrate, p.sample_rate, p.width, p.height] {
        out.extend_from_slice(&n.to_le_bytes());
    }
    out.extend_from_slice(&p.length_ms.to_le_bytes());
    out.extend_from_slice(&p.date_taken.to_le_bytes());
    out.extend_from_slice(&[p.channels, p.bits_per_sample, p.bit_depth]);
    for n in [p.iso_speed, p.f_stop, p.focal_length, p.exposure_us, p.frame_rate, p.frame_count] {
        out.extend_from_slice(&n.to_le_bytes());
    }
    out.extend_from_slice(&[p.video_tracks, p.audio_tracks]);
    for n in [p.page_count, p.slide_count, p.word_count, p.line_count] {
        out.extend_from_slice(&n.to_le_bytes());
    }
    for n in [p.latitude, p.longitude, p.altitude] {
        out.extend_from_slice(&n.to_le_bytes());
    }
    out.extend_from_slice(&p.video_bitrate.to_le_bytes());
    // Appended after the numbers so a reader that predates them still finds its fields first.
    for t in [&p.composer, &p.conductor, &p.copyright, &p.description, &p.encoded_by, &p.publisher] {
        put_text(out, t);
    }
    for n in [p.horizontal_resolution, p.vertical_resolution] {
        out.extend_from_slice(&n.to_le_bytes());
    }
    for t in [
        &p.contrast,
        &p.saturation,
        &p.exposure_program,
        &p.flash_mode,
        &p.light_source,
        &p.metering_mode,
        &p.white_balance,
        &p.exif_version,
        &p.initial_key,
        &p.mood,
        &p.period,
        &p.parental_rating,
        &p.part_of_set,
        &p.director,
        &p.writer,
        &p.producer,
        &p.content_status,
        &p.document_content_type,
        &p.software,
    ] {
        put_text(out, t);
    }
    for n in [p.focal_length_35mm, p.max_aperture, p.subject_distance, p.beats_per_minute] {
        out.extend_from_slice(&n.to_le_bytes());
    }
    for n in [p.brightness, p.exposure_bias] {
        out.extend_from_slice(&n.to_le_bytes());
    }
    for n in [p.date_encoded, p.date_released] {
        out.extend_from_slice(&n.to_le_bytes());
    }
    out.extend_from_slice(&p.total_editing_time_ms.to_le_bytes());
    for t in [&p.product_name, &p.product_version, &p.file_version, &p.trademarks, &p.signature_name] {
        put_text(out, t);
    }
    out.extend_from_slice(&p.signature_time.to_le_bytes());
    for n in [p.date_content_created, p.date_printed, p.date_saved] {
        out.extend_from_slice(&n.to_le_bytes());
    }
    put_text(out, &p.from);
    put_text(out, &p.to);
    for n in [p.date_sent, p.date_received] {
        out.extend_from_slice(&n.to_le_bytes());
    }
    out.push(p.subtitle_tracks);
    out.push(p.rating);
}

fn get_props(r: &mut Cursor<'_>) -> Option<Props> {
    let (size, mtime) = (r.u64()?, r.u64()? as i64);
    let mut t = || r.text();
    let (title, artist, album, album_artist) = (t()?, t()?, t()?, t()?);
    let (genre, comment, camera_maker, camera_model, audio_format, lens_model, video_format) =
        (t()?, t()?, t()?, t()?, t()?, t()?, t()?);
    let (authors, last_author, company) = (t()?, t()?, t()?);
    let (orientation, subject, keywords, category) = (t()?, t()?, t()?, t()?);
    let (track, year, audio_bitrate, sample_rate, width, height) =
        (r.u32()?, r.u32()?, r.u32()?, r.u32()?, r.u32()?, r.u32()?);
    let (length_ms, date_taken) = (r.u64()?, r.u64()? as i64);
    let (channels, bits_per_sample, bit_depth) = (r.u8()?, r.u8()?, r.u8()?);
    let (iso_speed, f_stop, focal_length, exposure_us) = (r.u32()?, r.u32()?, r.u32()?, r.u32()?);
    let (frame_rate, frame_count) = (r.u32()?, r.u32()?);
    let (video_tracks, audio_tracks) = (r.u8()?, r.u8()?);
    let (page_count, slide_count, word_count, line_count) = (r.u32()?, r.u32()?, r.u32()?, r.u32()?);
    let (latitude, longitude, altitude) = (r.u32()? as i32, r.u32()? as i32, r.u32()? as i32);
    let video_bitrate = r.u32()?;
    let composer = r.text()?;
    let conductor = r.text()?;
    let copyright = r.text()?;
    let description = r.text()?;
    let encoded_by = r.text()?;
    let publisher = r.text()?;
    let horizontal_resolution = r.u32()?;
    let vertical_resolution = r.u32()?;
    let (
        contrast,
        saturation,
        exposure_program,
        flash_mode,
        light_source,
        metering_mode,
        white_balance,
        exif_version,
        initial_key,
        mood,
        period,
        parental_rating,
        part_of_set,
        director,
        writer,
        producer,
        content_status,
        document_content_type,
        software,
    ) = (
        r.text()?,
        r.text()?,
        r.text()?,
        r.text()?,
        r.text()?,
        r.text()?,
        r.text()?,
        r.text()?,
        r.text()?,
        r.text()?,
        r.text()?,
        r.text()?,
        r.text()?,
        r.text()?,
        r.text()?,
        r.text()?,
        r.text()?,
        r.text()?,
        r.text()?,
    );
    let (focal_length_35mm, max_aperture, subject_distance, beats_per_minute) =
        (r.u32()?, r.u32()?, r.u32()?, r.u32()?);
    let (brightness, exposure_bias) = (r.u32()? as i32, r.u32()? as i32);
    let date_encoded = r.u64()? as i64;
    let date_released = r.u64()? as i64;
    let total_editing_time_ms = r.u64()?;
    let (product_name, product_version, file_version) = (r.text()?, r.text()?, r.text()?);
    let (trademarks, signature_name) = (r.text()?, r.text()?);
    let signature_time = r.u64()? as i64;
    let (date_content_created, date_printed, date_saved) =
        (r.u64()? as i64, r.u64()? as i64, r.u64()? as i64);
    let (from, to) = (r.text()?, r.text()?);
    let (date_sent, date_received) = (r.u64()? as i64, r.u64()? as i64);
    let subtitle_tracks = r.u8()?;
    let rating = r.u8()?;
    Some(Props {
        size,
        mtime,
        title,
        artist,
        album,
        album_artist,
        genre,
        comment,
        camera_maker,
        camera_model,
        audio_format,
        lens_model,
        video_format,
        authors,
        last_author,
        company,
        orientation,
        subject,
        keywords,
        category,
        track,
        year,
        length_ms,
        audio_bitrate,
        sample_rate,
        channels,
        bits_per_sample,
        width,
        height,
        bit_depth,
        date_taken,
        iso_speed,
        f_stop,
        focal_length,
        exposure_us,
        frame_rate,
        frame_count,
        video_tracks,
        audio_tracks,
        page_count,
        slide_count,
        word_count,
        line_count,
        latitude,
        longitude,
        altitude,
        video_bitrate,
        composer,
        conductor,
        copyright,
        description,
        encoded_by,
        publisher,
        horizontal_resolution,
        vertical_resolution,
        contrast,
        saturation,
        exposure_program,
        flash_mode,
        light_source,
        metering_mode,
        white_balance,
        exif_version,
        initial_key,
        mood,
        period,
        parental_rating,
        part_of_set,
        director,
        writer,
        producer,
        content_status,
        document_content_type,
        software,
        focal_length_35mm,
        max_aperture,
        subject_distance,
        beats_per_minute,
        brightness,
        exposure_bias,
        date_encoded,
        date_released,
        total_editing_time_ms,
        product_name,
        product_version,
        file_version,
        trademarks,
        signature_name,
        signature_time,
        date_content_created,
        date_printed,
        date_saved,
        from,
        to,
        date_sent,
        date_received,
        subtitle_tracks,
        rating,
        // Not kept in the file: read when a search asks.
        subtitle: None,
        compilation: false,
    })
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::props::PropText;
    use crate::{Change, IndexBuilder, NO_PARENT, Perm, Stamps};

    fn upsert(path: &str) -> Change {
        Change::Upsert {
            path: path.as_bytes().to_vec(),
            size: 1,
            mtime: 0,
            flags: 0,
            perm: Perm::OPEN,
            stamps: Stamps::default(),
        }
    }

    fn titled(title: &str) -> Props {
        Props { title: Some(title.into()), ..Props::default() }
    }

    fn title(store: &PropStore, id: u32) -> Option<&str> {
        store.get(id).and_then(|p| PropText::Title.get(p))
    }

    #[test]
    fn live_changes_are_followed_without_attaching_again() {
        let root = if cfg!(windows) { "C:/" } else { "/" };
        let at = |name: &str| format!("{}a/{name}", root);
        let mut b = IndexBuilder::new();
        let top = b.push(root.as_bytes(), NO_PARENT, 0, 0, crate::FLAG_DIR).unwrap();
        let a = b.push(b"a", top, 0, 0, crate::FLAG_DIR).unwrap();
        let x = b.push(b"x.mp3", a, 1, 0, 0).unwrap();
        let y = b.push(b"y.mp3", a, 1, 0, 0).unwrap();
        let index = b.build();
        let mut store = PropStore::new();
        store.insert(&index, x, titled("X"));
        store.insert(&index, y, titled("Y"));
        store.attach(&index);
        assert_eq!((title(&store, x), title(&store, y)), (Some("X"), Some("Y")));

        // x goes, z comes: the entries keep their numbers, and x's properties are let go.
        let (index, _) =
            index.apply(&[Change::Remove { path: at("x.mp3").into_bytes() }, upsert(&at("z.mp3"))]);
        store.follow(&index);
        assert_eq!((title(&store, x), title(&store, y)), (None, Some("Y")));
        let all = |store: &PropStore| {
            let mut ids =
                store.matching(&|id, p| store.get(id).is_some_and(|q| q.to_props() == p.to_props()));
            ids.sort_unstable();
            ids
        };
        assert_eq!(all(&store), [y]);

        // x is made again, as a new entry with properties of its own; attaching keeps only the newer record of the path.
        let (index, _) = index.apply(&[upsert(&at("x.mp3"))]);
        store.follow(&index);
        let again = index.find_paths(&[at("x.mp3").as_bytes()])[0].expect("x again");
        assert_ne!(again, x);
        assert_eq!(title(&store, again), None);
        store.insert(&index, again, titled("X2"));
        store.attach(&index);
        assert_eq!((store.len(), title(&store, again), title(&store, y)), (2, Some("X2"), Some("Y")));
        assert_eq!(all(&store), [y, again]);
        store.forget(y);
        assert_eq!(all(&store), [again]);
    }

    /// The tags of what is in a folder that was renamed or moved come along, and only those.
    #[test]
    fn records_follow_the_folder_their_file_is_in() {
        let root = if cfg!(windows) { "C:" } else { "" };
        let at = |name: &str| format!("{root}/{name}").into_bytes();
        let file = |name: &str, size: u64| {
            let Change::Upsert { mtime, flags, perm, stamps, .. } = upsert("") else { unreachable!() };
            Change::Upsert { path: at(name), size, mtime, flags, perm, stamps }
        };
        let folder = |name: &str| {
            let Change::Upsert { mtime, perm, stamps, .. } = upsert("") else { unreachable!() };
            Change::Upsert { path: at(name), size: 0, mtime, flags: crate::FLAG_DIR, perm, stamps }
        };
        let gone = |name: &str| Change::Remove { path: at(name) };
        let mut b = IndexBuilder::new();
        b.push(format!("{root}/").as_bytes(), NO_PARENT, 0, 0, crate::FLAG_DIR).unwrap();
        let (index, _) = b.build().apply(&[
            folder("a"),
            folder("a/in"),
            file("a/in/one.mp3", 1),
            file("a/two.mp3", 2),
            file("ab.mp3", 3),
            file("old.mp3", 4),
        ]);
        let id = |index: &Index, name: &str| index.find_paths(&[&at(name)])[0];
        let mut store = PropStore::new();
        for name in ["a/in/one.mp3", "a/two.mp3", "ab.mp3", "old.mp3"] {
            let id = id(&index, name).unwrap();
            store.insert(
                &index,
                id,
                Props { size: index.size(id), mtime: index.content_date(id), ..titled(name) },
            );
        }
        // a is b, then c/b; two.mp3 is another file by then, and old.mp3 was renamed itself.
        let moves = [(at("a"), at("b")), (at("old.mp3"), at("new.mp3")), (at("b"), at("c/b"))];
        let (index, _) = index.apply(&[
            gone("a"),
            gone("old.mp3"),
            folder("c"),
            folder("c/b"),
            folder("c/b/in"),
            file("c/b/in/one.mp3", 1),
            file("c/b/two.mp3", 9),
            file("new.mp3", 4),
        ]);
        store.follow(&index);
        assert_eq!(store.clone().follow_moves(&index, &moves, |_, _| false), 0, "refused");
        assert_eq!(store.follow_moves(&index, &moves, |old, _| old == at("a/in/one.mp3")), 1);
        let has = |store: &PropStore, name: &str| title(store, id(&index, name).unwrap()).map(str::to_owned);
        assert_eq!(has(&store, "c/b/in/one.mp3").as_deref(), Some("a/in/one.mp3"));
        assert_eq!(
            has(&store, "ab.mp3").as_deref(),
            Some("ab.mp3"),
            "not in a, whatever its name begins with"
        );
        assert!(has(&store, "c/b/two.mp3").is_none() && has(&store, "new.mp3").is_none());
        // By its new path from now on.
        store.attach(&index);
        assert_eq!(has(&store, "c/b/in/one.mp3").as_deref(), Some("a/in/one.mp3"));
        // Two folders that change places.
        let swapped = [(at("x"), at("tmp")), (at("y"), at("x")), (at("tmp"), at("y"))];
        let mut b = IndexBuilder::new();
        b.push(format!("{root}/").as_bytes(), NO_PARENT, 0, 0, crate::FLAG_DIR).unwrap();
        let (index, _) = b.build().apply(&[folder("x"), folder("y"), file("x/1.mp3", 1), file("y/2.mp3", 2)]);
        let mut store = PropStore::new();
        for (name, size) in [("x/1.mp3", 1), ("y/2.mp3", 2)] {
            store.insert(&index, index.find_paths(&[&at(name)])[0].unwrap(), Props { size, ..titled(name) });
        }
        let (index, _) = index.apply(&[gone("x"), gone("y")]);
        let (index, _) = index.apply(&[folder("x"), folder("y"), file("x/2.mp3", 2), file("y/1.mp3", 1)]);
        store.follow(&index);
        assert_eq!(store.follow_moves(&index, &swapped, |_, _| true), 2);
        assert_eq!(title(&store, index.find_paths(&[&at("y/1.mp3")])[0].unwrap()), Some("x/1.mp3"));
    }

    /// #336: tags changed by a program that sets the date modified back, in a file that stays as long as it was.
    #[test]
    fn a_file_replaced_by_one_of_the_same_size_and_date_is_read_again() {
        let path = if cfg!(windows) { "C:/x.mp3" } else { "/x.mp3" };
        let changed = |changed: i64| {
            let Change::Upsert { path, size, flags, perm, .. } = upsert(path) else { unreachable!() };
            let stamps = Stamps { changed, ..Stamps::default() };
            Change::Upsert { path, size, mtime: 7, flags, perm, stamps }
        };
        let mut b = IndexBuilder::new();
        b.push(&path.as_bytes()[..path.len() - 5], NO_PARENT, 0, 0, crate::FLAG_DIR).unwrap();
        let (index, _) = b.build().apply(&[changed(0)]);
        let id = index.find_paths(&[path.as_bytes()])[0].unwrap();
        assert_eq!(index.content_date(id), 7, "a file system without a date changed");
        let mut store = PropStore::new();
        let read = |store: &mut PropStore, index: &crate::Index| {
            store.insert(index, id, Props { size: 1, mtime: index.content_date(id), ..titled("X") });
        };
        let (index, _) = index.apply(&[changed(7)]);
        read(&mut store, &index);
        assert!(!store.is_stale(&index, id));
        let (index, _) = index.apply(&[changed(900)]);
        assert_eq!((index.size(id), index.mtime(id)), (1, 7));
        assert!(store.is_stale(&index, id));
        read(&mut store, &index);
        assert!(!store.is_stale(&index, id));
    }

    /// #182: the files of one account do not take the memory of the others' properties.
    #[test]
    fn what_is_kept_for_the_files_of_one_owner_is_limited() {
        let mut b = IndexBuilder::new();
        let root = if cfg!(windows) { &b"C:/"[..] } else { b"/" };
        let top = b.push(root, NO_PARENT, 0, 0, crate::FLAG_DIR).unwrap();
        let mut add = |name: String, uid: u32| {
            b.push_with(name.as_bytes(), top, 1, 0, 0, Perm { uid, gid: uid, mode: 0o644 }).unwrap()
        };
        let greedy: Vec<u32> = (0..1000).map(|n| add(format!("g{n}.mp3"), 1000)).collect();
        let modest: Vec<u32> = (0..10).map(|n| add(format!("m{n}.mp3"), 1001)).collect();
        let system: Vec<u32> = (0..1000).map(|n| add(format!("s{n}.mp3"), 0)).collect();
        let index = b.build();
        let long = || titled(&"x".repeat(400));
        let mut store = PropStore { limit: 100_000, ..PropStore::default() };
        for &id in greedy.iter().chain(&modest).chain(&system) {
            store.insert(&index, id, long());
        }
        let kept =
            |store: &PropStore, ids: &[u32]| ids.iter().filter(|&&id| title(store, id).is_some()).count();
        let of_greedy = kept(&store, &greedy);
        assert!((150..250).contains(&of_greedy), "{of_greedy}");
        assert_eq!((kept(&store, &modest), kept(&store, &system)), (10, 1000));
        assert_eq!(store.full().collect::<Vec<_>>(), [1000]);
        // One left out is not asked for again and again, and one that is kept can change.
        let last = greedy[999];
        assert!(store.get(last).is_none() && !store.is_stale(&index, last) && !store.takes(&index, last));
        assert!(store.takes(&index, greedy[0]) && store.takes(&index, modest[0]));
        store.insert(&index, greedy[0], titled(&"y".repeat(100_000)));
        assert!(store.get(greedy[0]).is_some_and(|p| p.is_empty()));
        store.insert(&index, greedy[0], titled("short"));
        assert_eq!(title(&store, greedy[0]), Some("short"));
        // The records of files that are gone make room at once when there are many, and at the next look at the others.
        for &id in &greedy[..100] {
            store.forget(id);
        }
        for &id in &greedy[990..] {
            store.insert(&index, id, long());
        }
        assert_eq!(kept(&store, &greedy[990..]), 10);
        assert_eq!(kept(&store, &greedy), of_greedy - 100 + 10);
        store.attach(&index);
        assert_eq!((kept(&store, &greedy), store.full().count()), (of_greedy - 100 + 10, 0));
        assert!(store.is_stale(&index, greedy[980]));
    }

    #[test]
    fn the_marks_are_saved_and_another_version_is_read_again() {
        let mut b = IndexBuilder::new();
        let top =
            b.push(if cfg!(windows) { b"C:/" } else { b"/" }, NO_PARENT, 0, 0, crate::FLAG_DIR).unwrap();
        let x = b.push(b"x.txt", top, 1, 0, 0).unwrap();
        let index = b.build();
        let mut store = PropStore::new();
        store.insert_marked(&index, x, titled("X"), 77);
        let file = std::env::temp_dir().join(format!("everywhere-marks-{}", std::process::id()));
        store.save(&file).unwrap();
        let mut back = PropStore::load(&file).unwrap();
        back.attach(&index);
        assert_eq!((back.marks(x), title(&back, x)), (77, Some("X")));

        crate::savefile::save(&file, |out| {
            out.write_all(&MAGIC)?;
            out.write_all(&(VERSION - 1).to_le_bytes())?;
            out.write_all(&0u32.to_le_bytes())
        })
        .unwrap();
        assert!(PropStore::load(&file).unwrap_err().to_string().contains("read again"));
        std::fs::remove_file(&file).unwrap();
    }

    /// One record's bytes, pinned: the window's copy of the layout (`ev::decodeProps` in gui/src/protocol.cpp) decodes
    /// the same hex in its window test, so a change here that the window does not follow fails one side.
    pub(crate) const WIRE_SAMPLE: &str = "a00f000000000000070000000000000004000000536f6e67ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff000000000000000000000000000000000000000000000000d007000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000ffffffffffffffffffffffffffffffffffffffffffffffff0000000000000000ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff0400000043616c6dffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff000000000000000000000000780000000000000000000000000000000000000000000000000000000000000000000000ffffffff03000000312e32ffffffffffffffff060000005369676e6572090000000000000000000000000000000b000000000000000000000000000000ffffffff03000000416e6e0d000000000000000000000000000000024b";

    pub(crate) fn wire_sample() -> Props {
        Props {
            size: 4000,
            mtime: 7,
            title: Some("Song".into()),
            mood: Some("Calm".into()),
            beats_per_minute: 120,
            length_ms: 2000,
            product_version: Some("1.2".into()),
            signature_name: Some("Signer".into()),
            signature_time: 9,
            date_printed: 11,
            to: Some("Ann".into()),
            date_sent: 13,
            subtitle_tracks: 2,
            rating: 75,
            ..Props::default()
        }
    }

    #[test]
    fn the_wire_layout_is_the_one_the_window_reads() {
        let mut bytes = Vec::new();
        wire_sample().encode(&mut bytes);
        let hex: String = bytes.iter().map(|b| format!("{b:02x}")).collect();
        assert_eq!(hex, WIRE_SAMPLE);
        assert_eq!(Props::decode(&bytes), Some(wire_sample()));
    }
}
