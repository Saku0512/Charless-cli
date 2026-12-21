// Metadata is prepared and validated on the staged file before replacement.
// If copying it fails, the original destination is not changed.
use std::fs::{File, OpenOptions};
use std::io::{self, Write};
use std::path::Path;
use tempfile::NamedTempFile;

use super::Error;

const UNSAFE_METADATA: &str =
    "保存先のファイルの属性を安全に保持できません。名前を付けて保存してください。";

fn message(err: io::Error) -> Error {
    err.to_string()
}

pub(super) fn open_for_save(path: &Path) -> Result<File, Error> {
    let mut options = OpenOptions::new();
    // A directory may allow renaming even if the file itself cannot be
    // written. Do not use replacement to bypass the destination's ACL.
    options.read(true).write(true);
    #[cfg(unix)]
    {
        use std::os::unix::fs::OpenOptionsExt;
        options.custom_flags(libc::O_NONBLOCK | libc::O_NOFOLLOW);
    }
    #[cfg(windows)]
    {
        use std::os::windows::fs::OpenOptionsExt;
        use windows_sys::Win32::Storage::FileSystem::{
            FILE_FLAG_OPEN_REPARSE_POINT, FILE_SHARE_READ, FILE_SHARE_WRITE,
        };
        // Deny deleting or renaming this path until we have checked the
        // staged copy against it. Other writers remain subject to revalidation.
        options
            .custom_flags(FILE_FLAG_OPEN_REPARSE_POINT)
            .share_mode(FILE_SHARE_READ | FILE_SHARE_WRITE);
    }
    let file = options
        .open(path)
        .map_err(|e| format!("保存先の確認: {e}"))?;
    if !file.metadata().map_err(message)?.is_file() {
        return Err(UNSAFE_METADATA.into());
    }
    validate(&file)?;
    Ok(file)
}

// This excludes access time, which our own reads can change. A final
// revision comparison catches writes or metadata changes during verification.
#[cfg(unix)]
pub(super) type Revision = (i64, i64, i64, i64, u64);

#[cfg(unix)]
pub(super) fn revision(file: &File) -> Result<Revision, Error> {
    use std::os::unix::fs::MetadataExt;
    let m = file.metadata().map_err(message)?;
    Ok((
        m.ctime(),
        m.ctime_nsec(),
        m.mtime(),
        m.mtime_nsec(),
        m.len(),
    ))
}

#[cfg(windows)]
pub(super) type Revision = (i64, i64, i64, u32, u64);

#[cfg(windows)]
pub(super) fn revision(file: &File) -> Result<Revision, Error> {
    use std::os::windows::io::AsRawHandle;
    use windows_sys::Win32::Storage::FileSystem::{
        FileBasicInfo, GetFileInformationByHandleEx, FILE_BASIC_INFO,
    };
    let mut info = FILE_BASIC_INFO::default();
    if unsafe {
        GetFileInformationByHandleEx(
            file.as_raw_handle(),
            FileBasicInfo,
            (&mut info as *mut FILE_BASIC_INFO).cast(),
            std::mem::size_of::<FILE_BASIC_INFO>() as u32,
        )
    } == 0
    {
        return Err(format!(
            "ファイルの更新情報: {}",
            io::Error::last_os_error()
        ));
    }
    Ok((
        info.CreationTime,
        info.LastWriteTime,
        info.ChangeTime,
        info.FileAttributes,
        file.metadata().map_err(message)?.len(),
    ))
}

#[cfg(unix)]
fn validate(file: &File) -> Result<(), Error> {
    use std::os::unix::fs::MetadataExt;
    let meta = file.metadata().map_err(message)?;
    // Replacing a multiply linked inode would silently leave the other
    // names pointing at stale contents. Never copy set-id bits onto new data.
    if meta.nlink() != 1 || meta.mode() & 0o6000 != 0 || meta.permissions().readonly() {
        return Err(UNSAFE_METADATA.into());
    }
    Ok(())
}

#[cfg(unix)]
pub(super) fn private_directory(parent: &Path) -> Result<tempfile::TempDir, Error> {
    use std::os::unix::fs::{MetadataExt, PermissionsExt};
    let dir = tempfile::Builder::new()
        .prefix(".charless-")
        .permissions(std::fs::Permissions::from_mode(0o700))
        .tempdir_in(parent)
        .map_err(message)?;
    let handle = File::open(dir.path()).map_err(message)?;
    let meta = handle.metadata().map_err(message)?;
    if meta.mode() & 0o777 != 0o700 {
        return Err(UNSAFE_METADATA.into());
    }
    #[cfg(target_os = "macos")]
    macos::verify_private_directory(&handle)?;
    Ok(dir)
}

#[cfg(unix)]
pub(super) fn verify(
    original: &File,
    staged: &File,
    _path: &Path,
    _staged_path: &Path,
) -> Result<(), Error> {
    use std::os::unix::fs::MetadataExt;
    validate(original)?;
    let a = original.metadata().map_err(message)?;
    let b = staged.metadata().map_err(message)?;
    if a.uid() != b.uid() || a.gid() != b.gid() || a.mode() != b.mode() || b.nlink() != 1 {
        return Err(UNSAFE_METADATA.into());
    }
    #[cfg(target_os = "linux")]
    linux::verify_inode_flags(original, staged)?;
    verify_extended(original, staged)
}

