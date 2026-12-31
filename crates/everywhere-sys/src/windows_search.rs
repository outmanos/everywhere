//! The Windows Search index, for `system-index:`: the paths of the files and folders it has for a query in Advanced
//! Query Syntax, as Explorer's search box takes it. Windows turns the query into its SQL (ISearchQueryHelper) and its
//! OLE DB provider answers, trimmed to what the calling user may see.

use std::ffi::c_void;
use std::io;
use std::ptr::null_mut;

#[repr(C)]
#[derive(Clone, Copy)]
struct Guid {
    data1: u32,
    data2: u16,
    data3: u16,
    data4: [u8; 8],
}

const fn guid(data1: u32, data2: u16, data3: u16, data4: [u8; 8]) -> Guid {
    Guid { data1, data2, data3, data4 }
}

const CLSID_SEARCH_MANAGER: Guid =
    guid(0x7d09_6c5f, 0xac08, 0x4f1f, [0xbe, 0xb7, 0x5c, 0x22, 0xc5, 0x17, 0xce, 0x39]);
const IID_ISEARCH_MANAGER: Guid =
    guid(0xab31_0581, 0xac80, 0x11d1, [0x8d, 0xf3, 0x00, 0xc0, 0x4f, 0xb6, 0xef, 0x69]);
const CLSID_MSDAINITIALIZE: Guid =
    guid(0x2206_cdb0, 0x19c1, 0x11d1, [0x89, 0xe0, 0x00, 0xc0, 0x4f, 0xd7, 0xa8, 0x29]);
const IID_IDATA_INITIALIZE: Guid =
    guid(0x2206_ccb1, 0x19c1, 0x11d1, [0x89, 0xe0, 0x00, 0xc0, 0x4f, 0xd7, 0xa8, 0x29]);
const IID_IDB_INITIALIZE: Guid =
    guid(0x0c73_3a8b, 0x2a1c, 0x11ce, [0xad, 0xe5, 0x00, 0xaa, 0x00, 0x44, 0x77, 0x3d]);
const IID_IDB_CREATE_SESSION: Guid =
    guid(0x0c73_3a5d, 0x2a1c, 0x11ce, [0xad, 0xe5, 0x00, 0xaa, 0x00, 0x44, 0x77, 0x3d]);
const IID_IDB_CREATE_COMMAND: Guid =
    guid(0x0c73_3a1d, 0x2a1c, 0x11ce, [0xad, 0xe5, 0x00, 0xaa, 0x00, 0x44, 0x77, 0x3d]);
const IID_ICOMMAND_TEXT: Guid =
    guid(0x0c73_3a27, 0x2a1c, 0x11ce, [0xad, 0xe5, 0x00, 0xaa, 0x00, 0x44, 0x77, 0x3d]);
const IID_IROWSET: Guid = guid(0x0c73_3a7c, 0x2a1c, 0x11ce, [0xad, 0xe5, 0x00, 0xaa, 0x00, 0x44, 0x77, 0x3d]);
const IID_IACCESSOR: Guid =
    guid(0x0c73_3a8c, 0x2a1c, 0x11ce, [0xad, 0xe5, 0x00, 0xaa, 0x00, 0x44, 0x77, 0x3d]);
const DBGUID_DEFAULT: Guid =
    guid(0xc8b5_21fb, 0x5cf3, 0x11ce, [0xad, 0xe5, 0x00, 0xaa, 0x00, 0x44, 0x77, 0x3d]);

const CLSCTX_INPROC_SERVER: u32 = 1;
const CLSCTX_LOCAL_SERVER: u32 = 4;
const COINIT_MULTITHREADED: u32 = 0;
const RPC_E_CHANGED_MODE: i32 = 0x8001_0106_u32 as i32;
const DB_S_ENDOFROWSET: i32 = 0x0004_0ec6;
const DBACCESSOR_ROWDATA: u32 = 2;
const DBPART_VALUE: u32 = 1;
const DBPART_STATUS: u32 = 4;
const DBMEMOWNER_PROVIDEROWNED: u32 = 1;
const DBPARAMIO_NOTPARAM: u32 = 0;
const DBTYPE_WSTR_BYREF: u16 = 130 | 0x4000;
const DBSTATUS_S_OK: u32 = 0;

