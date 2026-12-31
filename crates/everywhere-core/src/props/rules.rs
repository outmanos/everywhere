//! Which properties the Linux service keeps and from which files (Options > Properties), from its config file. The
//! Windows backend reads the same keys itself, with a few only Windows has.

use super::{Field, Props, field_named, keep};
use crate::Index;
use crate::exclude::Excludes;

/// The keys `PropRules::parse` reads.
pub const KEYS: [&str; 8] = [
    "properties-only-folders",
    "properties-exclude-folders",
    "properties-only-files",
    "properties-exclude-files",
    "properties-max-size",
    "indexed-properties",
    "property-folders",
    "property-no-files",
];

#[derive(Debug, Clone, Default)]
pub struct PropRules {
    /// `properties-only-folders`: patterns of folders, as `exclude-folder` takes them; empty is every folder.
    only: Excludes,
    /// `properties-exclude-folders`, `properties-only-files` and `properties-exclude-files`.
    excludes: Excludes,
    /// `properties-max-size`, in bytes; 0 is no limit.
    max_size: u64,
    /// `indexed-properties`: the properties kept; `None` (no line) keeps every one, for files and folders.
    indexed: Option<Vec<Field>>,
    /// `property-folders`: those kept for folders too; `property-no-files`: those not kept for files.
    folders: Vec<Field>,
    no_files: Vec<Field>,
    text: String,
}

/// The properties a list of names says (`;` or `,` between them), each once; `unknown` hears of a name that is not one.
pub fn fields_named(value: &str, mut unknown: impl FnMut(&str)) -> Vec<Field> {
    let mut out = Vec::new();
    for name in value.split([';', ',']).map(str::trim).filter(|n| !n.is_empty()) {
        match field_named(name) {
            Some(field) if !out.contains(&field) => out.push(field),
            Some(_) => {}
            None => unknown(name),
        }
    }
    out
}

impl PropRules {
    /// Reads its lines of the config file; the other lines are other readers'. A mistake names its line.
    pub fn parse(text: &str) -> Result<Self, String> {
        // The last line of a key counts.
        let mut given: [Option<(usize, &str)>; KEYS.len()] = Default::default();
        for (n, line) in text.lines().enumerate() {
            let line = crate::without_comment(line);
            let Some((key, value)) = line.split_once('=') else { continue };
            if let Some(slot) = KEYS.iter().position(|k| *k == key.trim()) {
                given[slot] = Some((n + 1, value.trim()));
            }
        }
        let mut out = Self::default();
        let mut rules = String::new();
        for (key, (n, value)) in KEYS.into_iter().zip(given).filter_map(|(key, given)| Some((key, given?))) {
            let pattern = |rule: &str| {
                let rule = if value.is_empty() { String::new() } else { format!("{rule} = {value}\n") };
                match Excludes::parse(&rule) {
                    Ok(_) => Ok(rule),
                    Err(why) => Err(format!("line {n}: {}", why.strip_prefix("line 1: ").unwrap_or(&why))),
                }
            };
            let names = || {
                let mut wrong = None;
                let fields = fields_named(value, |name| wrong = Some(name.to_owned()));
                wrong.map_or(Ok(fields), |name| Err(format!("line {n}: `{name}` is not a property")))
            };
            match key {
                // The root holds everything, which is no rule.
                "properties-only-folders" if value.split(';').any(|folder| folder.trim() == "/") => {}
                "properties-only-folders" => out.only = Excludes::parse(&pattern("exclude-folder")?)?,
                "properties-exclude-folders" => rules.push_str(&pattern("exclude-folder")?),
                "properties-only-files" => rules.push_str(&pattern("include-only-files")?),
                "properties-exclude-files" => rules.push_str(&pattern("exclude-files")?),
                "properties-max-size" => {
                    let mb = value.parse::<u64>();
                    let mb = mb.map_err(|_| format!("line {n}: `{value}` is not a size in MB"))?;
                    out.max_size = mb.saturating_mul(1 << 20);
                }
                "indexed-properties" => out.indexed = Some(names()?),
                "property-folders" => out.folders = names()?,
                _ => out.no_files = names()?,
            }
            out.text.push_str(&format!("{key} = {value}\n"));
        }
        out.excludes = Excludes::parse(&rules)?;
        Ok(out)
    }

    /// The lines the rules were read from: records read under other ones are not to be believed.
    pub fn text(&self) -> &str {
        &self.text
    }

