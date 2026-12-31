//! File type names for `type:` on Linux, from the shared MIME database (`/usr/share/mime`): the type an extension
//! has in `globs2`, then the English description in that type's own file (`text/plain.xml` says "Plain text
//! document"). Both are read once and kept. The database is the system's, written by `update-mime-database`; it is
//! still read with bounds, as any file is.

use std::collections::HashMap;
use std::path::Path;
use std::sync::OnceLock;

const ROOT: &str = "/usr/share/mime";
/// The most a database file is read; `globs2` is about 100 KB and a type's file a few tens.
const MOST: u64 = 8 << 20;

struct Db {
    /// Lowercase extension (`tar.gz`, `txt`) -> the number of its MIME type in `kinds`.
    globs: HashMap<String, usize>,
    /// Each MIME type and its description, once looked up. A search asks for that of every file from many threads, so
    /// there is no lock that all of them wait at.
    kinds: Vec<(String, OnceLock<Option<String>>)>,
    folder: OnceLock<Option<String>>,
    root: String,
}

fn read(path: &Path) -> Option<String> {
    use std::io::Read;
    let mut text = String::new();
    std::fs::File::open(path).ok()?.take(MOST).read_to_string(&mut text).ok()?;
    Some(text)
}

impl Db {
    fn load(root: &str) -> Db {
        let mut globs = HashMap::new();
        let mut kinds: Vec<(String, OnceLock<Option<String>>)> = Vec::new();
        let mut numbers: HashMap<String, usize> = HashMap::new();
        // `weight:type:pattern[:flags]`, heaviest first: the first type an extension gets is kept.
        for line in read(&Path::new(root).join("globs2")).unwrap_or_default().lines() {
            let mut parts = line.splitn(4, ':');
            let (Some(_), Some(kind), Some(pattern)) = (parts.next(), parts.next(), parts.next()) else {
                continue;
            };
            let Some(ext) = pattern.strip_prefix("*.") else { continue };
            if ext.is_empty() || ext.contains(['*', '?', '[', '/']) {
                continue;
            }
            globs.entry(ext.to_lowercase()).or_insert_with(|| {
                *numbers.entry(kind.to_owned()).or_insert_with(|| {
                    kinds.push((kind.to_owned(), OnceLock::new()));
                    kinds.len() - 1
                })
            });
        }
        Db { globs, kinds, folder: OnceLock::new(), root: root.to_owned() }
    }

    /// The type of a file name by its longest known extension (`a.tar.gz` is `tar.gz` before `gz`).
    fn type_of(&self, name: &str) -> Option<usize> {
        let lower = name.to_lowercase();
        let mut at = 0;
        while let Some(dot) = lower[at..].find('.') {
            at += dot + 1;
            if let Some(&kind) = self.globs.get(&lower[at..]) {
                return Some(kind);
            }
        }
        None
    }

    /// The English description of a MIME type: the first `<comment>` without a language.
    fn comment(&self, kind: &str) -> Option<String> {
        // A type is `group/name`; anything else is not looked up as a path.
        let (group, name) = kind.split_once('/')?;
        let plain = |s: &str| {
            !s.is_empty()
                && !s.starts_with('.')
                && s.chars().all(|c| c.is_ascii_alphanumeric() || "+-._".contains(c))
        };
        if !plain(group) || !plain(name) {
            return None;
        }
        let text = read(&Path::new(&self.root).join(group).join(format!("{name}.xml")))?;
        let start = text.find("<comment>")? + "<comment>".len();
        let end = start + text[start..].find("</comment>")?;
        let comment = text[start..end]
            .replace("&lt;", "<")
            .replace("&gt;", ">")
            .replace("&quot;", "\"")
            .replace("&apos;", "'")
            .replace("&amp;", "&");
        let comment = comment.trim();
        (!comment.is_empty()).then(|| comment.to_owned())
    }

    fn type_name(&self, name: &[u8], folder: bool) -> String {
        let name = String::from_utf8_lossy(name);
        if folder {
            let known = self.folder.get_or_init(|| self.comment("inode/directory"));
            return known.clone().unwrap_or_else(|| "Folder".to_owned());
        }
        if let Some((kind, known)) = self.type_of(&name).map(|kind| &self.kinds[kind])
            && let Some(comment) = known.get_or_init(|| self.comment(kind))
        {
            return comment.clone();
        }
        // No type known: as Windows says it, the extension and "File", or "File" alone.
        match name.rsplit_once('.').filter(|(stem, ext)| !stem.is_empty() && !ext.is_empty()) {
            Some((_, ext)) => format!("{} File", ext.to_uppercase()),
            None => "File".to_owned(),
        }
    }
}

/// The type a file manager shows for this entry name: "Plain text document", "Folder", or "XYZ File".
pub fn type_name(name: &[u8], folder: bool) -> String {
    static DB: OnceLock<Db> = OnceLock::new();
    DB.get_or_init(|| Db::load(ROOT)).type_name(name, folder)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn types_come_from_the_extension_and_the_type_file() {
        let root = std::env::temp_dir().join(format!("everywhere-mime-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        std::fs::create_dir_all(root.join("text")).unwrap();
        std::fs::create_dir_all(root.join("application")).unwrap();
        std::fs::create_dir_all(root.join("inode")).unwrap();
        std::fs::write(
            root.join("globs2"),
            "# comment\n80:text/plain:*.txt\n50:text/x-other:*.txt\n50:application/x-compressed-tar:*.tar.gz\n\
             50:application/gzip:*.gz\n50:application/x-odd:*.[ab]\n50:../../etc:*.evil\n",
        )
        .unwrap();
        std::fs::write(
            root.join("text/plain.xml"),
            "<mime-type type=\"text/plain\">\n  <comment>Plain text document</comment>\n  \
             <comment xml:lang=\"fr\">document texte</comment>\n</mime-type>",
        )
        .unwrap();
        std::fs::write(
            root.join("application/x-compressed-tar.xml"),
            "<comment>Tar archive (gzip&amp;ed)</comment>",
        )
        .unwrap();
        std::fs::write(root.join("application/gzip.xml"), "<comment>Gzip archive</comment>").unwrap();
        std::fs::write(root.join("inode/directory.xml"), "<comment>Folder</comment>").unwrap();
        let db = Db::load(root.to_str().unwrap());
        assert_eq!(
            db.type_name(b"notes.TXT", false),
            "Plain text document",
            "the heavier type wins, any case"
        );
        assert_eq!(db.type_name(b"a.tar.gz", false), "Tar archive (gzip&ed)", "the longest extension first");
        assert_eq!(db.type_name(b"b.gz", false), "Gzip archive");
        assert_eq!(db.type_name(b"photos", true), "Folder");
        assert_eq!(db.type_name(b"data.xyz", false), "XYZ File", "unknown");
        assert_eq!(db.type_name(b"README", false), "File");
        assert_eq!(db.type_name(b".bashrc", false), "File", "a dot file has no extension");
        assert_eq!(db.type_name(b"x.evil", false), "EVIL File", "a type that is not group/name is not read");
        assert_eq!(db.type_name(b"x.a", false), "A File", "a pattern with wildcards is not an extension");
        std::fs::remove_dir_all(root).unwrap();
    }
}