#[cfg(unix)]
pub(super) fn stage(
    mut temp: NamedTempFile,
    _path: &Path,
    original: Option<&File>,
    source: &str,
) -> Result<NamedTempFile, Error> {
    if let Some(original) = original {
        use std::os::unix::{fs::MetadataExt, io::AsRawFd};
        let meta = original.metadata().map_err(message)?;
        let staged = temp.as_file();
        let current = staged.metadata().map_err(message)?;
        // Owner/group must be correct before an ACL grants access. A private
        // directory additionally prevents traversal while metadata is staged.
        if meta.uid() != current.uid() || meta.gid() != current.gid() {
            if unsafe { libc::fchown(staged.as_raw_fd(), meta.uid(), meta.gid()) } != 0 {
                return Err(message(io::Error::last_os_error()));
            }
        }
        #[cfg(target_os = "linux")]
        linux::copy_inode_flags(original, staged)?;
        #[cfg(target_os = "macos")]
        macos::copy_acl(original, staged)?;
    }
    temp.write_all(source.as_bytes()).map_err(message)?;
    if let Some(original) = original {
        let meta = original.metadata().map_err(message)?;
        let staged = temp.as_file();
        copy_extended(original, staged)?;
        staged
            .set_permissions(meta.permissions())
            .map_err(message)?;
        verify(original, staged, _path, temp.path())?;
    }
    temp.as_file().sync_all().map_err(message)?;
    Ok(temp)
}

#[cfg(unix)]
pub(super) fn replace(temp: NamedTempFile, path: &Path) -> Result<File, Error> {
    temp.persist(path).map_err(|e| e.to_string())
}

#[cfg(target_os = "linux")]
mod linux {
    use super::*;
    use std::collections::BTreeMap;
    use std::ffi::CString;
    use std::os::fd::AsRawFd;
    use std::ptr;

    type Attributes = BTreeMap<CString, Vec<u8>>;

    fn length(value: libc::ssize_t) -> io::Result<usize> {
        if value < 0 {
            Err(io::Error::last_os_error())
        } else {
            Ok(value as usize)
        }
    }

    // Preserve only user-settable settings that do not grant privileges.
    // Other bits describe the new inode's own filesystem representation.
    const USER_FLAGS: libc::c_int = 0x40 | 0x80 | 0x08; // nodump, noatime, sync

    fn read_flags(file: &File) -> Result<Option<libc::c_int>, Error> {
        let mut flags: libc::c_int = 0;
        if unsafe { libc::ioctl(file.as_raw_fd(), libc::FS_IOC_GETFLAGS, &mut flags) } == 0 {
            return Ok(Some(flags));
        }
        let err = io::Error::last_os_error();
        if matches!(err.raw_os_error(), Some(libc::ENOTTY | libc::EOPNOTSUPP)) {
            return Ok(None);
        }
        Err(message(err))
    }

    pub fn verify_inode_flags(original: &File, staged: &File) -> Result<(), Error> {
        if read_flags(original)?.map(|n| n & USER_FLAGS)
            != read_flags(staged)?.map(|n| n & USER_FLAGS)
        {
            return Err(UNSAFE_METADATA.into());
        }
        Ok(())
    }

    pub fn copy_inode_flags(original: &File, staged: &File) -> Result<(), Error> {
        let (original_flags, current) = match (read_flags(original)?, read_flags(staged)?) {
            (None, None) => return Ok(()),
            (Some(original), Some(current)) => (original, current),
            _ => return Err(UNSAFE_METADATA.into()),
        };
        let wanted = (current & !USER_FLAGS) | (original_flags & USER_FLAGS);
        if wanted != current
            && unsafe { libc::ioctl(staged.as_raw_fd(), libc::FS_IOC_SETFLAGS, &wanted) } != 0
        {
            return Err(message(io::Error::last_os_error()));
        }
        if read_flags(staged)?.map(|flags| flags & USER_FLAGS) != Some(original_flags & USER_FLAGS)
        {
            return Err(UNSAFE_METADATA.into());
        }
        Ok(())
    }

    pub fn attributes(file: &File) -> io::Result<Attributes> {
        let fd = file.as_raw_fd();
        let size = match length(unsafe { libc::flistxattr(fd, ptr::null_mut(), 0) }) {
            Ok(size) => size,
            Err(err) if err.raw_os_error() == Some(libc::ENOTSUP) => return Ok(Attributes::new()),
            Err(err) => return Err(err),
        };
        if size == 0 {
            return Ok(Attributes::new());
        }
        let mut names = vec![0u8; size];
        let n = length(unsafe { libc::flistxattr(fd, names.as_mut_ptr().cast(), names.len()) })?;
        names.truncate(n);
        let mut attrs = Attributes::new();
        for name in names.split(|&b| b == 0).filter(|name| !name.is_empty()) {
            let name = CString::new(name).map_err(io::Error::other)?;
            let size = length(unsafe { libc::fgetxattr(fd, name.as_ptr(), ptr::null_mut(), 0) })?;
            // Keep at least one byte of capacity: a zero-size query can
            // otherwise succeed even if an empty attribute grew meanwhile.
            let mut value = vec![0; size.max(1)];
            let n = length(unsafe {
                libc::fgetxattr(fd, name.as_ptr(), value.as_mut_ptr().cast(), value.len())
            })?;
            value.truncate(n);
            attrs.insert(name, value);
        }
        Ok(attrs)
    }

