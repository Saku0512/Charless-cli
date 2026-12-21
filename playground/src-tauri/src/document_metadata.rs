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
        use windows_sys::Win32::Storage::FileSystem::FILE_FLAG_OPEN_REPARSE_POINT;
        options.custom_flags(FILE_FLAG_OPEN_REPARSE_POINT);
    }
    let file = options.open(path).map_err(message)?;
    if !file.metadata().map_err(message)?.is_file() {
        return Err(UNSAFE_METADATA.into());
    }
    validate(&file)?;
    Ok(file)
}

#[cfg(unix)]
fn validate(file: &File) -> Result<(), Error> {
    use std::os::unix::fs::MetadataExt;
    let meta = file.metadata().map_err(message)?;
    // Replacing a multiply linked inode would silently leave the other
    // names pointing at stale contents. Never copy set-id bits onto new data.
    if meta.nlink() != 1 || meta.mode() & 0o6000 != 0 {
        return Err(UNSAFE_METADATA.into());
    }
    Ok(())
}

#[cfg(unix)]
pub(super) fn stage(
    mut temp: NamedTempFile,
    _path: &Path,
    original: Option<&File>,
    source: &str,
) -> Result<NamedTempFile, Error> {
    if let Some(original) = original {
        #[cfg(target_os = "linux")]
        linux::copy_inode_flags(original, temp.as_file())?;
        #[cfg(target_os = "macos")]
        macos::copy_acl(original, temp.as_file())?;
    }
    temp.write_all(source.as_bytes()).map_err(message)?;
    if let Some(original) = original {
        use std::os::unix::{fs::MetadataExt, io::AsRawFd};
        let meta = original.metadata().map_err(message)?;
        let staged = temp.as_file();
        copy_extended(original, staged)?;
        let current = staged.metadata().map_err(message)?;
        if meta.uid() != current.uid() || meta.gid() != current.gid() {
            // Do not change ownership to the app owner or group by accident.
            // fchown may legitimately be denied; never request privileges.
            if unsafe { libc::fchown(staged.as_raw_fd(), meta.uid(), meta.gid()) } != 0 {
                return Err(message(io::Error::last_os_error()));
            }
        }
        staged
            .set_permissions(meta.permissions())
            .map_err(message)?;
        let result = staged.metadata().map_err(message)?;
        if meta.uid() != result.uid() || meta.gid() != result.gid() || meta.mode() != result.mode()
        {
            return Err(UNSAFE_METADATA.into());
        }
        verify_extended(original, staged)?;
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
    pub fn copy_inode_flags(original: &File, staged: &File) -> Result<(), Error> {
        const USER_FLAGS: libc::c_int = 0x40 | 0x80 | 0x08; // nodump, noatime, sync
        fn read(file: &File) -> Result<Option<libc::c_int>, Error> {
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
        let (original_flags, current) = match (read(original)?, read(staged)?) {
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
        if read(staged)?.map(|flags| flags & USER_FLAGS) != Some(original_flags & USER_FLAGS) {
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
        verify_extended(original, staged)
    }

    pub fn copy_extended(original: &File, staged: &File) -> Result<(), Error> {
        // Use the native fd-based API for xattrs, Finder information and
        // resource forks, without copying the data or old modification times.
        native_copy(original, staged, libc::COPYFILE_XATTR)
    }

    pub fn verify_extended(original: &File, staged: &File) -> Result<(), Error> {
        if acl_bytes(original)? != acl_bytes(staged)? {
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
    use std::fs;
    use std::os::windows::{
        ffi::OsStrExt,
        fs::{FileTimesExt, MetadataExt, OpenOptionsExt},
        io::AsRawHandle,
    };
    use std::{ptr, slice};
    use windows_sys::Win32::{
        Foundation::LocalFree,
        Security::{
            Authorization::{GetSecurityInfo, SetSecurityInfo, SE_FILE_OBJECT},
            *,
        },
        Storage::FileSystem::*,
        System::SystemServices::FILE_PERSISTENT_ACLS,
    };

    fn wide(path: &Path) -> Vec<u16> {
        path.as_os_str().encode_wide().chain(Some(0)).collect()
    }

    pub(super) fn validate(file: &File) -> Result<(), Error> {
        let mut info = BY_HANDLE_FILE_INFORMATION::default();
        if unsafe { GetFileInformationByHandle(file.as_raw_handle(), &mut info) } == 0 {
            return Err(message(io::Error::last_os_error()));
        }
        // CopyFile can use different encryption keys, and replacing a reparse
        // point would replace a link rather than save its contents.
        if info.nNumberOfLinks != 1
            || info.dwFileAttributes
                & (FILE_ATTRIBUTE_ENCRYPTED
                    | FILE_ATTRIBUTE_REPARSE_POINT
                    | FILE_ATTRIBUTE_OFFLINE
                    | FILE_ATTRIBUTE_TEMPORARY)
                != 0
        {
            return Err(UNSAFE_METADATA.into());
        }
        Ok(())
    }

    fn persistent_acl(file: &File) -> Result<bool, Error> {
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
            return Err(message(io::Error::last_os_error()));
        }
        Ok(flags & FILE_PERSISTENT_ACLS != 0)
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
                return Err(message(io::Error::from_raw_os_error(code as i32)));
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
                return Err(message(io::Error::last_os_error()));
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
                && equal_acl(self.label, other.label)
        }

        fn apply(&self, path: &Path, current: &Self) -> Result<(), Error> {
            let mut info = 0;
            let mut access = 0;
            if !equal_sid(self.owner, current.owner) {
                info |= OWNER_SECURITY_INFORMATION;
                access |= WRITE_OWNER;
            }
            if !equal_sid(self.group, current.group) {
                info |= GROUP_SECURITY_INFORMATION;
                access |= WRITE_OWNER;
            }
            if !equal_acl(self.dacl, current.dacl) || self.protected() != current.protected() {
                info |= DACL_SECURITY_INFORMATION
                    | if self.protected() {
                        PROTECTED_DACL_SECURITY_INFORMATION
                    } else {
                        UNPROTECTED_DACL_SECURITY_INFORMATION
                    };
                access |= WRITE_DAC;
            }
            if !equal_acl(self.label, current.label) {
                info |= LABEL_SECURITY_INFORMATION;
                access |= WRITE_OWNER;
            }
            if info == 0 {
                return Ok(());
            }
            // Request only the rights needed on the *staged* file. Do not
            // enable privileges to modify owner, ACL or integrity labels.
            let file = OpenOptions::new()
                .access_mode(access)
                .open(path)
                .map_err(message)?;
            let code = unsafe {
                SetSecurityInfo(
                    file.as_raw_handle(),
                    SE_FILE_OBJECT,
                    info,
                    self.owner,
                    self.group,
                    self.dacl,
                    self.label,
                )
            };
            if code != 0 {
                return Err(message(io::Error::from_raw_os_error(code as i32)));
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
            security.apply(temp.path(), &Security::read(temp.as_file())?)?;
            if !security.equivalent(&Security::read(temp.as_file())?) {
                return Err(UNSAFE_METADATA.into());
            }
        }
        let (file, temp_path) = temp.into_parts();
        drop(file);
        fs::copy(path, &temp_path).map_err(message)?;
        let mut file = OpenOptions::new()
            .read(true)
            .write(true)
            .open(&temp_path)
            .map_err(message)?;
        // Rewrite only the unnamed data stream, leaving the other streams
        // intact. Copying and changing a staging file cannot damage the old
        // contents if a subsequent operation fails.
        file.set_len(0).map_err(message)?;
        file.write_all(source.as_bytes()).map_err(message)?;
        file.set_times(fs::FileTimes::new().set_created(meta.created().map_err(message)?))
            .map_err(message)?;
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
            return Err(message(io::Error::last_os_error()));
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
            security.apply(&temp_path, &Security::read(&file)?)?;
            if !security.equivalent(&Security::read(&file)?) {
                return Err(UNSAFE_METADATA.into());
            }
        }
        file.sync_all().map_err(message)?;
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
            return Err(message(io::Error::last_os_error()));
        }
        temp_path.disable_cleanup(true);
        Ok(file)
    }
}

#[cfg(windows)]
use win::validate;
#[cfg(windows)]
pub(super) use win::{replace, stage};
