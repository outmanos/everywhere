#!/bin/sh
# Builds seed inputs for the props fuzz target: one small real file per parser, each prefixed with
# the byte that selects its parser (see fuzz_targets/props.rs). Not committed: run it, then
# `cargo +nightly fuzz run props corpus/props -- -max_total_time=60`.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
out="$here/corpus/props"
tmp="$here/corpus/tmp"
rm -rf "$out" "$tmp" "$here/corpus/repeats"
mkdir -p "$out" "$tmp"

# The order must match EXTENSIONS in fuzz_targets/props.rs.
extensions="mp3 flac ogg wav mp4 jpg png gif bmp webp mkv avi docx odt odp pdf tif tga exe eml ico epub"

if command -v ffmpeg >/dev/null 2>&1; then
    ffmpeg -loglevel error -y -f lavfi -i "sine=frequency=440:duration=0.2" -ac 1 -ar 8000 "$tmp/tone.mp3"
    ffmpeg -loglevel error -y -f lavfi -i "sine=frequency=440:duration=0.2" -ac 1 -ar 8000 "$tmp/tone.flac"
    ffmpeg -loglevel error -y -f lavfi -i "sine=frequency=440:duration=0.2" -ac 1 -ar 8000 "$tmp/tone.ogg"
    ffmpeg -loglevel error -y -f lavfi -i "sine=frequency=440:duration=0.2" -ac 1 -ar 8000 "$tmp/tone.wav"
    for kind in mp4 mkv avi; do
        ffmpeg -loglevel error -y -f lavfi -i "color=c=red:s=16x16:d=0.1" -f lavfi -i "sine=frequency=440:duration=0.2" -shortest "$tmp/clip.$kind"
    done
    ffmpeg -loglevel error -y -f lavfi -i "sine=frequency=440:duration=0.2" -ac 1 -ar 8000 -c:a flac -f ogg "$tmp/flac.ogg"
    ffmpeg -loglevel error -y -i "$tmp/clip.mp4" -c copy -movflags frag_keyframe+empty_moov "$tmp/fragments.mp4"
    ffmpeg -loglevel error -y -i "$tmp/clip.mp4" -c copy -metadata title=Seed -f mov "$tmp/quicktime.mp4"
    for kind in jpg png gif bmp webp tif tga ico; do
        ffmpeg -loglevel error -y -f lavfi -i "color=c=red:s=16x16:d=0.1" -frames:v 1 "$tmp/pixel.$kind"
    done
fi

# A minimal PDF with an info dictionary.
printf '%%PDF-1.4\n1 0 obj<</Type/Catalog/Pages 2 0 R>>endobj\n2 0 obj<</Type/Pages/Kids[3 0 R]/Count 1>>endobj\n3 0 obj<</Type/Page/Parent 2 0 R/MediaBox[0 0 200 200]>>endobj\n4 0 obj<</Title(Seed)/Author(Everywhere)/Creator(Seed)/Producer(Seed)>>endobj\ntrailer<</Root 1 0 R/Info 4 0 R>>\n%%%%EOF\n' > "$tmp/seed.pdf"

printf 'Received: from a by b; Wed, 2 Jul 2003 09:00:00 +0000\r\nFrom: =?UTF-8?B?U2VlZA==?= <seed@example.org>\r\nTo: Ann <ann@example.org>,\r\n Bo <bo@example.org>\r\nSubject: =?iso-8859-1?Q?S=E9ed?=\r\nDate: Tue, 1 Jul 2003 10:52:37 +0200\r\n\r\nText\r\n' > "$tmp/seed.eml"

# A minimal OOXML document and OpenDocument text and presentation.
python3 - "$tmp" <<'PY'
import os, struct, sys, zipfile
tmp = sys.argv[1]
def write(name, files):
    with zipfile.ZipFile(os.path.join(tmp, name), "w") as archive:
        for path, text in files.items():
            archive.writestr(path, text)