    pub fn copy_extended(original: &File, staged: &File) -> Result<(), Error> {
        let wanted = attributes(original).map_err(message)?;
        let current = attributes(staged).map_err(message)?;
        let fd = staged.as_raw_fd();
        for (name, value) in &wanted {
            // Executable capabilities and signatures describe the old
            // contents. Copying them to new bytes is unsafe even as root.
            if matches!(
                name.as_bytes(),
                b"security.capability" | b"security.ima" | b"security.evm"
            ) {
                return Err(UNSAFE_METADATA.into());
            }
            if current.get(name) == Some(value) {
                continue;
            }
            // Only set attributes with document-level meaning. A security
            // label or other privileged attribute must match the value the
            // filesystem already assigned to the temporary inode.
            if !name.as_bytes().starts_with(b"user.")
                && name.as_bytes() != b"system.posix_acl_access"
            {
                return Err(UNSAFE_METADATA.into());
            }
            if unsafe { libc::fsetxattr(fd, name.as_ptr(), value.as_ptr().cast(), value.len(), 0) }
                != 0
            {
                return Err(message(io::Error::last_os_error()));
            }
        }
        // A directory's defaults may have given the new inode attributes
        // (including an ACL) that the original file did not have.
        for name in current.keys() {
            if wanted.contains_key(name) {
                continue;
            }
            if !name.as_bytes().starts_with(b"user.")
                && name.as_bytes() != b"system.posix_acl_access"
            {
                return Err(UNSAFE_METADATA.into());
            }
            if unsafe { libc::fremovexattr(fd, name.as_ptr()) } != 0 {
                return Err(message(io::Error::last_os_error()));
            }
        }
        Ok(())
    }

    pub fn verify_extended(original: &File, staged: &File) -> Result<(), Error> {
        if attributes(original).map_err(message)? != attributes(staged).map_err(message)? {
            return Err(UNSAFE_METADATA.into());
        }
        Ok(())
    }
}

#[cfg(target_os = "linux")]
use linux::{copy_extended, verify_extended};

#[cfg(target_os = "macos")]
mod macos {
    use super::*;
    use std::os::fd::AsRawFd;

    // Darwin's ACL functions are not exposed by libc's Rust bindings.
    // Compare binary ACLs (which include ordered ACEs and inheritance flags),
    // not an abbreviated display representation.
    type Acl = *mut libc::c_void;
    unsafe extern "C" {
        fn acl_get_fd(fd: libc::c_int) -> Acl;
        fn acl_free(acl: *mut libc::c_void) -> libc::c_int;
        fn acl_size(acl: Acl) -> libc::ssize_t;
        fn acl_copy_ext(buf: *mut libc::c_void, acl: Acl, len: libc::ssize_t) -> libc::ssize_t;
    }

    fn acl_bytes(file: &File) -> Result<Option<Vec<u8>>, Error> {
        let acl = unsafe { acl_get_fd(file.as_raw_fd()) };
        if acl.is_null() {
            let err = io::Error::last_os_error();
            if err.raw_os_error() == Some(libc::ENOENT) {
                return Ok(None);
            }
            return Err(message(err));
        }
        struct Guard(Acl);
        impl Drop for Guard {
            fn drop(&mut self) {
                unsafe {
                    acl_free(self.0);
                }
            }
        }
        let acl = Guard(acl);
        let size = unsafe { acl_size(acl.0) };
        if size <= 0 {
            return Err(message(io::Error::last_os_error()));
        }
        let mut bytes = vec![0u8; size as usize];
        if unsafe { acl_copy_ext(bytes.as_mut_ptr().cast(), acl.0, size) } != size {
            return Err(message(io::Error::last_os_error()));
        }
        Ok(Some(bytes))
    }

    fn native_copy(
        original: &File,
        staged: &File,
        flags: libc::copyfile_flags_t,
    ) -> Result<(), Error> {
        if unsafe {
            libc::fcopyfile(
                original.as_raw_fd(),
                staged.as_raw_fd(),
                std::ptr::null_mut(),
                flags,
            )
        } != 0
        {
            return Err(message(io::Error::last_os_error()));
        }
        Ok(())
    }

    pub fn copy_acl(original: &File, staged: &File) -> Result<(), Error> {
        // The parent directory may have inherited ACLs even on an empty
        // temporary file. Ensure exact access before writing any bytes.
        native_copy(original, staged, libc::COPYFILE_ACL)?;
        verify_acl(original, staged)
    }

    pub fn copy_extended(original: &File, staged: &File) -> Result<(), Error> {
        // Use the native fd-based API for xattrs, Finder information and
        // resource forks, without copying the data or old modification times.
        // Bound metadata our verifier can read before starting the native
        // copy. A later change still fails the final byte-for-byte comparison.
        attributes(original)?;
        native_copy(original, staged, libc::COPYFILE_XATTR)
    }

    pub fn verify_private_directory(file: &File) -> Result<(), Error> {
        // Darwin's extended ACL could override mode 0700. Refuse an inherited
        // ACL on this private directory rather than exposing staged content.
        if acl_bytes(file)?.is_some() {
            return Err(UNSAFE_METADATA.into());
        }
        Ok(())
    }

    fn verify_acl(original: &File, staged: &File) -> Result<(), Error> {
        if acl_bytes(original)? != acl_bytes(staged)? {
            return Err(UNSAFE_METADATA.into());
        }
        Ok(())
    }

