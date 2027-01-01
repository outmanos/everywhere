//! Windows' property system: a file's shell property (what Explorer's columns and the Details tab show), asked by its
//! canonical name (`System.ComputerName`, `System.Language`).

use std::ffi::c_void;
use std::os::windows::ffi::OsStrExt;
use std::path::Path;

/// A shell property's value: a yes or no, a time (FILETIME, UTC), an unsigned whole number, or anything else as the
/// text Explorer shows for it.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum ShellValue {
    Bool(bool),
    Time(i64),
    Text(String),
    Number(u64),
}

#[repr(C)]
#[derive(Clone, Copy)]
struct Guid {
    data1: u32,
    data2: u16,
    data3: u16,
    data4: [u8; 8],
}

#[repr(C)]
#[derive(Clone, Copy)]
struct PropertyKey {
    fmtid: Guid,
    pid: u32,
}

/// PROPVARIANT: the type, three reserved words, then a 16-byte union.
#[repr(C)]
struct PropVariant {
    vt: u16,
    reserved: [u16; 3],
    data: [u64; 2],
}

/// The start of IPropertyStore's vtable (IUnknown, then GetCount, GetAt, GetValue).
#[repr(C)]
struct PropertyStoreVtbl {
    query_interface: usize,
    add_ref: usize,
    release: unsafe extern "system" fn(this: *mut c_void) -> u32,
    get_count: usize,
    get_at: usize,
    get_value:
        unsafe extern "system" fn(this: *mut c_void, key: *const PropertyKey, value: *mut PropVariant) -> i32,
}

const IID_IPROPERTYSTORE: Guid = Guid {
    data1: 0x886d_8eeb,
    data2: 0x8cf2,
    data3: 0x4446,
    data4: [0x8d, 0x02, 0xcd, 0xba, 0x1d, 0xbd, 0xcf, 0x99],
};
const GPS_DEFAULT: u32 = 0;
const GPS_DELAYCREATION: u32 = 0x20;
const VT_EMPTY: u16 = 0;
const VT_BOOL: u16 = 11;
const VT_UI1: u16 = 17;
const VT_UI2: u16 = 18;
const VT_UI4: u16 = 19;
const VT_UI8: u16 = 21;
const VT_FILETIME: u16 = 64;
const PDFF_DEFAULT: u32 = 0;
const PSTF_UTC: u32 = 0;

#[link(name = "ole32", kind = "raw-dylib")]
unsafe extern "system" {
    fn CoIncrementMTAUsage(cookie: *mut *mut c_void) -> i32;
    fn CoTaskMemFree(memory: *mut c_void);
    fn PropVariantClear(value: *mut PropVariant) -> i32;
}

#[link(name = "shell32", kind = "raw-dylib")]
unsafe extern "system" {
    fn SHGetPropertyStoreFromParsingName(
        path: *const u16,
        bind: *mut c_void,
        flags: u32,
        iid: *const Guid,
        out: *mut *mut c_void,
    ) -> i32;
}

#[link(name = "propsys", kind = "raw-dylib")]
unsafe extern "system" {
    fn PSGetPropertyKeyFromName(name: *const u16, key: *mut PropertyKey) -> i32;
    fn PSFormatForDisplayAlloc(
        key: *const PropertyKey,
        value: *const PropVariant,
        flags: u32,
        out: *mut *mut u16,
    ) -> i32;
    fn PropVariantToFileTime(value: *const PropVariant, flags: u32, out: *mut u64) -> i32;
}

fn wide(text: &std::ffi::OsStr) -> Vec<u16> {
    text.encode_wide().chain(Some(0)).collect()
}

/// COM (multithreaded) for every thread that has not chosen another kind, from the first use to the end of the process.
/// No thread enters and leaves it by itself: what runs when a thread ends does so inside Windows' loader, where leaving
/// COM may unload its libraries and crash.
pub(crate) fn use_com() {
    static COM: std::sync::Once = std::sync::Once::new();
    COM.call_once(|| {
        let mut cookie = std::ptr::null_mut();
        // SAFETY: `cookie` is writable. It would only serve to end this, which nothing does.
        unsafe { CoIncrementMTAUsage(&mut cookie) };
    });
}

#[link(name = "shlwapi", kind = "raw-dylib")]
unsafe extern "system" {
    fn AssocQueryStringW(
        flags: u32,
        what: u32,
        assoc: *const u16,
        extra: *const u16,
        out: *mut u16,
        out_len: *mut u32,
    ) -> i32;
}