write("seed.docx", {
    "docProps/core.xml": '<?xml version="1.0"?><cp:coreProperties xmlns:cp="http://schemas.openxmlformats.org/package/2006/metadata/core-properties" xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:title>Seed</dc:title><dc:creator>Everywhere</dc:creator></cp:coreProperties>',
    "[Content_Types].xml": '<?xml version="1.0"?><Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"><Override PartName="/word/document.xml" ContentType="application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml"/></Types>',
})
write("seed.odt", {
    "mimetype": "application/vnd.oasis.opendocument.text",
    "meta.xml": '<?xml version="1.0"?><office:document-meta xmlns:office="urn:oasis:names:tc:opendocument:xmlns:office:1.0" xmlns:dc="http://purl.org/dc/elements/1.1/"><office:meta><dc:title>Seed</dc:title><meta:document-statistic xmlns:meta="urn:oasis:names:tc:opendocument:xmlns:meta:1.0" meta:page-count="1"/></office:meta></office:document-meta>',
})
write("seed.odp", {
    "mimetype": "application/vnd.oasis.opendocument.presentation",
    "meta.xml": '<?xml version="1.0"?><office:document-meta xmlns:office="urn:oasis:names:tc:opendocument:xmlns:office:1.0" xmlns:dc="http://purl.org/dc/elements/1.1/"><office:meta><dc:title>Seed</dc:title><meta:document-statistic xmlns:meta="urn:oasis:names:tc:opendocument:xmlns:meta:1.0" meta:page-count="2"/></office:meta></office:document-meta>',
})
write("seed.epub", {
    "mimetype": "application/epub+zip",
    "META-INF/container.xml": '<?xml version="1.0"?><container xmlns="urn:oasis:names:tc:opendocument:xmlns:container"><rootfiles><rootfile full-path="a.opf"/></rootfiles></container>',
    "a.opf": '<?xml version="1.0"?><package xmlns="http://www.idpf.org/2007/opf"><metadata xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:title>Seed</dc:title><dc:creator>A</dc:creator><dc:creator>B</dc:creator><dc:publisher>C</dc:publisher></metadata></package>',
})
# A picture with a description, a comment and the texts Windows writes: a TIFF directory, alone and as a photo's EXIF block.
def texts(size):
    wide = lambda text: text.encode("utf-16le")
    entries = [(0x100, 4, 4), (0x101, 4, 3), (0x102, 3, 8), (0x115, 3, 1)] if size else []
    entries += [(0x10E, 2, b"Seeded\0"), (0x9286, 7, b"UNICODE\0" + wide("Seed")), (0x9C9B, 1, wide("Seed")), (0x9C9C, 1, wide("Seed")), (0x9C9E, 1, wide("a;b;c")), (0x9C9F, 1, wide("Seed"))]
    at, head, data = 14 + 12 * len(entries), struct.pack("<2sHIH", b"II", 42, 8, len(entries)), b""
    for tag, kind, value in entries:
        if isinstance(value, int):
            head += struct.pack("<HHII", tag, kind, 1, value)
        else:
            head += struct.pack("<HHII", tag, kind, len(value), at + len(data))
            data += value
    return head + bytes(4) + data
exif = b"Exif\0\0" + texts(False)
open(os.path.join(tmp, "texts.tif"), "wb").write(texts(True))
open(os.path.join(tmp, "texts.jpg"), "wb").write(b"\xff\xd8\xff\xe1" + struct.pack(">H", len(exif) + 2) + exif + b"\xff\xc0\0\x11\x08\0\3\0\4\3" + bytes(9))
PY

# Each seed starts with its parser's index (see EXTENSIONS); the same order is used above.
index=0
for extension in $extensions; do
    case "$extension" in
        jpg | png | gif | bmp | webp | tif | tga | ico) source="$tmp/pixel.$extension" ;;
        mp4 | mkv | avi) source="$tmp/clip.$extension" ;;
        mp3 | flac | ogg | wav) source="$tmp/tone.$extension" ;;
        docx) source="$tmp/seed.docx" ;;
        odt) source="$tmp/seed.odt" ;;
        odp) source="$tmp/seed.odp" ;;
        pdf) source="$tmp/seed.pdf" ;;
        eml) source="$tmp/seed.eml" ;;
        epub) source="$tmp/seed.epub" ;;
        *) source="" ;; # exe: make-repeats.py has one
    esac
    if [ -f "$source" ]; then
        { printf "\\$(printf '%03o' "$index")"; cat "$source"; } > "$out/$index-$extension"
    fi
    index=$((index + 1))
done
# Other shapes of the same kinds.
more() { [ -f "$2" ] && { printf "\\$(printf '%03o' "$1")"; cat "$2"; } > "$out/$1-$(basename "$2")"; }
if command -v gs >/dev/null 2>&1; then
    gs -q -dNOPAUSE -dBATCH -sDEVICE=pdfwrite -dCompatibilityLevel=1.7 -sOutputFile="$tmp/packed.pdf" -c "[ /Title (Seed) /DOCINFO pdfmark showpage"
fi
more 2 "$tmp/flac.ogg" || true
more 4 "$tmp/fragments.mp4" || true
more 4 "$tmp/quicktime.mp4" || true
more 15 "$tmp/packed.pdf" || true
more 5 "$tmp/texts.jpg" || true
more 16 "$tmp/texts.tif" || true
rm -rf "$tmp"
echo "seeds in $out:"
ls "$out" | tr '\n' ' '
echo