    fn attributes(file: &File) -> Result<std::collections::BTreeMap<Vec<u8>, Vec<u8>>, Error> {
        use std::ffi::CString;
        use std::ptr;
        const MAX_METADATA: usize = 64 * 1024 * 1024;
        let fd = file.as_raw_fd();
        let mut total = 0usize;
        fn length(n: libc::ssize_t) -> Result<usize, Error> {
            if n < 0 {
                Err(message(io::Error::last_os_error()))
            } else {
                Ok(n as usize)
            }
        }
        let size = length(unsafe { libc::flistxattr(fd, ptr::null_mut(), 0, 0) })?;
        if size > MAX_METADATA {
            return Err(UNSAFE_METADATA.into());
        }
        let mut attrs = std::collections::BTreeMap::new();
        if size == 0 {
            return Ok(attrs);
        }
        let mut names = vec![0u8; size];
        let n = length(unsafe { libc::flistxattr(fd, names.as_mut_ptr().cast(), size, 0) })?;
        names.truncate(n);
        for name in names.split(|&b| b == 0).filter(|n| !n.is_empty()) {
            let key = CString::new(name).map_err(|e| e.to_string())?;
            let size =
                length(unsafe { libc::fgetxattr(fd, key.as_ptr(), ptr::null_mut(), 0, 0, 0) })?;
            total = total
                .checked_add(size)
                .filter(|&n| n <= MAX_METADATA)
                .ok_or(UNSAFE_METADATA)?;
            let mut data = vec![0u8; size.max(1)];
            let n = length(unsafe {
                libc::fgetxattr(fd, key.as_ptr(), data.as_mut_ptr().cast(), data.len(), 0, 0)
            })?;
            if size != n {
                return Err(UNSAFE_METADATA.into());
            }
            data.truncate(n);
            attrs.insert(name.to_vec(), data);
        }
        Ok(attrs)
    }

    pub fn verify_extended(original: &File, staged: &File) -> Result<(), Error> {
        verify_acl(original, staged)?;
        if attributes(original)? != attributes(staged)? {
            return Err(UNSAFE_METADATA.into());
        }
        Ok(())
    }
}

#[cfg(target_os = "macos")]
use macos::{copy_extended, verify_extended};

// Other Unix systems aren't desktop distribution targets. Avoid promising
// exact metadata preservation where there is no implemented API.
#[cfg(all(unix, not(any(target_os = "linux", target_os = "macos"))))]
fn copy_extended(_original: &File, _staged: &File) -> Result<(), Error> {
    Err(UNSAFE_METADATA.into())
}

#[cfg(all(unix, not(any(target_os = "linux", target_os = "macos"))))]
fn verify_extended(_original: &File, _staged: &File) -> Result<(), Error> {
    Err(UNSAFE_METADATA.into())
}

#[cfg(windows)]
pub(super) mod win {
    use super::*;
    use std::collections::BTreeMap;
    use std::ffi::OsString;
    use std::fs;
    use std::io::Read;
    use std::os::windows::{
        ffi::{OsStrExt, OsStringExt},
        fs::{FileTimesExt, MetadataExt, OpenOptionsExt},
        io::{AsRawHandle, FromRawHandle},
    };
    use std::{ptr, slice};
    use windows_sys::Win32::{
        Foundation::{
            LocalFree, ERROR_ACCESS_DENIED, ERROR_HANDLE_EOF, ERROR_SHARING_VIOLATION, HANDLE,
            INVALID_HANDLE_VALUE,
        },
        Security::{
            Authorization::{
                GetSecurityInfo, SetNamedSecurityInfoW, SetSecurityInfo, SE_FILE_OBJECT,
            },
            *,
        },
        Storage::FileSystem::*,
        System::SystemServices::{FILE_NAMED_STREAMS, FILE_PERSISTENT_ACLS},
    };

    fn wide(path: &Path) -> Vec<u16> {
        path.as_os_str().encode_wide().chain(Some(0)).collect()
    }

    pub(super) fn validate(file: &File) -> Result<(), Error> {
        let mut info = BY_HANDLE_FILE_INFORMATION::default();
        if unsafe { GetFileInformationByHandle(file.as_raw_handle(), &mut info) } == 0 {
            return Err(phase("ファイル識別情報の確認", io::Error::last_os_error()));
        }
        // CopyFile can use different encryption keys, and replacing a reparse
        // point would replace a link rather than save its contents.
        if info.nNumberOfLinks != 1
            || info.dwFileAttributes
                & (FILE_ATTRIBUTE_ENCRYPTED
                    | FILE_ATTRIBUTE_REPARSE_POINT
                    | FILE_ATTRIBUTE_OFFLINE
                    | FILE_ATTRIBUTE_TEMPORARY
                    | FILE_ATTRIBUTE_READONLY)
                != 0
        {
            return Err(UNSAFE_METADATA.into());
        }
        Ok(())
    }

    fn volume_flags(file: &File) -> Result<u32, Error> {
        let mut flags = 0;
        if unsafe {
            GetVolumeInformationByHandleW(
                file.as_raw_handle(),
                ptr::null_mut(),
                0,
                ptr::null_mut(),
                ptr::null_mut(),
                &mut flags,
                ptr::null_mut(),
                0,
            )
        } == 0
        {
            return Err(phase(
                "ファイルシステム機能の確認",
                io::Error::last_os_error(),
            ));
        }
        Ok(flags)
    }

