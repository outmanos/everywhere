//! Content types (MIME types) worked out from a file name's extension.
//!
//! Types come from the extension alone, as Everything does; `content-type:` matches the text of this
//! value. Extensions are passed already folded to lower case.

/// The content type for an extension (without the dot), or `None` when there is no common one.
pub(crate) fn content_type(ext: &[u8]) -> Option<&'static str> {
    Some(match ext {
        b"jpg" | b"jpeg" | b"jpe" => "image/jpeg",
        b"png" => "image/png",
        b"gif" => "image/gif",
        b"bmp" => "image/bmp",
        b"webp" => "image/webp",
        b"tif" | b"tiff" => "image/tiff",
        b"svg" => "image/svg+xml",
        b"ico" => "image/x-icon",
        b"heic" => "image/heic",
        b"avif" => "image/avif",
        b"mp3" => "audio/mp3",
        b"flac" => "audio/flac",
        b"ogg" | b"oga" => "audio/ogg",
        b"opus" => "audio/opus",
        b"wav" => "audio/wav",
        b"m4a" => "audio/mp4",
        b"aac" => "audio/aac",
        b"wma" => "audio/x-ms-wma",
        b"mp4" | b"m4v" => "video/mp4",
        b"mkv" => "video/x-matroska",
        b"webm" => "video/webm",
        b"avi" => "video/x-msvideo",
        b"mov" => "video/quicktime",
        b"wmv" => "video/x-ms-wmv",
        b"mpg" | b"mpeg" => "video/mpeg",
        b"pdf" => "application/pdf",
        b"doc" => "application/msword",
        b"docx" | b"docm" | b"dotx" => {
            "application/vnd.openxmlformats-officedocument.wordprocessingml.document"
        }
        b"xls" => "application/vnd.ms-excel",
        b"xlsx" | b"xlsm" | b"xltx" => "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet",
        b"ppt" => "application/vnd.ms-powerpoint",
        b"pptx" | b"pptm" | b"potx" => {
            "application/vnd.openxmlformats-officedocument.presentationml.presentation"
        }
        b"odt" | b"ott" => "application/vnd.oasis.opendocument.text",
        b"ods" | b"ots" => "application/vnd.oasis.opendocument.spreadsheet",
        b"odp" | b"otp" => "application/vnd.oasis.opendocument.presentation",
        b"rtf" => "application/rtf",
        b"epub" => "application/epub+zip",
        b"zip" => "application/zip",
        b"7z" => "application/x-7z-compressed",
        b"rar" => "application/vnd.rar",
        b"gz" | b"tgz" => "application/gzip",
        b"bz2" => "application/x-bzip2",
        b"xz" => "application/x-xz",
        b"tar" => "application/x-tar",
        b"iso" => "application/x-iso9660-image",
        b"exe" => "application/x-msdownload",
        b"dll" => "application/x-msdownload",
        b"msi" => "application/x-msi",
        b"torrent" => "application/x-bittorrent",
        b"txt" | b"text" | b"log" => "text/plain",
        b"md" | b"markdown" => "text/markdown",
        b"csv" => "text/csv",
        b"html" | b"htm" => "text/html",
        b"css" => "text/css",
        b"js" | b"mjs" => "text/javascript",
        b"json" => "application/json",
        b"xml" => "application/xml",
        b"yaml" | b"yml" => "application/yaml",
        b"toml" => "application/toml",
        _ => return None,
    })
}

/// Windows' perceived type for an extension, as its registry has it by default (`perceived-type:`): the kind of
/// content a program would treat the file as. Folders are "Folder"; empty when there is no common one.
pub(crate) fn perceived_type(ext: &[u8], folder: bool) -> &'static str {
    if folder {
        return "Folder";
    }
    match ext {
        b"dll" | b"sys" | b"drv" | b"cpl" | b"ocx" => "System",
        b"exe" | b"msi" | b"com" | b"bat" | b"cmd" | b"scr" => "Application",
        b"zip" | b"7z" | b"rar" | b"gz" | b"tgz" | b"bz2" | b"xz" | b"tar" | b"cab" => "Compressed",
        b"pdf" | b"doc" | b"docx" | b"docm" | b"dotx" | b"xls" | b"xlsx" | b"xlsm" | b"xltx" | b"ppt"
        | b"pptx" | b"pptm" | b"potx" | b"odt" | b"ott" | b"ods" | b"ots" | b"odp" | b"otp" | b"rtf"
        | b"epub" | b"xps" => "Document",
        _ => match content_type(ext).map(|t| t.split('/').next().unwrap_or("")) {
            Some("image") => "Image",
            Some("audio") => "Audio",
            Some("video") => "Video",
            Some("text") => "Text",
            _ if matches!(
                ext,
                b"json" | b"xml" | b"yaml" | b"yml" | b"toml" | b"ini" | b"c" | b"h" | b"cpp" | b"rs" | b"py"
            ) =>
            {
                "Text"
            }
            _ => "",
        },
    }
}

/// The Windows kind of an extension (`kind:`): Picture, Music, Video, Document, Program, Link or Folder; empty when
/// there is no common one.
pub(crate) fn kind(ext: &[u8], folder: bool) -> &'static str {
    if folder {
        return "Folder";
    }
    match ext {
        b"lnk" | b"url" => "Link",
        b"exe" | b"msi" | b"com" | b"bat" | b"cmd" | b"scr" => "Program",
        b"m3u" | b"m3u8" | b"pls" | b"wpl" => "Playlist",
        _ => match perceived_type(ext, false) {
            "Image" => "Picture",
            "Audio" => "Music",
            "Video" => "Video",
            "Document" | "Text" => "Document",
            _ => "",
        },
    }
}