    /// Whether properties are kept for entry `id` at all: what the folder, file and size rules say.
    pub fn wants(&self, index: &Index, id: u32) -> bool {
        if self.text.is_empty() {
            return true;
        }
        let folder = index.is_dir(id);
        if folder && self.indexed.is_some() && self.folders.is_empty() {
            return false;
        }
        if self.max_size > 0 && !folder && index.size(id) > self.max_size {
            return false;
        }
        if self.only.is_empty() && self.excludes.is_empty() {
            return true;
        }
        let path = index.path_bytes(id);
        (self.only.is_empty() || self.only.excludes_path(&path, folder, 0))
            && !self.excludes.excludes_path(&path, folder, 0)
    }

    /// Whether only some properties are kept, so that a shown row may lack some.
    pub fn keeps_some(&self) -> bool {
        self.indexed.is_some()
    }

    /// Whether property `field` is kept for an entry that is a folder or a file.
    pub fn keeps(&self, field: Field, folder: bool) -> bool {
        self.indexed.as_ref().is_none_or(|list| {
            list.contains(&field)
                && if folder { self.folders.contains(&field) } else { !self.no_files.contains(&field) }
        })
    }

    /// `props` with the properties that are not kept left out.
    pub fn trim(&self, props: Props, folder: bool) -> Props {
        if self.keeps_some() { keep(&props, |field| self.keeps(field, folder)) } else { props }
    }
}

#[cfg(all(test, unix))] // the Linux service's rules, which spell paths with `/`
mod tests {
    use super::*;
    use crate::props::{PropNum, PropText};
    use crate::{FLAG_DIR, IndexBuilder, NO_PARENT};

    #[test]
    fn the_rules_say_which_files_and_which_properties() {
        let mut b = IndexBuilder::new();
        let root = b.push(b"/", NO_PARENT, 0, 0, FLAG_DIR).unwrap();
        let music = b.push(b"music", root, 0, 0, FLAG_DIR).unwrap();
        let old = b.push(b"old", music, 0, 0, FLAG_DIR).unwrap();
        let song = b.push(b"song.mp3", music, 10, 0, 0).unwrap();
        let flac = b.push(b"song.flac", music, 10, 0, 0).unwrap();
        let long = b.push(b"long.mp3", music, 3 << 20, 0, 0).unwrap();
        let aged = b.push(b"aged.mp3", old, 10, 0, 0).unwrap();
        let other = b.push(b"other.mp3", root, 10, 0, 0).unwrap();
        let index = b.build();
        let wanted = |text: &str| -> Vec<u32> {
            let rules = PropRules::parse(text).unwrap();
            (0..index.len() as u32).filter(|&id| rules.wants(&index, id)).collect()
        };
        assert_eq!(wanted("read-mb = 1").len(), index.len());
        assert_eq!(
            wanted(
                "properties-only-folders = /music\nproperties-exclude-folders = /music/old\nproperties-only-files = *.mp3\nproperties-max-size = 2"
            ),
            [music, song]
        );
        assert_eq!(wanted("properties-only-folders = /music"), [music, old, song, flac, long, aged]);
        assert_eq!(wanted("properties-exclude-files = *.mp3"), [root, music, old, flac]);
        assert!(!wanted("properties-max-size = 2").contains(&long));
        assert_eq!(wanted("properties-only-folders = /").len(), index.len());
        assert_eq!(wanted("indexed-properties = title"), [song, flac, long, aged, other], "none for folders");

        let rules = PropRules::parse(
            "property-no-files = width\nindexed-properties = Album Artist; width,TITLE;title # three\nproperty-folders = title",
        )
        .unwrap();
        assert_eq!(
            rules.text(),
            "indexed-properties = Album Artist; width,TITLE;title\nproperty-folders = title\nproperty-no-files = width\n",
            "in one order, without the comment"
        );
        let title = Field::Text(PropText::Title);
        assert!(rules.keeps(title, true) && rules.keeps(title, false));
        assert!(
            !rules.keeps(Field::Num(PropNum::Width), false)
                && !rules.keeps(Field::Text(PropText::Genre), false)
        );
        let props = Props { title: Some("t".into()), width: 3, size: 7, ..Props::default() };
        let trimmed = rules.trim(props.clone(), false);
        assert_eq!((trimmed.title.as_deref(), trimmed.width, trimmed.size), (Some("t"), 0, 7));
        assert_eq!(PropRules::default().trim(props.clone(), false), props);
        assert_eq!(
            PropRules::parse("\nindexed-properties = title; tilte").unwrap_err(),
            "line 2: `tilte` is not a property"
        );
        for bad in ["properties-max-size = big", "properties-only-folders = relative"] {
            assert!(PropRules::parse(bad).unwrap_err().starts_with("line 1: "), "{bad}");
        }
    }
}