    fn persistent_acl(file: &File) -> Result<bool, Error> {
        Ok(volume_flags(file)? & FILE_PERSISTENT_ACLS != 0)
    }

    fn phase(label: &str, err: io::Error) -> Error {
        format!("{label}: {err}")
    }

    const MAX_COPY_BYTES: i64 = 64 * 1024 * 1024;

    // Verify every stream, not just the unnamed source text. The native copy
    // supports ADS and other file metadata; cap its total work and check that
    // it is still reading the exact destination inode opened by the app.
    fn named_streams(file: &File, path: &Path) -> Result<BTreeMap<OsString, Vec<u8>>, Error> {
        let mut streams = BTreeMap::new();
        if volume_flags(file)? & FILE_NAMED_STREAMS == 0 {
            return Ok(streams);
        }
        let mut data = WIN32_FIND_STREAM_DATA::default();
        let handle = unsafe {
            FindFirstStreamW(
                wide(path).as_ptr(),
                FindStreamInfoStandard,
                (&mut data as *mut WIN32_FIND_STREAM_DATA).cast(),
                0,
            )
        };
        if handle == INVALID_HANDLE_VALUE {
            let err = io::Error::last_os_error();
            if err.raw_os_error() == Some(ERROR_HANDLE_EOF as i32) {
                return Ok(streams);
            }
            return Err(phase("代替データストリームの列挙", err));
        }
        struct Search(HANDLE);
        impl Drop for Search {
            fn drop(&mut self) {
                unsafe {
                    FindClose(self.0);
                }
            }
        }
        let handle = Search(handle);
        let mut total = 0i64;
        loop {
            let end = data
                .cStreamName
                .iter()
                .position(|&c| c == 0)
                .ok_or(UNSAFE_METADATA)?;
            let name = OsString::from_wide(&data.cStreamName[..end]);
            if name != "::$DATA" {
                let size = data.StreamSize;
                total = total
                    .checked_add(size)
                    .filter(|&n| size >= 0 && n <= MAX_COPY_BYTES)
                    .ok_or(UNSAFE_METADATA)?;
                let mut full = path.as_os_str().to_owned();
                full.push(&name);
                let mut bytes = Vec::new();
                File::open(&full)
                    .map_err(|e| phase("代替データストリームを開く", e))?
                    .take(size as u64 + 1)
                    .read_to_end(&mut bytes)
                    .map_err(|e| phase("代替データストリームを読む", e))?;
                if bytes.len() as i64 != size || streams.insert(name, bytes).is_some() {
                    return Err(UNSAFE_METADATA.into());
                }
            }
            if unsafe {
                FindNextStreamW(handle.0, (&mut data as *mut WIN32_FIND_STREAM_DATA).cast())
            } == 0
            {
                let err = io::Error::last_os_error();
                if err.raw_os_error() != Some(ERROR_HANDLE_EOF as i32) {
                    return Err(phase("代替データストリームの列挙", err));
                }
                break;
            }
        }
        Ok(streams)
    }

    struct CopyGuard {
        id: super::super::Identity,
    }

    unsafe extern "system" fn copy_progress(
        total_size: i64,
        transferred: i64,
        stream_size: i64,
        stream_transferred: i64,
        stream: u32,
        _reason: u32,
        source: HANDLE,
        _destination: HANDLE,
        context: *const std::ffi::c_void,
    ) -> u32 {
        if total_size < 0
            || total_size > MAX_COPY_BYTES
            || transferred > MAX_COPY_BYTES
            || stream_size < 0
            || stream_size > MAX_COPY_BYTES
            || stream_transferred > MAX_COPY_BYTES
            || (stream == 1
                && (stream_size > super::super::MAX_SOURCE as i64
                    || stream_transferred > super::super::MAX_SOURCE as i64))
            || source.is_null()
            || source == INVALID_HANDLE_VALUE
        {
            return PROGRESS_CANCEL;
        }
        // Borrow the callback-owned handle; clone before constructing identity
        // because identity normally owns (and closes) its File argument.
        let file = std::mem::ManuallyDrop::new(unsafe { File::from_raw_handle(source) });
        let context = unsafe { &*context.cast::<CopyGuard>() };
        if file
            .try_clone()
            .ok()
            .and_then(|f| super::super::identity(f).ok())
            .as_ref()
            != Some(&context.id)
        {
            return PROGRESS_CANCEL;
        }
        PROGRESS_CONTINUE
    }

    pub(crate) fn verify(
        original: &File,
        staged: &File,
        path: &Path,
        staged_path: &Path,
    ) -> Result<(), Error> {
        validate(original)?;
        let a = original.metadata().map_err(|e| phase("保存先の属性", e))?;
        let b = staged
            .metadata()
            .map_err(|e| phase("一時ファイルの属性", e))?;
        if (a.file_attributes() & !FILE_ATTRIBUTE_NORMAL)
            != (b.file_attributes() & !FILE_ATTRIBUTE_NORMAL)
            || a.creation_time() != b.creation_time()
        {
            return Err(UNSAFE_METADATA.into());
        }
        if persistent_acl(original)?
            && !Security::read(original)?.equivalent(&Security::read(staged)?)
        {
            return Err(UNSAFE_METADATA.into());
        }
        if named_streams(original, path)? != named_streams(staged, staged_path)? {
            return Err(UNSAFE_METADATA.into());
        }
        Ok(())
    }