# Metadata files and file lists: small real ones, and the file list's first byte picks its name (fuzz_targets/filelist.rs).
mkdir -p "$here/corpus/metadata" "$here/corpus/filelist"
printf 'Filename,Title,Artist,Comment,Width,Height\r\nsong.mp3,A song,Someone,"with, comma",,\r\nsub/pic.jpg,,,,640,480\r\n"quoted ""name"".txt",T,,,,\r\n' > "$here/corpus/metadata/sample.efu"
printf 'Filename,Title\n../up.txt,No\n/abs.txt,No\nC:\\win.txt,No\ndeep/a/b/c.txt,Yes\n' > "$here/corpus/metadata/names.efu"
printf '\0Filename,Size,Date Modified,Date Created,Attributes\n"C:\\a\\b.txt",12,133000000000000000,133000000000000000,32\n"C:\\a",,2020-01-02T03:04:05Z,,16\n' > "$here/corpus/filelist/sample-efu"
printf '\1/home/a/b.txt\n/home/a\n\\\\server\\share\\c.txt\n' > "$here/corpus/filelist/sample-txt"

# Searches: those the comparison with Everything asks, without the folder in front (fuzz_targets/query.rs).
mkdir -p "$here/corpus/query"
python3 - "$here" <<'PY'
import glob, os, sys
here = sys.argv[1]
for path in glob.glob(os.path.join(here, "../tools/parity/*-queries.txt")):
    for i, line in enumerate(open(path, encoding="utf-8")):
        with open(os.path.join(here, "corpus/query", f"{os.path.basename(path)[:4]}{i:03d}"), "wb") as f:
            f.write(b"\0" + line.strip().removeprefix("@").strip().encode())
PY

# The SDK library's parser: a real answer to a search, from the installed service when it is running (sdk_response.c).
mkdir -p "$here/corpus/sdk"
python3 - "$here/corpus/sdk" <<'PY' || true
import socket, struct, sys
out = sys.argv[1]
for name, query in (("answer-rs", b"ext:rs"), ("answer-dirs", b"folder: src")):
    try:
        s = socket.socket(socket.AF_UNIX)
        s.settimeout(5)
        s.connect("/run/everywhere/everywhere.sock")
        request = bytes([1, 8, 0, 0]) + struct.pack("<iII", 0, 0, 20) + query
        s.sendall(struct.pack("<I", len(request)) + request)
        head = s.recv(4, socket.MSG_WAITALL)
        body = s.recv(struct.unpack("<I", head)[0], socket.MSG_WAITALL)
        open(f"{out}/{name}", "wb").write(body)
    except OSError:
        pass
PY

# Requests to the service's servers (the first byte of http says whether a login is needed), and frames of its own protocol.
mkdir -p "$here/corpus/http" "$here/corpus/etp" "$here/corpus/protocol"
printf '0GET /?search=a&offset=0&count=32&sort=size&ascending=0&json=1&path_column=1&size_column=1&date_modified_column=1 HTTP/1.1\r\nHost: x\r\n\r\n' > "$here/corpus/http/json"
printf '0GET /?s=%%3Cevil%%3E&regex=1&case=1&wholeword=1&path=1&diacritics=1&c=5&o=1 HTTP/1.1\r\nHost: x\r\nAuthorization: Basic YW5uOnBhc3N3b3Jk\r\n\r\n' > "$here/corpus/http/page"
printf '0GET /C:/folder/a%%20b.txt HTTP/1.0\r\n\r\n' > "$here/corpus/http/file"
printf '1Basic YW5uOnBhc3N3b3Jk' > "$here/corpus/http/login"
printf 'FEAT\r\nSYST\r\nPWD\r\nCWD /\r\nTYPE I\r\nSITE EVERYTHING CASE 0\r\nSITE EVERYTHING REGEX 1\r\nSITE EVERYTHING FILTER_SEARCH file:\r\nSITE EVERYTHING FILTER_CASE 1\r\nSITE EVERYTHING SORT size_descending\r\nSITE EVERYTHING OFFSET 1\r\nSITE EVERYTHING COUNT 32\r\nSITE EVERYTHING SIZE_COLUMN 1\r\nSITE EVERYTHING DATE_CREATED_COLUMN 1\r\nSITE EVERYTHING DATE_MODIFIED_COLUMN 1\r\nSITE EVERYTHING ATTRIBUTES_COLUMN 1\r\nSITE EVERYTHING PATH_COLUMN 1\r\nEVERYTHING SEARCH a\r\nEVERYTHING QUERY\r\nPASV\r\nSIZE /a.txt\r\nRETR /a.txt\r\nQUIT\r\n' > "$here/corpus/etp/session"
(cd "$here/.." && EVERYWHERE_PROTOCOL_SEEDS="$here/corpus/protocol" cargo test -q -p everywhere-core --lib proto::tests::messages_round_trip >/dev/null)
echo "protocol seeds: $(ls "$here/corpus/protocol" | wc -l)"

# Seeds whose structures repeat, for every target that reads what somebody else wrote.
python3 "$here/make-repeats.py" "$here/corpus" "$extensions"