/// The content type Windows registers for an extension (`txt` gives `text/plain`), as `content-type:` reads it on
/// Windows; `None` when the extension has none. Each extension is asked once and the answer kept.
pub fn registered_content_type(ext: &[u8]) -> Option<&'static str> {
    use std::collections::HashMap;
    use std::sync::{OnceLock, RwLock};
    type Answers = RwLock<HashMap<Box<[u8]>, Option<&'static str>>>;
    static KNOWN: OnceLock<Answers> = OnceLock::new();
    if ext.is_empty() || ext.len() > 64 {
        return None;
    }
    let known = KNOWN.get_or_init(Default::default);
    if let Some(&answer) = known.read().unwrap_or_else(|e| e.into_inner()).get(ext) {
        return answer;
    }
    let assoc: Vec<u16> =
        ".".encode_utf16().chain(String::from_utf8_lossy(ext).encode_utf16()).chain([0]).collect();
    let mut out = [0u16; 256];
    let mut len = out.len() as u32;
    // SAFETY: the association is NUL-terminated, the buffer holds `len` characters, the extra argument may be null.
    // ASSOCSTR_CONTENTTYPE is 14; ASSOCF_NOTRUNCATE (0x20) fails rather than cutting a long answer.
    let ok =
        unsafe { AssocQueryStringW(0x20, 14, assoc.as_ptr(), std::ptr::null(), out.as_mut_ptr(), &mut len) }
            == 0;
    let answer = ok
        .then(|| {
            let end = out.iter().position(|&c| c == 0).unwrap_or(out.len());
            String::from_utf16_lossy(&out[..end]).to_ascii_lowercase()
        })
        .filter(|text| !text.is_empty())
        // One string per distinct extension, kept for the life of the process.
        .map(|text| &*Box::leak(text.into_boxed_str()));
    known.write().unwrap_or_else(|e| e.into_inner()).insert(ext.into(), answer);
    answer
}

/// The shell property `name` (a canonical name such as `System.ComputerName`) of the file or folder at `path`; `None`
/// when the name is unknown, the item cannot be opened, or the property is empty. `fast` delays opening the file until
/// a property needs it, so the properties Windows keeps itself come without loading the handler of the file's type.
pub fn shell_property(path: &Path, name: &str, fast: bool) -> Option<ShellValue> {
    ask_shell_property(path, name, fast).ok()
}