    // GetSecurityInfo allocates a single descriptor for the owner, primary
    // group, discretionary ACL and integrity label; all pointers into it are
    // owned by this guard and released together.
    pub(crate) struct Security {
        descriptor: PSECURITY_DESCRIPTOR,
        owner: PSID,
        group: PSID,
        dacl: *mut ACL,
        label: *mut ACL,
        control: u16,
    }

    impl Drop for Security {
        fn drop(&mut self) {
            unsafe {
                LocalFree(self.descriptor);
            }
        }
    }

    fn equal_sid(a: PSID, b: PSID) -> bool {
        if a.is_null() || b.is_null() {
            return a == b;
        }
        unsafe { EqualSid(a, b) != 0 }
    }

    // Compare ACEs rather than unused capacity/padding in the ACL allocation.
    fn equal_acl(a: *const ACL, b: *const ACL) -> bool {
        if a.is_null() || b.is_null() {
            return a == b;
        }
        unsafe {
            if (*a).AceCount != (*b).AceCount {
                return false;
            }
            for i in 0..(*a).AceCount {
                let (mut left, mut right) = (ptr::null_mut(), ptr::null_mut());
                if GetAce(a, i.into(), &mut left) == 0 || GetAce(b, i.into(), &mut right) == 0 {
                    return false;
                }
                let l = (*left.cast::<ACE_HEADER>()).AceSize as usize;
                let r = (*right.cast::<ACE_HEADER>()).AceSize as usize;
                if l != r
                    || slice::from_raw_parts(left.cast::<u8>(), l)
                        != slice::from_raw_parts(right.cast::<u8>(), r)
                {
                    return false;
                }
            }
        }
        true
    }

    // NULL and an empty ACL returned by a LABEL_SECURITY_INFORMATION query
    // both mean no explicit integrity ACE. Do not treat that representation
    // difference as a reason to request WRITE_OWNER or label-setting rights.
    // Unlike labels, a NULL DACL and an empty DACL have opposite semantics.
    fn equal_label(a: *const ACL, b: *const ACL) -> bool {
        fn absent(acl: *const ACL) -> bool {
            acl.is_null() || unsafe { (*acl).AceCount == 0 }
        }
        (absent(a) && absent(b)) || equal_acl(a, b)
    }

    #[cfg(test)]
    #[test]
    fn absent_integrity_label_is_not_a_null_dacl() {
        let mut empty = ACL::default();
        assert_ne!(
            unsafe { InitializeAcl(&mut empty, std::mem::size_of::<ACL>() as u32, ACL_REVISION) },
            0
        );
        assert!(equal_label(ptr::null(), &empty));
        // Never make this normalization for discretionary access control.
        assert!(!equal_acl(ptr::null(), &empty));
    }

    impl Security {
        pub(crate) fn read(file: &File) -> Result<Self, Error> {
            let mut security = Self {
                descriptor: ptr::null_mut(),
                owner: ptr::null_mut(),
                group: ptr::null_mut(),
                dacl: ptr::null_mut(),
                label: ptr::null_mut(),
                control: 0,
            };
            let code = unsafe {
                GetSecurityInfo(
                    file.as_raw_handle(),
                    SE_FILE_OBJECT,
                    OWNER_SECURITY_INFORMATION
                        | GROUP_SECURITY_INFORMATION
                        | DACL_SECURITY_INFORMATION
                        | LABEL_SECURITY_INFORMATION,
                    &mut security.owner,
                    &mut security.group,
                    &mut security.dacl,
                    &mut security.label,
                    &mut security.descriptor,
                )
            };
            if code != 0 {
                return Err(phase(
                    "アクセス制御の取得",
                    io::Error::from_raw_os_error(code as i32),
                ));
            }
            let mut revision = 0;
            if unsafe {
                GetSecurityDescriptorControl(
                    security.descriptor,
                    &mut security.control,
                    &mut revision,
                )
            } == 0
            {
                return Err(phase("アクセス制御の保護状態", io::Error::last_os_error()));
            }
            Ok(security)
        }

        pub(crate) fn protected(&self) -> bool {
            self.control & SE_DACL_PROTECTED != 0
        }

        pub(crate) fn equivalent(&self, other: &Self) -> bool {
            equal_sid(self.owner, other.owner)
                && equal_sid(self.group, other.group)
                && equal_acl(self.dacl, other.dacl)
                && self.protected() == other.protected()
                && equal_label(self.label, other.label)
        }