#[link(name = "ole32", kind = "raw-dylib")]
unsafe extern "system" {
    fn CoInitializeEx(reserved: *mut c_void, flags: u32) -> i32;
    fn CoUninitialize();
    fn CoCreateInstance(
        clsid: *const Guid,
        outer: *mut c_void,
        context: u32,
        iid: *const Guid,
        out: *mut *mut c_void,
    ) -> i32;
    fn CoTaskMemFree(memory: *mut c_void);
}

/// A COM interface pointer, released when dropped.
struct Com(*mut c_void);

impl Com {
    /// The `index`th entry of the object's vtable.
    ///
    /// # Safety
    /// The object's vtable has at least `index + 1` entries.
    unsafe fn method(&self, index: usize) -> *const c_void {
        // SAFETY: a live object, whose first field is its vtable; the caller vouches for the length.
        unsafe { *(*(self.0 as *const *const *const c_void)).add(index) }
    }

    fn query(&self, iid: &Guid) -> io::Result<Com> {
        type Qi = unsafe extern "system" fn(*mut c_void, *const Guid, *mut *mut c_void) -> i32;
        let mut out = null_mut();
        // SAFETY: QueryInterface is every interface's first method.
        let hr = unsafe { std::mem::transmute::<*const c_void, Qi>(self.method(0))(self.0, iid, &mut out) };
        checked(hr, out, "does not offer what is needed")
    }
}

impl Drop for Com {
    fn drop(&mut self) {
        type Release = unsafe extern "system" fn(*mut c_void) -> u32;
        // SAFETY: Release is every interface's third method, and this reference is given up once.
        unsafe { std::mem::transmute::<*const c_void, Release>(self.method(2))(self.0) };
    }
}

fn checked(hr: i32, out: *mut c_void, what: &str) -> io::Result<Com> {
    if hr < 0 || out.is_null() {
        Err(io::Error::other(format!("Windows Search {what} (0x{:08x})", hr as u32)))
    } else {
        Ok(Com(out))
    }
}

fn wide(text: &str) -> Vec<u16> {
    text.encode_utf16().chain(Some(0)).collect()
}

/// Takes a string the callee allocated with CoTaskMemAlloc.
///
/// # Safety
/// `text` is null or a NUL-terminated string from CoTaskMemAlloc, not used afterwards.
unsafe fn take(text: *mut u16) -> Option<String> {
    if text.is_null() {
        return None;
    }
    // SAFETY: NUL-terminated, then freed once.
    unsafe {
        let len = (0..).take_while(|&i| *text.add(i) != 0).count();
        let out = String::from_utf16_lossy(std::slice::from_raw_parts(text, len));
        CoTaskMemFree(text.cast());
        Some(out)
    }
}

struct Apartment(bool);

impl Drop for Apartment {
    fn drop(&mut self) {
        if self.0 {
            // SAFETY: matches this call's successful CoInitializeEx.
            unsafe { CoUninitialize() };
        }
    }
}

#[repr(C)]
struct DbBinding {
    ordinal: usize,
    value_at: usize,
    length_at: usize,
    status_at: usize,
    type_info: *mut c_void,
    object: *mut c_void,
    bind_ext: *mut c_void,
    part: u32,
    mem_owner: u32,
    param_io: u32,
    max_len: usize,
    flags: u32,
    kind: u16,
    precision: u8,
    scale: u8,
}

/// One row as the accessor writes it: the path (owned by the provider) and its status.
#[repr(C)]
struct PathRow {
    path: *const u16,
    status: u32,
}

