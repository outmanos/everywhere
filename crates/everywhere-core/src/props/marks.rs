//! Tags, a rating and a comment given to a file or folder by the desktop. KDE (Dolphin, Gwenview, Baloo) keeps them in
//! extended attributes, the tags and the comment under the names freedesktop.org proposes for every desktop.
//!
//! Who wins: the desktop's tags are added to those written inside the file; its comment takes the place of the file's own,
//! which the person who gave it saw; a `.metadata.efu` is laid over both.

use super::{Props, clean};

/// The attributes, in the order `Marks::read` asks for them.
pub const ATTRIBUTES: [&str; 3] = ["user.xdg.tags", "user.baloo.rating", "user.xdg.comment"];

/// Tags of one file that are kept, and the length of all together.
const MAX_TAGS: usize = 256;
const MAX_TAGS_LEN: usize = 4096;

#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub struct Marks {
    tags: Vec<String>,
    /// As Windows keeps it, 1 to 99; 0 for none.
    rating: u8,
    comment: Option<Box<str>>,
    stamp: u32,
}

impl Marks {
    /// Reads them through `value`, which gives the bytes of an attribute. The bytes are anything an account wrote.
    pub fn read(mut value: impl FnMut(&str) -> Option<Vec<u8>>) -> Marks {
        let mut marks = Marks::default();
        let mut sum = 0;
        for (n, name) in ATTRIBUTES.iter().enumerate() {
            let Some(bytes) = value(name) else { continue };
            sum = crc32c::crc32c_append(crc32c::crc32c_append(sum, &[n as u8 + 1]), &bytes);
            // Never 0, which stands for a file without any.
            marks.stamp = sum.max(1);
            let Ok(text) = std::str::from_utf8(&bytes) else { continue };
            match n {
                0 => {
                    let mut room = MAX_TAGS_LEN;
                    for tag in text.split(',').filter_map(clean).take(MAX_TAGS) {
                        room = match room.checked_sub(tag.len() + 2) {
                            Some(room) => room,
                            None => break,
                        };
                        marks.tags.push(tag.into());
                    }
                }
                1 => marks.rating = text.trim().parse().map_or(0, windows_rating),
                _ => marks.comment = clean(text),
            }
        }
        marks
    }

    /// Whether `names`, a list of attribute names each ended by a NUL, has one of them.
    pub fn among(names: &[u8]) -> bool {
        names.split(|&b| b == 0).any(|name| ATTRIBUTES.iter().any(|a| a.as_bytes() == name))
    }

    /// A number that changes with the attributes; 0 when there are none.
    pub fn stamp(&self) -> u32 {
        self.stamp
    }

    /// Lays them over what was read from the file itself.
    pub fn lay_over(&self, props: &mut Props) {
        if !self.tags.is_empty() {
            let mut all = props.keywords.take().map(String::from).unwrap_or_default();
            let inside: Vec<String> = all.split([',', ';']).map(|t| t.trim().to_lowercase()).collect();
            for tag in self.tags.iter().filter(|tag| !inside.contains(&tag.to_lowercase())) {
                if !all.is_empty() {
                    all.push_str("; ");
                }
                all.push_str(tag);
            }
            props.keywords = Some(all.into());
        }
        if self.rating != 0 {
            props.rating = self.rating;
        }
        if self.comment.is_some() {
            props.comment.clone_from(&self.comment);
        }
    }
}

/// Baloo counts half stars, 1 to 10; Windows has 1, 25, 50, 75 and 99 for the stars and takes what is between for the
/// nearest. A half star is given the lowest value of the next one.
fn windows_rating(half_stars: u8) -> u8 {
    [0, 1, 1, 13, 25, 38, 50, 63, 75, 88, 99].get(usize::from(half_stars)).copied().unwrap_or(0)
}

#[cfg(test)]
mod tests {
    use super::super::stars;
    use super::*;

    fn read(tags: Option<&[u8]>, rating: Option<&[u8]>, comment: Option<&[u8]>) -> Marks {
        let mut values = [tags, rating, comment].into_iter();
        Marks::read(|_| values.next().flatten().map(<[u8]>::to_vec))
    }

    #[test]
    fn what_the_desktop_gives_is_laid_over_what_the_file_says() {
        let marks = read(Some("travel, Rome ,,plan".as_bytes()), Some(b"8"), Some(b" from the train "));
        let mut props = Props {
            keywords: Some("q3, Plan".into()),
            comment: Some("inside".into()),
            title: Some("T".into()),
            ..Props::default()
        };
        marks.lay_over(&mut props);
        assert_eq!(
            props.keywords.as_deref(),
            Some("q3, Plan; travel; Rome"),
            "a tag it has is not added again"
        );
        assert_eq!((props.comment.as_deref(), props.rating), (Some("from the train"), 75));
        assert_eq!(props.title.as_deref(), Some("T"));

        let mut bare = Props::default();
        marks.lay_over(&mut bare);
        assert_eq!(bare.keywords.as_deref(), Some("travel; Rome; plan"));
        let before = props.clone();
        Marks::default().lay_over(&mut props);
        assert_eq!(props, before);
    }

    #[test]
    fn half_stars_become_the_stars_windows_shows() {
        let shown: Vec<u8> = (0..=10u8).map(|n| stars(u64::from(windows_rating(n))).unwrap_or(0)).collect();
        assert_eq!(shown, [0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5]);
        for wrong in [&b"11"[..], b"-1", b"", b"x", b"99999999999", b"\xff"] {
            assert_eq!(read(None, Some(wrong), None).rating, 0);
        }
    }

    #[test]
    fn the_stamp_tells_a_change_and_the_bytes_are_bounded() {
        let one = read(Some(b"a"), None, None);
        assert_eq!(read(None, None, None).stamp(), 0);
        assert_ne!(one.stamp(), 0);
        assert_eq!(one.stamp(), read(Some(b"a"), None, None).stamp());
        assert_ne!(one.stamp(), read(None, None, Some(b"a")).stamp());
        assert_ne!(read(Some(b""), None, None).stamp(), 0, "an empty one is there");
        let bad = read(Some(b"a,\xff\xfe"), None, Some(b"\xff"));
        assert_eq!((bad.tags.len(), &bad.comment), (0, &None), "not text");
        let many = "abcdefgh,".repeat(7000);
        let mut props = Props::default();
        read(Some(many.as_bytes()), None, Some(many.as_bytes())).lay_over(&mut props);
        assert!(props.keywords.is_some_and(|k| k.len() <= MAX_TAGS_LEN));
        assert!(props.comment.is_some_and(|c| c.len() <= 512));
        assert!(Marks::among(b"security.x\0user.xdg.tags\0") && !Marks::among(b"user.xdg.tagsy\0"));
    }
}