        fn apply(&self, path: &Path, current: &Self, stage: &str) -> Result<(), Error> {
            let owner_changed = !equal_sid(self.owner, current.owner);
            let group_changed = !equal_sid(self.group, current.group);
            let label_changed = !equal_label(self.label, current.label);
            let dacl_changed =
                !equal_acl(self.dacl, current.dacl) || self.protected() != current.protected();
            let open = |access, field: &str| {
                // Acquire the necessary rights on the temporary file before
                // changing ownership or its ACL. READ_CONTROL is available
                // from the already verified readable security descriptor and
                // also permits the API to resolve inherited DACL entries.
                OpenOptions::new()
                    .access_mode(access | READ_CONTROL)
                    .share_mode(FILE_SHARE_READ | FILE_SHARE_WRITE)
                    .open(path)
                    .map_err(|e| phase(&format!("{stage}: {field}の設定用ファイルを開く"), e))
            };
            let owner = if owner_changed || group_changed || label_changed {
                Some(open(WRITE_OWNER, "所有者・グループ・整合性ラベル")?)
            } else {
                None
            };
            let dacl = if dacl_changed {
                Some(open(WRITE_DAC, "DACL")?)
            } else {
                None
            };

            // Set only the changed component and pass a NULL pointer for all
            // other fields. SetSecurityInfo requires the matching flag for a
            // non-NULL owner, group or SACL argument. Providing unrequested
            // components (as before) can demand rights absent for normal users.
            let apply =
                |file: &File, info, sid_owner, sid_group, access_acl, label_acl, field: &str| {
                    let code = unsafe {
                        SetSecurityInfo(
                            file.as_raw_handle(),
                            SE_FILE_OBJECT,
                            info,
                            sid_owner,
                            sid_group,
                            access_acl,
                            label_acl,
                        )
                    };
                    if code != 0 {
                        return Err(phase(
                            &format!("{stage}: {field}を設定"),
                            io::Error::from_raw_os_error(code as i32),
                        ));
                    }
                    Ok(())
                };
            if let Some(file) = &owner {
                if owner_changed {
                    apply(
                        file,
                        OWNER_SECURITY_INFORMATION,
                        self.owner,
                        ptr::null_mut(),
                        ptr::null(),
                        ptr::null(),
                        "所有者",
                    )?;
                }
                if group_changed {
                    apply(
                        file,
                        GROUP_SECURITY_INFORMATION,
                        ptr::null_mut(),
                        self.group,
                        ptr::null(),
                        ptr::null(),
                        "グループ",
                    )?;
                }
                if label_changed {
                    // NULL is only appropriate for fields not being updated.
                    // An empty ACL represents removal of an explicit label.
                    let mut empty = ACL::default();
                    let label = if self.label.is_null() {
                        if unsafe {
                            InitializeAcl(
                                &mut empty,
                                std::mem::size_of::<ACL>() as u32,
                                ACL_REVISION,
                            )
                        } == 0
                        {
                            return Err(phase(
                                &format!("{stage}: 空の整合性ラベルを初期化"),
                                io::Error::last_os_error(),
                            ));
                        }
                        &empty as *const ACL
                    } else {
                        self.label
                    };
                    apply(
                        file,
                        LABEL_SECURITY_INFORMATION,
                        ptr::null_mut(),
                        ptr::null_mut(),
                        ptr::null(),
                        label,
                        "整合性ラベル",
                    )?;
                }
            }

            if let Some(file) = &dacl {
                let info = DACL_SECURITY_INFORMATION
                    | if self.protected() {
                        PROTECTED_DACL_SECURITY_INFORMATION
                    } else {
                        UNPROTECTED_DACL_SECURITY_INFORMATION
                    };
                let code = unsafe {
                    SetSecurityInfo(
                        file.as_raw_handle(),
                        SE_FILE_OBJECT,
                        info,
                        ptr::null_mut(),
                        ptr::null_mut(),
                        self.dacl,
                        ptr::null(),
                    )
                };
                if code != 0 {
                    // The documented file-specific named API can handle
                    // protection/inheritance when the generic handle API
                    // rejects it. Keep the no-delete-share handle alive to
                    // prevent a different file from taking its path, and do
                    // not request backup/restore or SACL privileges.
                    if code != ERROR_ACCESS_DENIED {
                        return Err(phase(
                            &format!("{stage}: DACL を設定 (SetSecurityInfo)"),
                            io::Error::from_raw_os_error(code as i32),
                        ));
                    }
                    let fallback = unsafe {
                        SetNamedSecurityInfoW(
                            wide(path).as_ptr(),
                            SE_FILE_OBJECT,
                            info,
                            ptr::null_mut(),
                            ptr::null_mut(),
                            self.dacl,
                            ptr::null(),
                        )
                    };
                    if fallback != 0 {
                        return Err(format!("{stage}: DACL を設定 (SetSecurityInfo: {code}, SetNamedSecurityInfoW: {})",
                            io::Error::from_raw_os_error(fallback as i32)));
                    }
                }
            }
            Ok(())
        }
    }