/// The paths of what the Windows Search index has for `query` (Advanced Query Syntax), as the calling user may see
/// them. An error when Windows Search cannot answer (its service is off, or the query is not understood).
pub fn system_index_paths(query: &str) -> io::Result<Vec<String>> {
    // SAFETY: no reserved pointer; undone by Apartment when it succeeded.
    let hr = unsafe { CoInitializeEx(null_mut(), COINIT_MULTITHREADED) };
    let _apartment = Apartment(hr >= 0 && hr != RPC_E_CHANGED_MODE);
    let mut out = null_mut();
    // SAFETY: the search manager's class and interface, and a slot for it.
    let hr = unsafe {
        CoCreateInstance(
            &CLSID_SEARCH_MANAGER,
            null_mut(),
            CLSCTX_LOCAL_SERVER,
            &IID_ISEARCH_MANAGER,
            &mut out,
        )
    };
    let manager = checked(hr, out, "is not available")?;
    // The SQL for the query, from Windows' own query helper, with the one column read.
    let (connection, sql) = {
        type GetCatalog = unsafe extern "system" fn(*mut c_void, *const u16, *mut *mut c_void) -> i32;
        type GetHelper = unsafe extern "system" fn(*mut c_void, *mut *mut c_void) -> i32;
        type GetText = unsafe extern "system" fn(*mut c_void, *mut *mut u16) -> i32;
        type PutText = unsafe extern "system" fn(*mut c_void, *const u16) -> i32;
        type Generate = unsafe extern "system" fn(*mut c_void, *const u16, *mut *mut u16) -> i32;
        let name = wide("SystemIndex");
        let mut out = null_mut();
        // SAFETY: ISearchManager::GetCatalog is its 11th method (IUnknown, then seven).
        let hr = unsafe {
            std::mem::transmute::<*const c_void, GetCatalog>(manager.method(10))(
                manager.0,
                name.as_ptr(),
                &mut out,
            )
        };
        let catalog = checked(hr, out, "has no system index")?;
        let mut out = null_mut();
        // SAFETY: ISearchCatalogManager::GetQueryHelper is its 26th method.
        let hr = unsafe {
            std::mem::transmute::<*const c_void, GetHelper>(catalog.method(25))(catalog.0, &mut out)
        };
        let helper = checked(hr, out, "has no query helper")?;
        let columns = wide("System.ItemPathDisplay");
        // SAFETY: ISearchQueryHelper's methods by their place: get_ConnectionString 4th, put_QuerySelectColumns
        // 15th, GenerateSQLFromUserQuery 21st; strings are NUL-terminated and the answers CoTaskMemAlloc'd.
        unsafe {
            let mut text = null_mut();
            let hr = std::mem::transmute::<*const c_void, GetText>(helper.method(3))(helper.0, &mut text);
            let connection = take(text).filter(|_| hr >= 0);
            let hr =
                std::mem::transmute::<*const c_void, PutText>(helper.method(14))(helper.0, columns.as_ptr());
            if hr < 0 {
                return Err(checked(hr, null_mut(), "would not take the column")
                    .err()
                    .unwrap_or_else(io::Error::last_os_error));
            }
            let query = wide(query);
            let mut text = null_mut();
            let hr = std::mem::transmute::<*const c_void, Generate>(helper.method(20))(
                helper.0,
                query.as_ptr(),
                &mut text,
            );
            let sql = take(text).filter(|_| hr >= 0);
            match (connection, sql) {
                (Some(connection), Some(sql)) => (connection, sql),
                _ => {
                    return Err(io::Error::other(format!(
                        "Windows Search did not understand the query (0x{:08x})",
                        hr as u32
                    )));
                }
            }
        }
    };
    // The provider: data source, session, command, rows.
    let mut out = null_mut();
    // SAFETY: the data links class and IDataInitialize, and a slot.
    let hr = unsafe {
        CoCreateInstance(
            &CLSID_MSDAINITIALIZE,
            null_mut(),
            CLSCTX_INPROC_SERVER,
            &IID_IDATA_INITIALIZE,
            &mut out,
        )
    };
    let links = checked(hr, out, "has no data links")?;
    type GetDataSource = unsafe extern "system" fn(
        *mut c_void,
        *mut c_void,
        u32,
        *const u16,
        *const Guid,
        *mut *mut c_void,
    ) -> i32;
    type NoArgs = unsafe extern "system" fn(*mut c_void) -> i32;
    type Create = unsafe extern "system" fn(*mut c_void, *mut c_void, *const Guid, *mut *mut c_void) -> i32;
    type SetText = unsafe extern "system" fn(*mut c_void, *const Guid, *const u16) -> i32;
    type Execute = unsafe extern "system" fn(
        *mut c_void,
        *mut c_void,
        *const Guid,
        *mut c_void,
        *mut isize,
        *mut *mut c_void,
    ) -> i32;
    type CreateAccessor = unsafe extern "system" fn(
        *mut c_void,
        u32,
        usize,
        *const DbBinding,
        usize,
        *mut usize,
        *mut u32,
    ) -> i32;
    type ReleaseAccessor = unsafe extern "system" fn(*mut c_void, usize, *mut u32) -> i32;
    type GetNextRows =
        unsafe extern "system" fn(*mut c_void, usize, isize, isize, *mut usize, *mut *mut usize) -> i32;
    type GetData = unsafe extern "system" fn(*mut c_void, usize, usize, *mut c_void) -> i32;
    type ReleaseRows =
        unsafe extern "system" fn(*mut c_void, usize, *const usize, *mut u32, *mut u32, *mut u32) -> i32;
    let connection = wide(&connection);
    let sql = wide(&sql);
    let mut paths = Vec::new();
    // SAFETY: each call is the interface's method at its place in oledb.h / msdasc.h, on live objects, with
    // NUL-terminated strings, writable slots, and the row handles the provider gave, released once.
    unsafe {
        let mut out = null_mut();
        let hr = std::mem::transmute::<*const c_void, GetDataSource>(links.method(3))(
            links.0,
            null_mut(),
            CLSCTX_INPROC_SERVER,
            connection.as_ptr(),
            &IID_IDB_INITIALIZE,
            &mut out,
        );
        let source = checked(hr, out, "could not be opened")?;
        let hr = std::mem::transmute::<*const c_void, NoArgs>(source.method(3))(source.0);
        if hr < 0 {
            return Err(io::Error::other(format!(
                "Windows Search could not be opened (0x{:08x})",
                hr as u32
            )));
        }
        let sessions = source.query(&IID_IDB_CREATE_SESSION)?;
        let mut out = null_mut();
        let hr = std::mem::transmute::<*const c_void, Create>(sessions.method(3))(
            sessions.0,
            null_mut(),
            &IID_IDB_CREATE_COMMAND,
            &mut out,
        );
        let session = checked(hr, out, "gave no session")?;
        let mut out = null_mut();
        let hr = std::mem::transmute::<*const c_void, Create>(session.method(3))(
            session.0,
            null_mut(),
            &IID_ICOMMAND_TEXT,
            &mut out,
        );
        let command = checked(hr, out, "gave no command")?;
        let hr = std::mem::transmute::<*const c_void, SetText>(command.method(7))(
            command.0,
            &DBGUID_DEFAULT,
            sql.as_ptr(),
        );
        if hr < 0 {
            return Err(io::Error::other(format!("Windows Search refused the query (0x{:08x})", hr as u32)));
        }
        let mut out = null_mut();
        let hr = std::mem::transmute::<*const c_void, Execute>(command.method(4))(
            command.0,
            null_mut(),
            &IID_IROWSET,
            null_mut(),
            null_mut(),
            &mut out,
        );
        let rows = checked(hr, out, "could not run the query")?;
        let accessors = rows.query(&IID_IACCESSOR)?;
        let binding = DbBinding {
            ordinal: 1,
            value_at: std::mem::offset_of!(PathRow, path),
            length_at: 0,
            status_at: std::mem::offset_of!(PathRow, status),
            type_info: null_mut(),
            object: null_mut(),
            bind_ext: null_mut(),
            part: DBPART_VALUE | DBPART_STATUS,
            mem_owner: DBMEMOWNER_PROVIDEROWNED,
            param_io: DBPARAMIO_NOTPARAM,
            max_len: 0,
            flags: 0,
            kind: DBTYPE_WSTR_BYREF,
            precision: 0,
            scale: 0,
        };
        let mut accessor = 0usize;
        let mut status = 0u32;
        let hr = std::mem::transmute::<*const c_void, CreateAccessor>(accessors.method(4))(
            accessors.0,
            DBACCESSOR_ROWDATA,
            1,
            &binding,
            std::mem::size_of::<PathRow>(),
            &mut accessor,
            &mut status,
        );
        if hr < 0 {
            return Err(io::Error::other(format!("Windows Search gave no accessor (0x{:08x})", hr as u32)));
        }
        let mut handles = [0usize; 256];
        loop {
            let mut fetched = 0usize;
            let mut into = handles.as_mut_ptr();
            let hr = std::mem::transmute::<*const c_void, GetNextRows>(rows.method(5))(
                rows.0,
                0,
                0,
                handles.len() as isize,
                &mut fetched,
                &mut into,
            );
            if hr < 0 {
                std::mem::transmute::<*const c_void, ReleaseAccessor>(accessors.method(6))(
                    accessors.0,
                    accessor,
                    null_mut(),
                );
                return Err(io::Error::other(format!(
                    "Windows Search stopped answering (0x{:08x})",
                    hr as u32
                )));
            }
            let fetched = fetched.min(handles.len());
            for &handle in &handles[..fetched] {
                let mut row = PathRow { path: std::ptr::null(), status: 1 };
                let hr = std::mem::transmute::<*const c_void, GetData>(rows.method(4))(
                    rows.0,
                    handle,
                    accessor,
                    (&mut row as *mut PathRow).cast(),
                );
                if hr >= 0 && row.status == DBSTATUS_S_OK && !row.path.is_null() {
                    let len = (0..).take_while(|&i| *row.path.add(i) != 0).count();
                    paths.push(String::from_utf16_lossy(std::slice::from_raw_parts(row.path, len)));
                }
            }
            if fetched > 0 {
                std::mem::transmute::<*const c_void, ReleaseRows>(rows.method(6))(
                    rows.0,
                    fetched,
                    handles.as_ptr(),
                    null_mut(),
                    null_mut(),
                    null_mut(),
                );
            }
            if hr == DB_S_ENDOFROWSET || fetched == 0 {
                break;
            }
        }
        std::mem::transmute::<*const c_void, ReleaseAccessor>(accessors.method(6))(
            accessors.0,
            accessor,
            null_mut(),
        );
    }
    Ok(paths)
}

#[cfg(test)]
mod tests {
    use super::*;

    /// Windows Search answers a query in Advanced Query Syntax with full paths (the index here has folders).
    #[test]
    fn system_index_answers_with_paths() {
        let found = match system_index_paths("kind:folder") {
            // The service is disabled, as on GitHub's machines.
            Err(error) if error.to_string().contains("0x80070422") => return println!("skipped: {error}"),
            found => found.expect("Windows Search answers"),
        };
        println!("{} folders, first {:?}", found.len(), found.first());
        assert!(!found.is_empty());
        assert!(
            found.iter().all(|p| p.as_bytes().get(1) == Some(&b':') || p.starts_with(r"\\")),
            "{:?}",
            &found[..5]
        );
    }
}