/// The same; without a value, the call that gave none and its HRESULT (not negative: the property is empty).
fn ask_shell_property(path: &Path, name: &str, fast: bool) -> Result<ShellValue, (&'static str, i32)> {
    use_com();
    let mut key = PropertyKey { fmtid: Guid { data1: 0, data2: 0, data3: 0, data4: [0; 8] }, pid: 0 };
    let name = wide(std::ffi::OsStr::new(name));
    // SAFETY: `name` is NUL-terminated; `key` is writable.
    let hr = unsafe { PSGetPropertyKeyFromName(name.as_ptr(), &mut key) };
    if hr < 0 {
        return Err(("PSGetPropertyKeyFromName", hr));
    }
    let path = wide(path.as_os_str());
    let mut store: *mut c_void = std::ptr::null_mut();
    // SAFETY: `path` is NUL-terminated, no bind context, the IID is IPropertyStore's and `store` receives it.
    let hr = unsafe {
        SHGetPropertyStoreFromParsingName(
            path.as_ptr(),
            std::ptr::null_mut(),
            if fast { GPS_DELAYCREATION } else { GPS_DEFAULT },
            &IID_IPROPERTYSTORE,
            &mut store,
        )
    };
    if hr < 0 || store.is_null() {
        return Err(("SHGetPropertyStoreFromParsingName", hr));
    }
    // SAFETY: `store` is an IPropertyStore, whose first field is its vtable.
    let vtbl = unsafe { &**(store as *const *const PropertyStoreVtbl) };
    let mut value = PropVariant { vt: VT_EMPTY, reserved: [0; 3], data: [0; 2] };
    // SAFETY: a live store, a valid key and a writable, empty PROPVARIANT.
    let hr = unsafe { (vtbl.get_value)(store, &key, &mut value) };
    let out = if hr < 0 {
        Err(("IPropertyStore::GetValue", hr))
    } else {
        match value.vt {
            VT_EMPTY => Err(("IPropertyStore::GetValue", hr)),
            // VARIANT_BOOL: -1 is true, 0 false, in the first two bytes of the union.
            VT_BOOL => Ok(ShellValue::Bool(value.data[0] as u16 != 0)),
            // Unsigned whole numbers, little-endian at the start of the union.
            VT_UI1 => Ok(ShellValue::Number(value.data[0] & 0xFF)),
            VT_UI2 => Ok(ShellValue::Number(value.data[0] & 0xFFFF)),
            VT_UI4 => Ok(ShellValue::Number(value.data[0] & 0xFFFF_FFFF)),
            VT_UI8 => Ok(ShellValue::Number(value.data[0])),
            VT_FILETIME => {
                let mut at = 0u64;
                // SAFETY: a PROPVARIANT holding a FILETIME, and a writable FILETIME (two u32 words, as one u64).
                let hr = unsafe { PropVariantToFileTime(&value, PSTF_UTC, &mut at) };
                if hr >= 0 && at != 0 {
                    Ok(ShellValue::Time(at as i64))
                } else {
                    Err(("PropVariantToFileTime", hr))
                }
            }
            _ => {
                let mut text: *mut u16 = std::ptr::null_mut();
                // SAFETY: the key and the value it was read with; `text` receives a CoTaskMemAlloc'd string.
                let hr = unsafe { PSFormatForDisplayAlloc(&key, &value, PDFF_DEFAULT, &mut text) };
                if hr < 0 || text.is_null() {
                    Err(("PSFormatForDisplayAlloc", hr))
                } else {
                    // SAFETY: `text` is NUL-terminated; it is read, then freed once.
                    let shown = unsafe {
                        let len = (0..).take_while(|&i| *text.add(i) != 0).count();
                        let shown = String::from_utf16_lossy(std::slice::from_raw_parts(text, len));
                        CoTaskMemFree(text.cast());
                        shown
                    };
                    let shown = shown.trim().to_string();
                    if shown.is_empty() {
                        Err(("PSFormatForDisplayAlloc", hr))
                    } else {
                        Ok(ShellValue::Text(shown))
                    }
                }
            }
        }
    };
    // SAFETY: the value was filled by GetValue (or is still empty), and the store is released once.
    unsafe {
        PropVariantClear(&mut value);
        (vtbl.release)(store);
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    /// Every Windows registers `.txt` as plain text; a made-up extension has nothing, and asking again gives the kept
    /// answer.
    #[test]
    fn registered_content_types() {
        assert_eq!(registered_content_type(b"txt"), Some("text/plain"));
        assert_eq!(registered_content_type(b"txt"), Some("text/plain"));
        assert_eq!(registered_content_type(b"no-such-extension-here"), None);
        assert_eq!(registered_content_type(b""), None);
    }

    /// Threads that ask and end at once, one after the other and together (leaving COM as each ended crashed at times).
    #[test]
    fn threads_that_read_properties_come_and_go() {
        let folder = std::env::temp_dir();
        for _ in 0..25 {
            std::thread::scope(|scope| {
                for _ in 0..4 {
                    scope.spawn(|| {
                        assert!(shell_property(&folder, "System.ItemNameDisplay", true).is_some());
                        assert_eq!(registered_content_type(b"txt"), Some("text/plain"));
                    });
                }
            });
        }
    }

    #[test]
    fn shell_properties_are_read_by_their_canonical_name() {
        let dir = std::env::temp_dir().join(format!("everywhere-shell-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        let file = dir.join("note.txt");
        std::fs::write(&file, "hello").unwrap();
        // The computer a local file is on is this one.
        let computer = std::env::var("COMPUTERNAME").unwrap();
        match ask_shell_property(&file, "System.ComputerName", true) {
            Ok(ShellValue::Text(name)) => {
                assert!(name.to_lowercase().contains(&computer.to_lowercase()), "{name}")
            }
            Err((call, hr)) => panic!("no value: {call} gave {hr:#010x}"),
            other => panic!("{other:?}"),
        }
        // A program's language comes from its version resource.
        let notepad = Path::new(&std::env::var("SystemRoot").unwrap()).join("System32\\notepad.exe");
        assert!(matches!(shell_property(&notepad, "System.Language", false), Some(ShellValue::Text(_))));
        // A time is a FILETIME.
        assert!(
            matches!(shell_property(&file, "System.DateModified", true), Some(ShellValue::Time(at)) if at > 0)
        );
        // Any property by its canonical name, in any case (the search lowercases function names).
        assert!(
            matches!(shell_property(&file, "System.ItemNameDisplay", true), Some(ShellValue::Text(name)) if name.starts_with("note"))
        );
        // Unknown names, missing files and empty properties are nothing.
        assert_eq!(shell_property(&file, "System.NoSuchThing", false), None);
        assert_eq!(shell_property(&dir.join("missing.txt"), "System.ComputerName", false), None);
        assert_eq!(shell_property(&file, "System.Media.SubTitle", false), None);
        // The names the search functions ask for are all known to Windows.
        for name in [
            "System.StorageProviderUIStatus",
            "System.OfflineStatus",
            "System.OfflineAvailability",
            "System.ComputerName",
            "System.SharedWith",
            "System.Language",
            "System.Media.SubTitle",
            "System.ParentalRatingReason",
            "System.Music.IsCompilation",
            "System.DRM.IsProtected",
            "System.DateAcquired",
        ] {
            let mut key = PropertyKey { fmtid: Guid { data1: 0, data2: 0, data3: 0, data4: [0; 8] }, pid: 0 };
            let wide_name = wide(std::ffi::OsStr::new(name));
            // SAFETY: a NUL-terminated name and a writable key.
            assert!(unsafe { PSGetPropertyKeyFromName(wide_name.as_ptr(), &mut key) } >= 0, "{name}");
        }
        std::fs::remove_dir_all(&dir).unwrap();
    }
}