    pub(crate) fn stage(
        mut temp: NamedTempFile,
        path: &Path,
        original: Option<&File>,
        source: &str,
    ) -> Result<NamedTempFile, Error> {
        let Some(original) = original else {
            temp.write_all(source.as_bytes()).map_err(message)?;
            temp.as_file().sync_all().map_err(message)?;
            return Ok(temp);
        };
        let meta = original.metadata().map_err(message)?;
        let security = if persistent_acl(original)? {
            Some(Security::read(original)?)
        } else {
            None
        };

        // Apply the original security before any document bytes are placed in
        // the temporary path. CopyFileEx (Rust fs::copy on Windows) preserves
        // named streams and supported file attributes; it does not guarantee
        // the original DACL/owner, so verify them again after staging.
        if let Some(security) = &security {
            security.apply(temp.path(), &Security::read(temp.as_file())?, "コピー前")?;
            if !security.equivalent(&Security::read(temp.as_file())?) {
                return Err(UNSAFE_METADATA.into());
            }
        }
        let (file, temp_path) = temp.into_parts();
        drop(file);
        let copy = CopyGuard {
            id: super::super::identity(
                original
                    .try_clone()
                    .map_err(|e| phase("元ファイルの識別情報", e))?,
            )?,
        };
        if meta.len() > super::super::MAX_SOURCE
            || named_streams(original, path)?
                .values()
                .map(|v| v.len() as u64)
                .sum::<u64>()
                > MAX_COPY_BYTES as u64 - meta.len()
        {
            return Err(UNSAFE_METADATA.into());
        }
        if unsafe {
            CopyFileExW(
                wide(path).as_ptr(),
                wide(&temp_path).as_ptr(),
                Some(copy_progress),
                (&copy as *const CopyGuard).cast(),
                ptr::null_mut(),
                0,
            )
        } == 0
        {
            return Err(phase(
                "一時ファイルへの属性付きコピー",
                io::Error::last_os_error(),
            ));
        }
        let mut file = OpenOptions::new()
            .read(true)
            .write(true)
            .open(&temp_path)
            .map_err(|e| phase("コピー済み一時ファイルを開く", e))?;
        // Rewrite only the unnamed data stream, leaving the other streams
        // intact. Copying and changing a staging file cannot damage the old
        // contents if a subsequent operation fails.
        file.set_len(0)
            .map_err(|e| phase("一時ファイルの内容を切り詰める", e))?;
        file.write_all(source.as_bytes())
            .map_err(|e| phase("一時ファイルへ書き込む", e))?;
        file.set_times(
            fs::FileTimes::new()
                .set_created(meta.created().map_err(|e| phase("作成日時を取得", e))?),
        )
        .map_err(|e| phase("作成日時を設定", e))?;
        let attributes = meta.file_attributes();
        let settable = attributes
            & (FILE_ATTRIBUTE_HIDDEN
                | FILE_ATTRIBUTE_SYSTEM
                | FILE_ATTRIBUTE_NOT_CONTENT_INDEXED
                | FILE_ATTRIBUTE_ARCHIVE);
        let attr = if settable == 0 {
            FILE_ATTRIBUTE_NORMAL
        } else {
            settable
        };
        if unsafe { SetFileAttributesW(wide(&temp_path).as_ptr(), attr) } == 0 {
            return Err(phase(
                "一時ファイルの属性を設定",
                io::Error::last_os_error(),
            ));
        }
        let result = file.metadata().map_err(message)?;
        // Reject copy mechanisms that could not preserve a meaningful file
        // attribute (such as compression). NORMAL is only an absence marker.
        if (attributes & !FILE_ATTRIBUTE_NORMAL)
            != (result.file_attributes() & !FILE_ATTRIBUTE_NORMAL)
        {
            return Err(UNSAFE_METADATA.into());
        }
        if let Some(security) = security {
            security.apply(&temp_path, &Security::read(&file)?, "コピー後")?;
            if !security.equivalent(&Security::read(&file)?) {
                return Err(UNSAFE_METADATA.into());
            }
        }
        file.sync_all()
            .map_err(|e| phase("一時ファイルの書き込みを確定", e))?;
        Ok(NamedTempFile::from_parts(file, temp_path))
    }

    pub(crate) fn replace(temp: NamedTempFile, path: &Path) -> Result<File, Error> {
        // tempfile's Windows persist explicitly resets *all* attributes to
        // NORMAL. Use the same-volume atomic rename directly instead. Unlike
        // ReplaceFileW, there is no fallible metadata merge after moving the
        // original to a backup name.
        let (file, mut temp_path) = temp.into_parts();
        if unsafe {
            MoveFileExW(
                wide(&temp_path).as_ptr(),
                wide(path).as_ptr(),
                MOVEFILE_REPLACE_EXISTING,
            )
        } == 0
        {
            let err = io::Error::last_os_error();
            if !matches!(err.raw_os_error(), Some(v) if v == ERROR_ACCESS_DENIED as i32 || v == ERROR_SHARING_VIOLATION as i32)
            {
                return Err(phase("ファイルの置換 (MoveFileExW)", err));
            }
            // Modern Windows permits POSIX-style replacement even when
            // compatible handles are open. Do not ignore read-only attributes
            // or modify the old file's flags in place.
            let rename = OpenOptions::new()
                .access_mode(DELETE)
                .open(&temp_path)
                .map_err(|e| phase("ファイルの置換 (DELETE handle)", e))?;
            let path = std::path::absolute(path).map_err(|e| phase("保存先の絶対パス", e))?;
            let name = wide(&path);
            let offset = std::mem::offset_of!(FILE_RENAME_INFO, FileName);
            let size = offset + name.len() * 2;
            let mut buffer = vec![0usize; size.div_ceil(std::mem::size_of::<usize>())];
            let info = buffer.as_mut_ptr().cast::<FILE_RENAME_INFO>();
            unsafe {
                (*info).Anonymous.Flags = 0x1 | 0x2; // REPLACE_IF_EXISTS | POSIX_SEMANTICS
                (*info).RootDirectory = ptr::null_mut();
                (*info).FileNameLength = ((name.len() - 1) * 2) as u32;
                ptr::copy_nonoverlapping(name.as_ptr(), (*info).FileName.as_mut_ptr(), name.len());
                if SetFileInformationByHandle(
                    rename.as_raw_handle(),
                    FileRenameInfoEx,
                    info.cast(),
                    size as u32,
                ) == 0
                {
                    return Err(phase(
                        "ファイルの置換 (FileRenameInfoEx)",
                        io::Error::last_os_error(),
                    ));
                }
            }
        }
        temp_path.disable_cleanup(true);
        Ok(file)
    }
}

#[cfg(windows)]
use win::validate;
#[cfg(windows)]
pub(super) use win::{replace, stage, verify};
