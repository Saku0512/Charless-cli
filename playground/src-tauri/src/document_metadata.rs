// Metadata is prepared and validated on the staged file before replacement.
// If copying it fails, the original destination is not changed.
use std::fs::{File, OpenOptions};
use std::io::{self, Write};
use std::path::Path;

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

// No symlink/reparse-point traversal at the staged leaf. This read-only
// check must also work with a Windows staging handle that denies data and
// delete sharing and already has DELETE access for the final handle-based
// rename. Metadata-only access is independent of data sharing.
#[cfg(windows)]
pub(super) fn open_staged_name(staged: &StagedFile) -> Result<File, Error> {
    staged.verify_revision()?;
    use std::os::windows::fs::OpenOptionsExt;
    use windows_sys::Win32::Storage::FileSystem::{
        FILE_FLAG_OPEN_REPARSE_POINT, FILE_READ_ATTRIBUTES, FILE_SHARE_DELETE, FILE_SHARE_READ,
        FILE_SHARE_WRITE,
    };
    let file = OpenOptions::new()
        .access_mode(FILE_READ_ATTRIBUTES)
        .share_mode(FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE)
        .custom_flags(FILE_FLAG_OPEN_REPARSE_POINT)
        .open(staged.path())
        .map_err(message)?;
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
mod unix_staging {
    use super::*;
    use std::ffi::{CStr, CString};
    use std::fs::{Metadata, Permissions};
    use std::os::fd::{AsRawFd, FromRawFd};
    use std::os::unix::{
        ffi::OsStrExt,
        fs::{MetadataExt, OpenOptionsExt, PermissionsExt},
    };
    use std::path::PathBuf;
    use std::sync::Arc;

    const LEAF: &CStr = c"stage";

    fn filename(path: &Path) -> Result<CString, Error> {
        CString::new(path.file_name().ok_or(UNSAFE_METADATA)?.as_bytes())
            .map_err(|_| UNSAFE_METADATA.into())
    }

    fn open_at(
        dir: &File,
        name: &CStr,
        flags: libc::c_int,
        mode: libc::mode_t,
    ) -> io::Result<File> {
        let fd = unsafe {
            libc::openat(
                dir.as_raw_fd(),
                name.as_ptr(),
                flags | libc::O_CLOEXEC | libc::O_NOFOLLOW,
                // mode_t is u16 on Darwin; C varargs promote it to int.
                mode as libc::c_int,
            )
        };
        if fd < 0 {
            Err(io::Error::last_os_error())
        } else {
            Ok(unsafe { File::from_raw_fd(fd) })
        }
    }

    fn directory(path: &Path) -> io::Result<File> {
        OpenOptions::new()
            .read(true)
            .custom_flags(libc::O_DIRECTORY)
            .open(path)
    }

    fn same(a: &Metadata, b: &Metadata) -> bool {
        a.dev() == b.dev() && a.ino() == b.ino()
    }

    // Match the held inode with a name in the held parent, without following
    // links. Cleanup must not recursively traverse a substituted directory.
    fn named(dir: &File, name: &CStr, held: &File) -> bool {
        let Ok(meta) = held.metadata() else {
            return false;
        };
        let mut stat = std::mem::MaybeUninit::<libc::stat>::uninit();
        if unsafe {
            libc::fstatat(
                dir.as_raw_fd(),
                name.as_ptr(),
                stat.as_mut_ptr(),
                libc::AT_SYMLINK_NOFOLLOW,
            )
        } != 0
        {
            return false;
        }
        let stat = unsafe { stat.assume_init() };
        stat.st_dev as u64 == meta.dev() && stat.st_ino as u64 == meta.ino()
    }

    pub(crate) struct PrivateDirectory {
        file: File,
        parent: File,
        parent_path: PathBuf,
        name: CString,
        path: PathBuf,
    }

    impl PrivateDirectory {
        pub(crate) fn verify_path(&self) -> Result<(), Error> {
            let meta = self.file.metadata().map_err(message)?;
            if !meta.is_dir()
                || meta.uid() != unsafe { libc::geteuid() }
                || meta.mode() & 0o777 != 0o700
                || !named(&self.parent, &self.name, &self.file)
                || !same(
                    &self.parent.metadata().map_err(message)?,
                    &directory(&self.parent_path)
                        .map_err(message)?
                        .metadata()
                        .map_err(message)?,
                )
            {
                return Err(UNSAFE_METADATA.into());
            }
            #[cfg(target_os = "macos")]
            macos::verify_private_directory(&self.file)?;
            Ok(())
        }
    }

    impl Drop for PrivateDirectory {
        fn drop(&mut self) {
            // The parent can permit directory renames. Remove only the empty,
            // still-matching directory; never walk a possibly foreign tree.
            if named(&self.parent, &self.name, &self.file) {
                unsafe {
                    libc::unlinkat(
                        self.parent.as_raw_fd(),
                        self.name.as_ptr(),
                        libc::AT_REMOVEDIR,
                    );
                }
            }
        }
    }

    pub(crate) fn private_directory(parent: &Path) -> Result<Arc<PrivateDirectory>, Error> {
        let parent_path = std::path::absolute(if parent.as_os_str().is_empty() {
            Path::new(".")
        } else {
            parent
        })
        .map_err(message)?;
        let parent = directory(&parent_path).map_err(message)?;
        // Use tempfile only as a random-name generator with cleanup disabled.
        // All directory/file operations, including publication and cleanup,
        // are relative to the held descriptors, not to this generated path.
        let created = tempfile::Builder::new()
            .prefix(".charless-")
            .disable_cleanup(true)
            .make_in(&parent_path, |path| {
                let name = filename(path).map_err(io::Error::other)?;
                if unsafe { libc::mkdirat(parent.as_raw_fd(), name.as_ptr(), 0o700) } != 0 {
                    return Err(io::Error::last_os_error());
                }
                // If this open fails, don't remove an unverified name.
                open_at(&parent, &name, libc::O_RDONLY | libc::O_DIRECTORY, 0)
            })
            .map_err(message)?;
        let (file, path) = created.into_parts();
        let private = Arc::new(PrivateDirectory {
            file,
            parent,
            name: filename(&path)?,
            path: path.to_path_buf(),
            parent_path,
        });
        private.verify_path()?;
        Ok(private)
    }

    pub(crate) struct StagedFile {
        file: Option<File>,
        private: Arc<PrivateDirectory>,
        path: PathBuf,
        revision: Option<Revision>,
        fresh: bool,
    }

    impl StagedFile {
        pub(crate) fn as_file(&self) -> &File {
            self.file.as_ref().expect("stage handle")
        }

        pub(crate) fn path(&self) -> &Path {
            &self.path
        }

        fn verify_revision(&self) -> Result<(), Error> {
            let file = self.as_file();
            if Some(revision(file)?) != self.revision || !named(&self.private.file, LEAF, file) {
                return Err(UNSAFE_METADATA.into());
            }
            if self.fresh {
                let meta = file.metadata().map_err(message)?;
                if meta.mode() & 0o7777 != 0o600 || meta.uid() != unsafe { libc::geteuid() } {
                    return Err(UNSAFE_METADATA.into());
                }
                #[cfg(target_os = "macos")]
                macos::verify_private_directory(file)?;
            }
            Ok(())
        }

        fn cleanup(&self) {
            if let Some(file) = &self.file {
                // Even a same-user substitution must not cause us to delete
                // someone else's file in the staging location.
                if named(&self.private.file, LEAF, file) {
                    unsafe {
                        libc::unlinkat(self.private.file.as_raw_fd(), LEAF.as_ptr(), 0);
                    }
                }
            }
        }
    }

    impl Drop for StagedFile {
        fn drop(&mut self) {
            self.cleanup();
        }
    }

    pub(crate) fn open_staged_name(staged: &StagedFile) -> Result<File, Error> {
        staged.private.verify_path()?;
        staged.verify_revision()?;
        let file = open_at(
            &staged.private.file,
            LEAF,
            libc::O_RDONLY | libc::O_NONBLOCK,
            0,
        )
        .map_err(message)?;
        if !file.metadata().map_err(message)?.is_file() {
            return Err(UNSAFE_METADATA.into());
        }
        validate(&file)?;
        Ok(file)
    }

    pub(crate) fn stage(
        private: &Arc<PrivateDirectory>,
        path: &Path,
        original: Option<&File>,
        source: &str,
    ) -> Result<StagedFile, Error> {
        private.verify_path()?;
        let file = open_at(
            &private.file,
            LEAF,
            libc::O_RDWR | libc::O_CREAT | libc::O_EXCL,
            0o600,
        )
        .map_err(message)?;
        let mut temp = StagedFile {
            file: Some(file),
            path: private.path.join("stage"),
            private: private.clone(),
            revision: None,
            fresh: original.is_none(),
        };
        let staged = temp.as_file();
        // Start with exact owner-only mode (even under inherited defaults).
        staged
            .set_permissions(Permissions::from_mode(0o600))
            .map_err(message)?;
        if let Some(original) = original {
            let meta = original.metadata().map_err(message)?;
            let current = staged.metadata().map_err(message)?;
            // Owner/group must be correct before an ACL grants access. The
            // held private directory prevents traversal during staging.
            if meta.uid() != current.uid() || meta.gid() != current.gid() {
                if unsafe { libc::fchown(staged.as_raw_fd(), meta.uid(), meta.gid()) } != 0 {
                    return Err(message(io::Error::last_os_error()));
                }
            }
            #[cfg(target_os = "linux")]
            linux::copy_inode_flags(original, staged)?;
            #[cfg(target_os = "macos")]
            macos::copy_acl(original, staged)?;
        } else {
            let meta = staged.metadata().map_err(message)?;
            if meta.uid() != unsafe { libc::geteuid() } || meta.mode() & 0o7777 != 0o600 {
                return Err(UNSAFE_METADATA.into());
            }
            #[cfg(target_os = "macos")]
            macos::verify_private_directory(staged)?;
        }
        let mut writer = staged;
        writer.write_all(source.as_bytes()).map_err(message)?;
        if let Some(original) = original {
            let meta = original.metadata().map_err(message)?;
            copy_extended(original, staged)?;
            staged
                .set_permissions(meta.permissions())
                .map_err(message)?;
            verify(original, staged, path, temp.path())?;
        }
        // Record the intended inode revision *before* flushing. An unrelated
        // chmod, ACL/xattr edit, or write during fsync is not a new baseline.
        temp.revision = Some(revision(staged)?);
        temp.as_file().sync_all().map_err(message)?;
        temp.verify_revision()?;
        Ok(temp)
    }

    // Atomic no-replace rename on the supported platforms, with a hardlink
    // fallback for filesystems lacking an exclusive rename operation. The
    // fallback publishes only if the destination name is absent.
    fn rename_new(dir: &File, parent: &File, name: &CStr) -> io::Result<()> {
        let a = dir.as_raw_fd();
        let b = parent.as_raw_fd();
        #[cfg(target_os = "linux")]
        let result = unsafe {
            libc::syscall(
                libc::SYS_renameat2,
                a,
                LEAF.as_ptr(),
                b,
                name.as_ptr(),
                libc::RENAME_NOREPLACE,
            )
        };
        #[cfg(target_os = "macos")]
        let result =
            unsafe { libc::renameatx_np(a, LEAF.as_ptr(), b, name.as_ptr(), libc::RENAME_EXCL) };
        #[cfg(not(any(target_os = "linux", target_os = "macos")))]
        let result = -1;
        if result == 0 {
            return Ok(());
        }
        #[cfg(any(target_os = "linux", target_os = "macos"))]
        {
            let error = io::Error::last_os_error();
            let unsupported = matches!(
                error.raw_os_error(),
                Some(libc::ENOSYS | libc::EINVAL | libc::EOPNOTSUPP)
            );
            #[cfg(target_os = "macos")]
            let unsupported = unsupported || error.raw_os_error() == Some(libc::ENOTSUP);
            if !unsupported {
                return Err(error);
            }
        }
        if unsafe { libc::linkat(a, LEAF.as_ptr(), b, name.as_ptr(), 0) } != 0 {
            return Err(io::Error::last_os_error());
        }
        Ok(())
    }

    pub(crate) fn replace(mut temp: StagedFile, path: &Path, exists: bool) -> Result<File, Error> {
        let name = filename(path)?;
        temp.private.verify_path()?;
        temp.verify_revision()?;
        let dir = &temp.private.file;
        let parent = &temp.private.parent;
        if exists {
            if unsafe {
                libc::renameat(
                    dir.as_raw_fd(),
                    LEAF.as_ptr(),
                    parent.as_raw_fd(),
                    name.as_ptr(),
                )
            } != 0
            {
                return Err(message(io::Error::last_os_error()));
            }
        } else {
            rename_new(dir, parent, &name).map_err(message)?;
        }
        // If publishing used linkat, remove the extra name in the owned dir;
        // rename already consumed the old name. Never clean up by path.
        temp.cleanup();
        Ok(temp.file.take().expect("stage handle"))
    }
}

#[cfg(unix)]
pub(super) use unix_staging::{open_staged_name, private_directory, replace, stage, StagedFile};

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
        io::{AsRawHandle, FromRawHandle, OwnedHandle},
    };
    use std::path::PathBuf;
    use std::{ptr, slice};
    use windows_sys::Win32::{
        Foundation::{
            LocalFree, RtlNtStatusToDosError, ERROR_ACCESS_DENIED, ERROR_HANDLE_EOF,
            ERROR_SHARING_VIOLATION, HANDLE, INVALID_HANDLE_VALUE, OBJ_CASE_INSENSITIVE,
            UNICODE_STRING,
        },
        Security::{
            Authorization::{
                ConvertSidToStringSidW, ConvertStringSecurityDescriptorToSecurityDescriptorW,
                GetSecurityInfo, SetSecurityInfo, SDDL_REVISION_1, SE_FILE_OBJECT,
            },
            *,
        },
        Storage::FileSystem::*,
        System::{
            SystemServices::{FILE_NAMED_STREAMS, FILE_PERSISTENT_ACLS},
            Threading::{GetCurrentProcess, OpenProcessToken},
            IO::IO_STATUS_BLOCK,
        },
    };

    use windows_sys::Wdk::{
        Foundation::OBJECT_ATTRIBUTES,
        Storage::FileSystem::{
            NtCreateFile, NtSetSecurityObject, FILE_CREATE, FILE_DIRECTORY_FILE,
            FILE_SYNCHRONOUS_IO_NONALERT,
        },
    };

    fn wide(path: &Path) -> Vec<u16> {
        path.as_os_str().encode_wide().chain(Some(0)).collect()
    }

    struct PrivateDescriptor(PSECURITY_DESCRIPTOR);

    impl Drop for PrivateDescriptor {
        fn drop(&mut self) {
            unsafe {
                LocalFree(self.0);
            }
        }
    }

    impl PrivateDescriptor {
        fn dacl(&self) -> Result<*mut ACL, Error> {
            let (mut present, mut defaulted, mut acl) = (0, 0, ptr::null_mut());
            if unsafe { GetSecurityDescriptorDacl(self.0, &mut present, &mut acl, &mut defaulted) }
                == 0
                || present == 0
                || acl.is_null()
            {
                return Err(unsafe_metadata("private descriptor DACL"));
            }
            Ok(acl)
        }

        fn owner(&self) -> Result<PSID, Error> {
            let (mut owner, mut defaulted) = (ptr::null_mut(), 0);
            if unsafe { GetSecurityDescriptorOwner(self.0, &mut owner, &mut defaulted) } == 0
                || owner.is_null()
            {
                return Err(unsafe_metadata("private descriptor owner"));
            }
            Ok(owner)
        }
    }

    fn private_descriptor(directory: bool) -> Result<PrivateDescriptor, Error> {
        let mut raw = ptr::null_mut();
        if unsafe { OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &mut raw) } == 0 {
            return Err(phase("現在のユーザーの取得", io::Error::last_os_error()));
        }
        let token = unsafe { OwnedHandle::from_raw_handle(raw) };
        let mut size = 0;
        unsafe {
            GetTokenInformation(
                token.as_raw_handle(),
                TokenUser,
                ptr::null_mut(),
                0,
                &mut size,
            )
        };
        if size == 0 {
            return Err(phase("ユーザー SID の取得", io::Error::last_os_error()));
        }
        let mut data = vec![0usize; (size as usize).div_ceil(std::mem::size_of::<usize>())];
        if unsafe {
            GetTokenInformation(
                token.as_raw_handle(),
                TokenUser,
                data.as_mut_ptr().cast(),
                size,
                &mut size,
            )
        } == 0
        {
            return Err(phase("ユーザー SID の取得", io::Error::last_os_error()));
        }
        let sid = unsafe { (*data.as_ptr().cast::<TOKEN_USER>()).User.Sid };
        let mut raw_sid = ptr::null_mut();
        if unsafe { ConvertSidToStringSidW(sid, &mut raw_sid) } == 0 {
            return Err(phase("ユーザー SID の文字列化", io::Error::last_os_error()));
        }
        // ConvertSidToStringSidW allocates a NUL-terminated SID string.
        let sid = unsafe {
            let mut len = 0;
            while *raw_sid.add(len) != 0 {
                len += 1;
            }
            let sid = String::from_utf16_lossy(slice::from_raw_parts(raw_sid, len));
            LocalFree(raw_sid.cast());
            sid
        };
        // Protected, explicit DACL. Only the current token user receives file
        // access. The directory ACE also applies to children, explicitly
        // excluding inherited sharing ACEs from the destination parent.
        let inheritance = if directory { "OICI" } else { "" };
        let sddl = format!("O:{sid}D:P(A;{inheritance};FA;;;{sid})");
        let sddl: Vec<u16> = sddl.encode_utf16().chain(Some(0)).collect();
        let mut descriptor = PrivateDescriptor(ptr::null_mut());
        if unsafe {
            ConvertStringSecurityDescriptorToSecurityDescriptorW(
                sddl.as_ptr(),
                SDDL_REVISION_1,
                &mut descriptor.0,
                ptr::null_mut(),
            )
        } == 0
        {
            return Err(phase(
                "一時保存のアクセス制御を作成",
                io::Error::last_os_error(),
            ));
        }
        Ok(descriptor)
    }

    fn path_from_handle(file: &File) -> Result<PathBuf, Error> {
        let size =
            unsafe { GetFinalPathNameByHandleW(file.as_raw_handle(), ptr::null_mut(), 0, 0) };
        if size == 0 {
            return Err(phase("一時ディレクトリのパス", io::Error::last_os_error()));
        }
        let mut name = vec![0u16; size as usize + 1];
        let len = unsafe {
            GetFinalPathNameByHandleW(
                file.as_raw_handle(),
                name.as_mut_ptr(),
                name.len() as u32,
                0,
            )
        };
        if len == 0 || len as usize >= name.len() {
            return Err(phase("一時ディレクトリのパス", io::Error::last_os_error()));
        }
        Ok(PathBuf::from(OsString::from_wide(&name[..len as usize])))
    }

    fn mark_delete(file: &File) {
        let info = FILE_DISPOSITION_INFO { DeleteFile: true };
        unsafe {
            SetFileInformationByHandle(
                file.as_raw_handle(),
                FileDispositionInfo,
                (&info as *const FILE_DISPOSITION_INFO).cast(),
                std::mem::size_of::<FILE_DISPOSITION_INFO>() as u32,
            );
        }
    }

    // This guards against a different ordinary Windows principal with write
    // or FILE_DELETE_CHILD access to the destination parent. It is not a
    // security boundary against the same Windows user, administrators or
    // processes with backup/restore privileges.
    pub(crate) struct PrivateDirectory {
        file: File,
        path: PathBuf,
        _parent: File,
        descriptor: PrivateDescriptor,
    }

    impl Drop for PrivateDirectory {
        fn drop(&mut self) {
            // Dispose of the owned directory by handle, never a possibly
            // unrelated name. Failure may leave an empty/restricted directory.
            mark_delete(&self.file);
        }
    }

    impl PrivateDirectory {
        fn path(&self) -> &Path {
            &self.path
        }

        pub(crate) fn verify_path(&self) -> Result<(), Error> {
            let named = OpenOptions::new()
                .access_mode(FILE_READ_ATTRIBUTES | READ_CONTROL)
                .custom_flags(FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT)
                .share_mode(FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE)
                .open(&self.path)
                .map_err(message)?;
            if !named.metadata().map_err(message)?.is_dir()
                || named.metadata().map_err(message)?.file_attributes()
                    & FILE_ATTRIBUTE_REPARSE_POINT
                    != 0
                || super::super::identity(named)?
                    != super::super::identity(self.file.try_clone().map_err(message)?)?
            {
                return Err(unsafe_metadata("private directory path identity"));
            }
            let security = Security::read(&self.file)?;
            if !security.protected()
                || !equal_sid(security.owner, self.descriptor.owner()?)
                || !equal_acl(security.dacl, self.descriptor.dacl()?)
            {
                return Err(unsafe_metadata("private directory ACL/owner"));
            }
            Ok(())
        }

        fn verify_child(&self, file: &File) -> Result<(), Error> {
            let security = Security::read(file)?;
            // Windows can bypass directory traversal checks. Validate the
            // child's ACL itself: exactly one allow ACE for this user.
            let acl = security.dacl;
            if acl.is_null() || unsafe { (*acl).AceCount } != 1 {
                let count = if acl.is_null() {
                    0
                } else {
                    unsafe { (*acl).AceCount }
                };
                return Err(unsafe_metadata(&format!(
                    "private child DACL (ACE count {count})"
                )));
            }
            let mut ace = ptr::null_mut();
            if unsafe { GetAce(acl, 0, &mut ace) } == 0 {
                return Err(unsafe_metadata("private child DACL ACE query"));
            }
            let ace = unsafe { &*ace.cast::<ACCESS_ALLOWED_ACE>() };
            if ace.Header.AceType != 0
                || ace.Mask != FILE_ALL_ACCESS
                || !equal_sid(
                    (&ace.SidStart as *const u32).cast_mut().cast(),
                    self.descriptor.owner()?,
                )
            {
                return Err(unsafe_metadata(&format!(
                    "private child DACL ACE type={} mask={:#x}",
                    ace.Header.AceType, ace.Mask
                )));
            }
            Ok(())
        }
    }

    pub(crate) fn private_directory(parent: &Path) -> Result<PrivateDirectory, Error> {
        let parent = OpenOptions::new()
            .access_mode(
                FILE_LIST_DIRECTORY
                    | FILE_ADD_SUBDIRECTORY
                    | FILE_TRAVERSE
                    | READ_CONTROL
                    | SYNCHRONIZE,
            )
            .custom_flags(FILE_FLAG_BACKUP_SEMANTICS)
            .share_mode(FILE_SHARE_READ | FILE_SHARE_WRITE)
            .open(parent)
            .map_err(message)?;
        // FAT/exFAT and other filesystems without persistent ACLs cannot
        // implement this security boundary; refuse rather than leak source.
        if !persistent_acl(&parent)? {
            return Err(unsafe_metadata("volume does not support persistent ACLs"));
        }
        let descriptor = private_descriptor(true)?;
        let parent_path = path_from_handle(&parent)?;
        // Unlike CreateDirectoryW followed by CreateFileW, NtCreateFile
        // creates the directory *and* obtains a non-delete-sharing handle in
        // one operation. Use a name relative to the already pinned parent.
        let dir = tempfile::Builder::new()
            .prefix(".charless-")
            .disable_cleanup(true)
            .make_in(&parent_path, |path| {
                let mut name: Vec<u16> = path.file_name().unwrap().encode_wide().collect();
                let len = (name.len() * 2) as u16;
                let name = UNICODE_STRING {
                    Length: len,
                    MaximumLength: len,
                    Buffer: name.as_mut_ptr(),
                };
                let attrs = OBJECT_ATTRIBUTES {
                    Length: std::mem::size_of::<OBJECT_ATTRIBUTES>() as u32,
                    RootDirectory: parent.as_raw_handle(),
                    ObjectName: &name,
                    Attributes: OBJ_CASE_INSENSITIVE,
                    SecurityDescriptor: descriptor.0.cast(),
                    SecurityQualityOfService: ptr::null(),
                };
                let mut raw = ptr::null_mut();
                let mut status = IO_STATUS_BLOCK::default();
                let result = unsafe {
                    NtCreateFile(
                        &mut raw,
                        FILE_GENERIC_READ | FILE_GENERIC_WRITE | DELETE,
                        &attrs,
                        &mut status,
                        ptr::null(),
                        FILE_ATTRIBUTE_NORMAL,
                        FILE_SHARE_READ | FILE_SHARE_WRITE,
                        FILE_CREATE,
                        FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT,
                        ptr::null(),
                        0,
                    )
                };
                if result < 0 {
                    return Err(io::Error::from_raw_os_error(
                        unsafe { RtlNtStatusToDosError(result) } as i32,
                    ));
                }
                Ok(unsafe { File::from_raw_handle(raw) })
            })
            .map_err(message)?;
        let (file, path) = dir.into_parts();
        let dir = PrivateDirectory {
            file,
            path: path.to_path_buf(),
            _parent: parent,
            descriptor,
        };
        dir.verify_path()?;
        Ok(dir)
    }

    pub(crate) struct StagedFile {
        file: Option<File>,
        path: tempfile::TempPath,
        revision: Option<Revision>,
        fresh_descriptor: Option<PrivateDescriptor>,
    }

    impl StagedFile {
        fn open(mut path: tempfile::TempPath, create: bool) -> Result<Self, Error> {
            // Hold the actual final inode through flush, verification and
            // commit. Deny all data sharing: an authorized reader of the old
            // document must not see the unpublished source even after the
            // final ACL is restored. This also excludes competing unnamed
            // stream data writes and rename/delete. Metadata-only access and
            // other streams can have independent sharing semantics.
            let file = OpenOptions::new()
                .read(true)
                .write(true)
                .access_mode(FILE_GENERIC_READ | FILE_GENERIC_WRITE | DELETE | WRITE_DAC)
                .share_mode(0)
                .create_new(create)
                .custom_flags(FILE_FLAG_OPEN_REPARSE_POINT)
                .open(&path)
                .map_err(|e| phase("一時ファイルを固定", e))?;
            // Once acquired, use handle-based deletion only. A later pathname
            // cleanup could target a replacement created after handle close.
            path.disable_cleanup(true);
            Ok(Self {
                file: Some(file),
                path,
                revision: None,
                fresh_descriptor: None,
            })
        }
        // NTFS can set ARCHIVE when a modified data handle is flushed or
        // closed, even after the caller has cleared it. Finish and close the
        // data-writing file object before restoring the original metadata.
        // A metadata-only anchor pins the inode while reopening the same
        // object with full exclusive data/delete access. No final DACL has
        // been applied yet; the directory and stage still grant access only
        // to the current user.
        fn finish_data_write(&mut self) -> Result<(), Error> {
            fn reopen(file: &File, access: u32, sharing: u32) -> Result<File, Error> {
                let raw = unsafe { ReOpenFile(file.as_raw_handle(), access, sharing, 0) };
                if raw == INVALID_HANDLE_VALUE {
                    return Err(phase("一時ファイルを再度固定", io::Error::last_os_error()));
                }
                Ok(unsafe { File::from_raw_handle(raw) })
            }
            self.as_file()
                .sync_all()
                .map_err(|e| phase("一時ファイルのデータを確定", e))?;
            let expected = super::super::identity(self.as_file().try_clone().map_err(message)?)?;
            let anchor = reopen(
                self.as_file(),
                FILE_READ_ATTRIBUTES | READ_CONTROL,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            )?;
            if super::super::identity(anchor.try_clone().map_err(message)?)? != expected {
                return Err(unsafe_metadata("stage metadata anchor identity"));
            }
            // Drop the actual writer, not just a duplicate handle. The
            // independent metadata-only file object keeps its identity alive.
            drop(self.file.take());
            // If reopening fails, leave the private directory/file restricted
            // rather than deleting by an unverified path.
            self.file = Some(reopen(
                &anchor,
                FILE_GENERIC_READ | FILE_GENERIC_WRITE | DELETE | WRITE_DAC,
                0,
            )?);
            if super::super::identity(self.as_file().try_clone().map_err(message)?)? != expected {
                return Err(unsafe_metadata("stage reopened identity"));
            }
            Ok(())
        }

        fn record_revision(&mut self) -> Result<(), Error> {
            self.revision = Some(revision(self.as_file())?);
            self.verify_revision()
        }

        pub(crate) fn verify_revision(&self) -> Result<(), Error> {
            let current = revision(self.as_file())?;
            if Some(current) != self.revision {
                return Err(unsafe_metadata(&format!(
                    "stage revision changed: expected {:?}, actual {:?}",
                    self.revision, current
                )));
            }
            if let Some(descriptor) = &self.fresh_descriptor {
                let security = Security::read(self.as_file())?;
                if !security.protected() || !equal_acl(security.dacl, descriptor.dacl()?) {
                    return Err(unsafe_metadata("fresh stage DACL changed"));
                }
            }
            Ok(())
        }

        pub(crate) fn as_file(&self) -> &File {
            self.file.as_ref().expect("stage handle")
        }
        fn as_file_mut(&mut self) -> &mut File {
            self.file.as_mut().expect("stage handle")
        }
        pub(crate) fn path(&self) -> &Path {
            &self.path
        }
    }

    impl Drop for StagedFile {
        fn drop(&mut self) {
            if let Some(file) = self.file.take() {
                // Mark and close the owned stage by handle; the pathname
                // cleanup was disabled when the handle was acquired.
                mark_delete(&file);
                drop(file);
            }
        }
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
            return Err(unsafe_metadata(&format!(
                "unsafe file: link count {}, attributes {:#x}",
                info.nNumberOfLinks, info.dwFileAttributes
            )));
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

    fn unsafe_metadata(detail: &str) -> Error {
        format!("{UNSAFE_METADATA} ({detail})")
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
                .ok_or_else(|| unsafe_metadata("stream name is not terminated"))?;
            let name = OsString::from_wide(&data.cStreamName[..end]);
            if name != "::$DATA" {
                let size = data.StreamSize;
                total = total
                    .checked_add(size)
                    .filter(|&n| size >= 0 && n <= MAX_COPY_BYTES)
                    .ok_or_else(|| unsafe_metadata("named streams exceed copy limit"))?;
                let mut full = path.as_os_str().to_owned();
                full.push(&name);
                let mut bytes = Vec::new();
                File::open(&full)
                    .map_err(|e| phase("代替データストリームを開く", e))?
                    .take(size as u64 + 1)
                    .read_to_end(&mut bytes)
                    .map_err(|e| phase("代替データストリームを読む", e))?;
                if bytes.len() as i64 != size {
                    return Err(unsafe_metadata(&format!(
                        "named stream length changed: expected {size}, read {}",
                        bytes.len()
                    )));
                }
                if streams.insert(name, bytes).is_some() {
                    return Err(unsafe_metadata("duplicate named stream"));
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
        cancelled: std::sync::Mutex<Option<String>>,
    }

    impl CopyGuard {
        fn cancel(&self, stream: u32, reason: u32, detail: &str) -> u32 {
            if let Ok(mut cancelled) = self.cancelled.lock() {
                *cancelled = Some(format!("stream {stream}, callback {reason}: {detail}"));
            }
            PROGRESS_CANCEL
        }
    }

    unsafe extern "system" fn copy_progress(
        total_size: i64,
        transferred: i64,
        stream_size: i64,
        stream_transferred: i64,
        stream: u32,
        reason: u32,
        source: HANDLE,
        _destination: HANDLE,
        context: *const std::ffi::c_void,
    ) -> u32 {
        let context = unsafe { &*context.cast::<CopyGuard>() };
        if total_size < 0
            || total_size > MAX_COPY_BYTES
            || transferred > MAX_COPY_BYTES
            || stream_size < 0
            || stream_size > MAX_COPY_BYTES
            || stream_transferred > MAX_COPY_BYTES
            || (stream == 1
                && (stream_size > super::super::MAX_SOURCE as i64
                    || stream_transferred > super::super::MAX_SOURCE as i64))
        {
            return context.cancel(stream, reason, "コピーサイズが上限外");
        }
        if source.is_null() || source == INVALID_HANDLE_VALUE {
            return context.cancel(stream, reason, "元ファイルのハンドルが無効");
        }
        // Borrow the callback-owned handle; clone before constructing identity
        // because identity normally owns (and closes) its File argument.
        let file = std::mem::ManuallyDrop::new(unsafe { File::from_raw_handle(source) });
        let id = match file
            .try_clone()
            .map_err(message)
            .and_then(super::super::identity)
        {
            Ok(id) => id,
            Err(e) => return context.cancel(stream, reason, &format!("元ファイルの識別情報: {e}")),
        };
        if id != context.id {
            return context.cancel(stream, reason, "元ファイルの識別情報が不一致");
        }

        // A CopyFileEx destination callback may describe a stream or an
        // intermediate handle, rather than the eventual base file identity.
        // It is not a reliable way to identify the copied name. CopyFileEx
        // instead uses COPY_FILE_FAIL_IF_EXISTS in the pinned, owner-only
        // private directory. We validate that directory and its child's exact
        // ACL immediately after copying, before writing new source text, then
        // hold and verify the actual stage handle through publication.
        PROGRESS_CONTINUE
    }

    #[cfg(test)]
    #[test]
    fn copy_guard_checks_source_and_limits_without_requiring_ads_destination_identity() {
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("source.63");
        let wrong = dir.path().join("other.63");
        fs::write(&path, "000200").unwrap();
        fs::write(&wrong, "000200").unwrap();
        let file = File::open(path).unwrap();
        let other = File::open(wrong).unwrap();
        let guard = CopyGuard {
            id: super::super::identity(file.try_clone().unwrap()).unwrap(),
            cancelled: std::sync::Mutex::new(None),
        };
        let context = (&guard as *const CopyGuard).cast();
        // Named stream callbacks may lack a destination handle suitable for
        // querying the base file ID. This must not abort an ordinary copy.
        let progress = |size, source| unsafe {
            copy_progress(
                size,
                6,
                6,
                0,
                2,
                CALLBACK_STREAM_SWITCH,
                source,
                INVALID_HANDLE_VALUE,
                context,
            )
        };
        assert_eq!(progress(6, file.as_raw_handle()), PROGRESS_CONTINUE);
        assert_eq!(progress(6, other.as_raw_handle()), PROGRESS_CANCEL);
        assert!(guard
            .cancelled
            .lock()
            .unwrap()
            .as_ref()
            .unwrap()
            .contains("元ファイルの識別情報が不一致"));
        assert_eq!(
            progress(MAX_COPY_BYTES + 1, file.as_raw_handle()),
            PROGRESS_CANCEL
        );
        assert!(guard
            .cancelled
            .lock()
            .unwrap()
            .as_ref()
            .unwrap()
            .contains("コピーサイズが上限外"));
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
        {
            return Err(unsafe_metadata(&format!(
                "final attributes: original {:#x}, staged {:#x}",
                a.file_attributes(),
                b.file_attributes()
            )));
        }
        if a.creation_time() != b.creation_time() {
            return Err(unsafe_metadata("final creation time mismatch"));
        }
        if persistent_acl(original)? {
            if let Some(field) = Security::read(original)?.difference(&Security::read(staged)?) {
                return Err(unsafe_metadata(&format!("final security: {field}")));
            }
        }
        let original_streams =
            named_streams(original, path).map_err(|e| format!("original streams: {e}"))?;
        let staged_streams =
            named_streams(staged, staged_path).map_err(|e| format!("stage streams: {e}"))?;
        if original_streams.keys().ne(staged_streams.keys()) {
            return Err(unsafe_metadata(&format!(
                "final ADS names: original {} streams, staged {} streams",
                original_streams.len(),
                staged_streams.len()
            )));
        }
        if original_streams != staged_streams {
            return Err(unsafe_metadata("final ADS content mismatch"));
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

        fn difference(&self, other: &Self) -> Option<&'static str> {
            if !equal_sid(self.owner, other.owner) {
                Some("owner")
            } else if !equal_sid(self.group, other.group) {
                Some("group")
            } else if !equal_acl(self.dacl, other.dacl) {
                Some("DACL")
            } else if self.protected() != other.protected() {
                Some("DACL protection")
            } else if !equal_label(self.label, other.label) {
                Some("integrity label")
            } else {
                None
            }
        }

        #[cfg(test)]
        pub(crate) fn equivalent(&self, other: &Self) -> bool {
            self.difference(other).is_none()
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
                    .share_mode(FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE)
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
                // Restoring an inherited DACL using the higher-level named
                // inheritance API can recompute its inherited ACEs from the
                // *private staging* parent. This leaf has no children to
                // propagate to: set the selected component directly on the
                // held file with the original security descriptor.
                let status =
                    unsafe { NtSetSecurityObject(file.as_raw_handle(), info, self.descriptor) };
                if status < 0 {
                    return Err(phase(
                        &format!("{stage}: DACL を設定"),
                        io::Error::from_raw_os_error(
                            unsafe { RtlNtStatusToDosError(status) } as i32
                        ),
                    ));
                }
            }
            Ok(())
        }
    }

    #[cfg(test)]
    #[test]
    fn private_directory_never_inherits_a_shared_parent_acl() {
        let parent = tempfile::tempdir().unwrap();
        // Broad inheritable access, including DELETE_CHILD, in the actual
        // parent. The new directory and child must not grant Everyone access.
        assert!(std::process::Command::new("icacls")
            .arg(parent.path())
            .args(["/grant", "*S-1-1-0:(OI)(CI)F"])
            .status()
            .unwrap()
            .success());
        let private = private_directory(parent.path()).unwrap();
        private.verify_path().unwrap();
        let stage_path = tempfile::TempPath::try_from_path(private.path().join("stage")).unwrap();
        let stage = StagedFile::open(stage_path, true).unwrap();
        private.verify_child(stage.as_file()).unwrap();
        let path = private.path().to_owned();
        assert!(fs::rename(&path, parent.path().join("substitute")).is_err());
        assert!(fs::rename(stage.path(), private.path().join("substitute")).is_err());
        assert!(OpenOptions::new().write(true).open(stage.path()).is_err());
        assert!(fs::remove_file(stage.path()).is_err());
        drop(stage);
        assert!(!private.path().join("stage").exists());
        drop(private);
        assert!(!path.exists());
    }

    pub(crate) fn stage(
        private: &PrivateDirectory,
        path: &Path,
        original: Option<&File>,
        source: &str,
    ) -> Result<StagedFile, Error> {
        private.verify_path()?;
        // The directory name is random, securely created, and held open.
        // No other principal can create a child here. Never overwrite a
        // pre-created file with a copy of the confidential original.
        let temp_path =
            tempfile::TempPath::try_from_path(private.path().join("stage")).map_err(message)?;
        let Some(original) = original else {
            let mut staged = StagedFile::open(temp_path, true)?;
            private.verify_child(staged.as_file())?;
            // A newly named document has no existing security descriptor to
            // preserve. Keep its owner-only DACL protected instead of granting
            // default parent rights to the new source before publication.
            let descriptor = private_descriptor(false)?;
            let code = unsafe {
                SetSecurityInfo(
                    staged.as_file().as_raw_handle(),
                    SE_FILE_OBJECT,
                    DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                    ptr::null_mut(),
                    ptr::null_mut(),
                    descriptor.dacl()?,
                    ptr::null_mut(),
                )
            };
            if code != 0 {
                return Err(phase(
                    "新規ファイルのアクセス制御",
                    io::Error::from_raw_os_error(code as i32),
                ));
            }
            let applied = Security::read(staged.as_file())?;
            if !applied.protected() || !equal_acl(applied.dacl, descriptor.dacl()?) {
                return Err(unsafe_metadata("fresh stage DACL application"));
            }
            staged.fresh_descriptor = Some(descriptor);
            staged
                .as_file_mut()
                .write_all(source.as_bytes())
                .map_err(message)?;
            staged.as_file().sync_all().map_err(message)?;
            staged.record_revision()?;
            return Ok(staged);
        };
        let meta = original.metadata().map_err(message)?;
        let security = if persistent_acl(original)? {
            Some(Security::read(original)?)
        } else {
            None
        };

        // CopyFileEx creates a new file in the pinned private directory,
        // with its restrictive inherited ACL. It preserves alternate data
        // streams and supported attributes; we handle the final ACL explicitly.
        let copy = CopyGuard {
            cancelled: std::sync::Mutex::new(None),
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
            return Err(unsafe_metadata("primary source/ADS total copy limit"));
        }
        private.verify_path()?;
        if unsafe {
            CopyFileExW(
                wide(path).as_ptr(),
                wide(&temp_path).as_ptr(),
                Some(copy_progress),
                (&copy as *const CopyGuard).cast(),
                ptr::null_mut(),
                COPY_FILE_FAIL_IF_EXISTS,
            )
        } == 0
        {
            let error = phase("一時ファイルへの属性付きコピー", io::Error::last_os_error());
            if let Ok(cancelled) = copy.cancelled.lock() {
                if let Some(detail) = cancelled.as_ref() {
                    return Err(format!("{error} ({detail})"));
                }
            }
            return Err(error);
        }
        let mut staged = StagedFile::open(temp_path, false)?;
        private.verify_path()?;
        private.verify_child(staged.as_file())?;
        let stage_path = staged.path().to_owned();
        let file = staged.as_file_mut();
        // Rewrite only the unnamed data stream, leaving the other streams
        // intact. Copying and changing a staging file cannot damage the old
        // contents if a subsequent operation fails.
        file.set_len(0)
            .map_err(|e| phase("一時ファイルの内容を切り詰める", e))?;
        file.write_all(source.as_bytes())
            .map_err(|e| phase("一時ファイルへ書き込む", e))?;
        staged.finish_data_write()?;
        private.verify_path()?;
        private.verify_child(staged.as_file())?;
        let file = staged.as_file_mut();
        file.set_times(
            fs::FileTimes::new()
                .set_created(meta.created().map_err(|e| phase("作成日時を取得", e))?),
        )
        .map_err(|e| phase("作成日時を設定", e))?;
        if let Some(security) = security {
            security.apply(&stage_path, &Security::read(&file)?, "コピー後")?;
            if let Some(field) = security.difference(&Security::read(&file)?) {
                return Err(unsafe_metadata(&format!(
                    "stage security after apply: {field}"
                )));
            }
        }
        // Restore attributes last: data writes/flush/close and security
        // metadata updates can mark the archive bit. No data is written to
        // this new file object, and the final metadata sync must not change
        // the restored attribute state.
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
        // Set attributes on the held inode, not by opening the stage path.
        // Zero timestamps in FILE_BASIC_INFO leave those times unchanged.
        let basic = FILE_BASIC_INFO {
            FileAttributes: attr,
            ..Default::default()
        };
        if unsafe {
            SetFileInformationByHandle(
                file.as_raw_handle(),
                FileBasicInfo,
                (&basic as *const FILE_BASIC_INFO).cast(),
                std::mem::size_of::<FILE_BASIC_INFO>() as u32,
            )
        } == 0
        {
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
            return Err(unsafe_metadata(&format!(
                "stage attributes after set: original {:#x}, staged {:#x}",
                attributes,
                result.file_attributes()
            )));
        }
        file.sync_all()
            .map_err(|e| phase("一時ファイルのメタデータを確定", e))?;
        let final_attributes = file.metadata().map_err(message)?.file_attributes();
        if (attributes & !FILE_ATTRIBUTE_NORMAL) != (final_attributes & !FILE_ATTRIBUTE_NORMAL) {
            return Err(unsafe_metadata(&format!("stage attributes after metadata sync: original {attributes:#x}, staged {final_attributes:#x}")));
        }
        staged.record_revision()?;
        Ok(staged)
    }

    pub(crate) fn replace(mut temp: StagedFile, path: &Path, exists: bool) -> Result<File, Error> {
        // Never rename a pathname that could designate a different source.
        // The staged file has DELETE access and denies unnamed-stream data
        // and delete sharing until this same-volume rename commits the handle.
        temp.verify_revision()?;
        let path = std::path::absolute(path).map_err(|e| phase("保存先の絶対パス", e))?;
        let name = wide(&path);
        let offset = std::mem::offset_of!(FILE_RENAME_INFO, FileName);
        let size = offset + name.len() * 2;
        let mut buffer = vec![0usize; size.div_ceil(std::mem::size_of::<usize>())];
        let info = buffer.as_mut_ptr().cast::<FILE_RENAME_INFO>();
        unsafe {
            (*info).Anonymous.Flags = u32::from(exists);
            (*info).RootDirectory = ptr::null_mut();
            (*info).FileNameLength = ((name.len() - 1) * 2) as u32;
            ptr::copy_nonoverlapping(name.as_ptr(), (*info).FileName.as_mut_ptr(), name.len());
            if SetFileInformationByHandle(
                temp.as_file().as_raw_handle(),
                FileRenameInfo,
                info.cast(),
                size as u32,
            ) == 0
            {
                let err = io::Error::last_os_error();
                if !exists
                    || !matches!(err.raw_os_error(), Some(v) if v == ERROR_ACCESS_DENIED as i32 || v == ERROR_SHARING_VIOLATION as i32)
                {
                    return Err(phase("ファイルの置換 (FileRenameInfo)", err));
                }
                // Permit POSIX-style replacement of compatible open handles,
                // but do not ignore read-only attributes.
                (*info).Anonymous.Flags = 0x1 | 0x2;
                if SetFileInformationByHandle(
                    temp.as_file().as_raw_handle(),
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
        temp.path.disable_cleanup(true);
        Ok(temp.file.take().expect("stage handle"))
    }
}

#[cfg(windows)]
use win::validate;
#[cfg(windows)]
pub(super) use win::{private_directory, replace, stage, verify, StagedFile};
