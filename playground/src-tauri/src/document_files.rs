use std::fs::{self, File, OpenOptions};
use std::io::{ErrorKind, Read, Seek, SeekFrom};
use std::path::{Path, PathBuf};

const MAX_SOURCE: u64 = 1024 * 1024;
const CONFLICT: &str = "保存先のファイルが外部で変更、置換、または削除されました。上書きを中止しました。名前を付けて保存してください。";
pub type Error = String;

fn check(path: &Path) -> Result<String, Error> {
    if path.extension().and_then(|ext| ext.to_str()) != Some("63") {
        return Err(".63 ファイルを選択してください。".into());
    }
    Ok(path.file_name().unwrap().to_string_lossy().into_owned())
}

fn open_regular(path: &Path) -> Result<File, Error> {
    // In particular, do not open a FIFO and wait for a producer.
    if !fs::metadata(path).map_err(|e| e.to_string())?.is_file() {
        return Err("通常のファイルを選択してください。".into());
    }
    let mut options = OpenOptions::new();
    options.read(true);
    #[cfg(unix)]
    {
        use std::os::unix::fs::OpenOptionsExt;
        // The path could be replaced by a FIFO after the metadata check.
        options.custom_flags(libc::O_NONBLOCK);
    }
    let file = options.open(path).map_err(|e| e.to_string())?;
    if !file.metadata().map_err(|e| e.to_string())?.is_file() {
        return Err("通常のファイルを選択してください。".into());
    }
    Ok(file)
}

// On Unix, holding the original file open keeps its inode from being reused
// after external replacement. On Windows, an open destination can prevent
// atomic replacement, so keep its persistent identity and creation time
// instead of holding a handle between file operations.
#[cfg(unix)]
type Identity = same_file::Handle;

#[cfg(unix)]
fn identity(file: File) -> Result<Identity, Error> {
    Identity::from_file(file).map_err(|e| e.to_string())
}

#[cfg(windows)]
#[derive(PartialEq, Eq)]
struct Identity {
    id: FileId,
    created: u64,
}

#[cfg(windows)]
#[derive(PartialEq, Eq)]
enum FileId {
    Extended(u64, [u8; 16]),
    Legacy(u32, u64),
}

#[cfg(windows)]
fn identity(file: File) -> Result<Identity, Error> {
    use std::os::windows::{fs::MetadataExt, io::AsRawHandle};
    use windows_sys::Win32::Storage::FileSystem::{
        FileIdInfo, GetFileInformationByHandle, GetFileInformationByHandleEx,
        BY_HANDLE_FILE_INFORMATION, FILE_ID_INFO,
    };

    let created = file.metadata().map_err(|e| e.to_string())?.creation_time();
    let handle = file.as_raw_handle();
    let mut info = std::mem::MaybeUninit::<FILE_ID_INFO>::uninit();
    // Use the 128-bit identifier (including ReFS) when the filesystem supports it.
    let id = if unsafe {
        GetFileInformationByHandleEx(
            handle,
            FileIdInfo,
            info.as_mut_ptr().cast(),
            std::mem::size_of::<FILE_ID_INFO>() as u32,
        )
    } != 0
    {
        let info = unsafe { info.assume_init() };
        FileId::Extended(info.VolumeSerialNumber, info.FileId.Identifier)
    } else {
        let mut legacy = std::mem::MaybeUninit::<BY_HANDLE_FILE_INFORMATION>::uninit();
        if unsafe { GetFileInformationByHandle(handle, legacy.as_mut_ptr()) } == 0 {
            return Err(std::io::Error::last_os_error().to_string());
        }
        let legacy = unsafe { legacy.assume_init() };
        FileId::Legacy(
            legacy.dwVolumeSerialNumber,
            (u64::from(legacy.nFileIndexHigh) << 32) | u64::from(legacy.nFileIndexLow),
        )
    };
    Ok(Identity { id, created })
}

struct Snapshot {
    identity: Option<Identity>,
    source: String,
}

fn read_bytes(file: &mut File) -> Result<Vec<u8>, Error> {
    file.seek(SeekFrom::Start(0)).map_err(|e| e.to_string())?;
    let mut bytes = Vec::new();
    file.take(MAX_SOURCE + 1)
        .read_to_end(&mut bytes)
        .map_err(|e| e.to_string())?;
    if bytes.len() as u64 > MAX_SOURCE {
        return Err("1 MiB 以下のファイルを選択してください。".into());
    }
    Ok(bytes)
}

fn read_source(path: &Path) -> Result<Snapshot, Error> {
    check(path)?;
    let mut file = open_regular(path)?;
    let source = String::from_utf8(read_bytes(&mut file)?)
        .map_err(|_| "UTF-8 のファイルを選択してください。".to_owned())?;
    Ok(Snapshot {
        identity: Some(identity(file)?),
        source,
    })
}

// Validate the actual bytes and the name we are about to commit, not just
// the metadata on a potentially detached temporary-file handle.
fn verify_stage(staged: &document_metadata::StagedFile, source: &str) -> Result<Identity, Error> {
    let bad = || CONFLICT.to_owned();
    let mut held = staged.as_file().try_clone().map_err(|_| bad())?;
    let expected = identity(held.try_clone().map_err(|_| bad())?).map_err(|_| bad())?;
    let revision = document_metadata::revision(&held).map_err(|_| bad())?;
    if read_bytes(&mut held).map_err(|_| bad())? != source.as_bytes() {
        return Err(bad());
    }
    let named = document_metadata::open_staged_name(staged).map_err(|_| bad())?;
    if document_metadata::revision(&named).map_err(|_| bad())? != revision
        || identity(named).map_err(|_| bad())? != expected
        || document_metadata::revision(&held).map_err(|_| bad())? != revision
    {
        return Err(bad());
    }
    Ok(expected)
}

struct Original {
    file: File,
    identity: Identity,
    bytes: Vec<u8>,
    revision: document_metadata::Revision,
}

impl Original {
    fn open(path: &Path) -> Result<Self, Error> {
        let mut file = document_metadata::open_for_save(path)?;
        let id = identity(file.try_clone().map_err(|e| e.to_string())?)?;
        let revision = document_metadata::revision(&file)?;
        let bytes = read_bytes(&mut file)?;
        if document_metadata::revision(&file)? != revision {
            return Err(CONFLICT.into());
        }
        Ok(Self {
            file,
            identity: id,
            bytes,
            revision,
        })
    }

    fn verify(&self, path: &Path, staged: &document_metadata::StagedFile) -> Result<(), Error> {
        // The path must still designate the same writable, safe, regular file.
        // Compare bytes even when Save As explicitly selected an existing file.
        let current = Self::open(path).map_err(|_| CONFLICT.to_owned())?;
        if current.identity != self.identity
            || current.bytes != self.bytes
            || current.revision != self.revision
        {
            return Err(CONFLICT.into());
        }
        // Revalidation happens after the actual staged flush, so metadata
        // changed while that operation was pending cannot be lost.
        document_metadata::verify(&current.file, staged.as_file(), path, staged.path())?;
        let last = document_metadata::open_for_save(path).map_err(|_| CONFLICT.to_owned())?;
        if document_metadata::revision(&last)? != self.revision
            || identity(last).map_err(|_| CONFLICT.to_owned())? != self.identity
        {
            return Err(CONFLICT.into());
        }
        Ok(())
    }
}

#[path = "document_metadata.rs"]
mod document_metadata;

fn write_source(path: &Path, source: &str, expected: Option<&Snapshot>) -> Result<Snapshot, Error> {
    check(path)?;
    if source.len() as u64 > MAX_SOURCE {
        return Err("保存できるソースは 1 MiB までです。".into());
    }
    let parent = path.parent().ok_or("保存先が無効です。")?;
    let original = match fs::symlink_metadata(path) {
        Ok(meta) => {
            if !meta.is_file() || meta.permissions().readonly() {
                return Err("書き込み可能な通常のファイルを選択してください。".into());
            }
            Some(Original::open(path)?)
        }
        Err(err) if err.kind() == ErrorKind::NotFound => None,
        Err(err) => return Err(err.to_string()),
    };
    if let Some(expected) = expected {
        let Some(original) = &original else {
            return Err(CONFLICT.into());
        };
        if expected.identity.as_ref() != Some(&original.identity)
            || expected.source.as_bytes() != original.bytes
        {
            return Err(CONFLICT.into());
        }
    }
    // Stage on the destination volume, isolated from the destination parent
    // ACL/mode. On Windows the directory is atomically secured and pinned.
    let private = document_metadata::private_directory(parent)?;
    let exists = original.is_some();
    let temp =
        document_metadata::stage(&private, path, original.as_ref().map(|f| &f.file), source)?;
    #[cfg(all(windows, test))]
    tests::at_windows_sync::run(&temp);
    if let Some(original) = &original {
        original.verify(path, &temp)?;
    }
    private.verify_path()?;
    let next = Snapshot {
        identity: Some(verify_stage(&temp, source)?),
        source: source.to_owned(),
    };
    // Windows may deny replacement while the original handle is held.
    // The rename is still not a general filesystem transaction: an unrelated
    // process can change the destination in the final interval after checks.
    drop(original);
    // Do not overwrite a newly created file at a fresh Save As destination.
    let persisted = document_metadata::replace(temp, path, exists)?;
    #[cfg(unix)]
    drop(persisted);
    // Windows may preserve the old creation time during replacement, and
    // some filesystems update file IDs on rename. Refresh from the actual
    // persisted handle, never from a newly opened path. If the identity
    // cannot be refreshed, reject the next normal save until the document
    // is reopened or saved through a native Save As picker.
    #[cfg(windows)]
    let next = Snapshot {
        identity: identity(persisted).ok(),
        source: next.source,
    };
    Ok(next)
}

struct LocalDocument {
    path: PathBuf,
    snapshot: Snapshot,
}

impl LocalDocument {
    fn open(path: PathBuf) -> Result<(Self, String), Error> {
        let snapshot = read_source(&path)?;
        let source = snapshot.source.clone();
        Ok((Self { path, snapshot }, source))
    }

    fn save(&mut self, source: &str) -> Result<String, Error> {
        let name = check(&self.path)?;
        self.snapshot = write_source(&self.path, source, Some(&self.snapshot))?;
        Ok(name)
    }

    fn save_as(path: PathBuf, source: &str) -> Result<Self, Error> {
        let snapshot = write_source(&path, source, None)?;
        Ok(Self { path, snapshot })
    }
}

// State is updated only after a successful file operation. None means the
// native picker was canceled, not that the previous document was discarded.
#[derive(Default)]
pub struct DocumentFiles {
    current: Option<LocalDocument>,
}

impl DocumentFiles {
    pub fn has_current(&self) -> bool {
        self.current.is_some()
    }

    pub fn clear(&mut self) {
        self.current = None;
    }

    pub fn open(&mut self, path: Option<PathBuf>) -> Result<Option<(String, String)>, Error> {
        let Some(path) = path else { return Ok(None) };
        let name = check(&path)?;
        let (doc, source) = LocalDocument::open(path)?;
        self.current = Some(doc);
        Ok(Some((name, source)))
    }

    pub fn save(&mut self, source: &str) -> Result<Option<String>, Error> {
        let doc = self.current.as_mut().ok_or("保存先が無効です。")?;
        Ok(Some(doc.save(source)?))
    }

    pub fn save_as(
        &mut self,
        path: Option<PathBuf>,
        source: &str,
    ) -> Result<Option<String>, Error> {
        let Some(path) = path else { return Ok(None) };
        let name = check(&path)?;
        self.current = Some(LocalDocument::save_as(path, source)?);
        Ok(Some(name))
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    // Inject an external filesystem change at the staged file's actual fsync
    // boundary, without changing the production save operation. The hook is
    // per-thread, so parallel tests still invoke the real Linux syscall.
    #[cfg(target_os = "linux")]
    mod at_sync {
        use std::{cell::RefCell, io};
        thread_local! {
            static ACTION: RefCell<Option<Box<dyn FnOnce()>>> = RefCell::new(None);
        }

        pub fn arm(action: impl FnOnce() + 'static) {
            ACTION.with(|slot| *slot.borrow_mut() = Some(Box::new(action)));
        }

        #[unsafe(no_mangle)]
        extern "C" fn fsync(fd: libc::c_int) -> libc::c_int {
            let rc = unsafe { libc::syscall(libc::SYS_fsync, fd) } as libc::c_int;
            if rc == 0 {
                // Do not leave a RefCell borrow live while the action runs.
                let _ = ACTION.try_with(|slot| {
                    let action = slot.borrow_mut().take();
                    if let Some(action) = action {
                        action();
                    }
                });
            } else {
                let _ = io::Error::last_os_error();
            }
            rc
        }
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn do_not_delete_unrelated_replacement_directory_on_conflict() {
        let parent = tempfile::tempdir().unwrap();
        let dest = parent.path().join("source.63");
        fs::write(&dest, "000200").unwrap();
        let mut doc = LocalDocument::open(dest.clone()).unwrap().0;
        let other = parent.path().join("other");
        fs::create_dir(&other).unwrap();
        fs::write(other.join("precious"), "unrelated important data").unwrap();
        let root = parent.path().to_owned();
        let other_hook = other.clone();
        at_sync::arm(move || {
            let stage = fs::read_dir(&root)
                .unwrap()
                .map(|r| r.unwrap().path())
                .find(|p| {
                    p.is_dir()
                        && p.file_name()
                            .unwrap()
                            .to_string_lossy()
                            .starts_with(".charless-")
                })
                .unwrap();
            fs::rename(&stage, root.join("moved-original-stage")).unwrap();
            fs::rename(&other_hook, &stage).unwrap();
            fs::write(
                root.join("stage-path"),
                stage.as_os_str().as_encoded_bytes(),
            )
            .unwrap();
        });
        assert!(doc.save("101200").is_err());
        assert_eq!(fs::read_to_string(&dest).unwrap(), "000200");
        let replacement =
            PathBuf::from(fs::read_to_string(parent.path().join("stage-path")).unwrap());
        assert_eq!(
            fs::read_to_string(replacement.join("precious")).unwrap(),
            "unrelated important data"
        );
        // The actual staged leaf was removed through the held directory,
        // not through the foreign replacement pathname.
        assert_eq!(
            fs::read_dir(parent.path().join("moved-original-stage"))
                .unwrap()
                .count(),
            0
        );
        doc.save("102200").unwrap();
        assert_eq!(fs::read_to_string(&dest).unwrap(), "102200");
        assert_eq!(
            fs::read_to_string(replacement.join("precious")).unwrap(),
            "unrelated important data"
        );
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn fresh_save_does_not_publish_stage_with_changed_mode() {
        use std::os::unix::fs::PermissionsExt;
        let parent = tempfile::tempdir().unwrap();
        let dest = parent.path().join("source.63");
        let root = parent.path().to_owned();
        at_sync::arm(move || {
            let stage = fs::read_dir(&root)
                .unwrap()
                .map(|r| r.unwrap().path())
                .find(|p| {
                    p.is_dir()
                        && p.file_name()
                            .unwrap()
                            .to_string_lossy()
                            .starts_with(".charless-")
                })
                .unwrap();
            let file = fs::read_dir(&stage)
                .unwrap()
                .next()
                .unwrap()
                .unwrap()
                .path();
            fs::set_permissions(file, fs::Permissions::from_mode(0o666)).unwrap();
        });
        let result = LocalDocument::save_as(dest.clone(), "101200");
        assert!(
            result.is_err(),
            "published mode {:o}",
            fs::metadata(&dest).unwrap().permissions().mode() & 0o777
        );
        assert!(!dest.exists());
        assert_eq!(fs::read_dir(parent.path()).unwrap().count(), 0);
        let mut doc = LocalDocument::save_as(dest.clone(), "101200").unwrap();
        assert_eq!(
            fs::metadata(&dest).unwrap().permissions().mode() & 0o777,
            0o600
        );
        doc.save("102200").unwrap();
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn fresh_save_never_clobbers_a_destination_created_during_flush() {
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("source.63");
        let external = path.clone();
        at_sync::arm(move || fs::write(external, "999200").unwrap());
        assert!(LocalDocument::save_as(path.clone(), "101200").is_err());
        assert_eq!(fs::read_to_string(&path).unwrap(), "999200");
        assert_eq!(fs::read_dir(dir.path()).unwrap().count(), 1);
        // Explicitly choosing the now-existing file allows a new save.
        LocalDocument::save_as(path.clone(), "102200").unwrap();
        assert_eq!(fs::read_to_string(path).unwrap(), "102200");
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn rejects_changed_or_substituted_stage_after_fsync() {
        for existing in [true, false] {
            for replace in [false, true] {
                // Also reject an inode substitution with the expected bytes.
                for altered in [false, true] {
                    if !replace && !altered {
                        continue;
                    }
                    let dir = tempfile::tempdir().unwrap();
                    let parent = dir.path().to_owned();
                    let path = parent.join("source.63");
                    let mut doc = if existing {
                        fs::write(&path, "000200").unwrap();
                        Some(LocalDocument::open(path.clone()).unwrap().0)
                    } else {
                        None
                    };
                    at_sync::arm(move || {
                        let stage = fs::read_dir(&parent)
                            .unwrap()
                            .map(|r| r.unwrap().path())
                            .find(|p| {
                                p.is_dir()
                                    && p.file_name()
                                        .unwrap()
                                        .to_string_lossy()
                                        .starts_with(".charless-")
                            })
                            .unwrap();
                        let file = fs::read_dir(&stage)
                            .unwrap()
                            .next()
                            .unwrap()
                            .unwrap()
                            .path();
                        if replace {
                            fs::rename(&file, stage.join("moved-away")).unwrap();
                        }
                        fs::write(file, if altered { "999200" } else { "101200" }).unwrap();
                    });
                    let result = match &mut doc {
                        Some(doc) => doc.save("101200").map(|_| ()),
                        None => LocalDocument::save_as(path.clone(), "101200").map(|_| ()),
                    };
                    assert!(result.is_err(), "accepted changed stage (existing={existing}, replace={replace}, altered={altered})");
                    if existing {
                        assert_eq!(fs::read_to_string(&path).unwrap(), "000200");
                        // The failed operation must not update the snapshot.
                        doc.unwrap().save("102200").unwrap();
                    } else {
                        assert!(!path.exists());
                    }
                }
            }
        }
    }

    #[cfg(windows)]
    pub(super) mod at_windows_sync {
        use super::*;
        use std::cell::RefCell;
        type Action = Box<dyn FnOnce(&document_metadata::StagedFile)>;
        thread_local! {
            static ACTION: RefCell<Option<Action>> = RefCell::new(None);
        }
        pub fn arm(action: impl FnOnce(&document_metadata::StagedFile) + 'static) {
            ACTION.with(|slot| *slot.borrow_mut() = Some(Box::new(action)));
        }
        pub fn run(stage: &document_metadata::StagedFile) {
            ACTION.with(|slot| {
                let callback = slot.borrow_mut().take();
                if let Some(callback) = callback {
                    callback(stage);
                }
            });
        }
    }

    #[cfg(windows)]
    #[test]
    fn rejects_changes_to_actual_stage_and_fresh_destination_after_flush() {
        use std::io::Write;
        for existing in [false, true] {
            let dir = tempfile::tempdir().unwrap();
            let path = dir.path().join("source.63");
            let mut doc = if existing {
                fs::write(&path, "000200").unwrap();
                Some(LocalDocument::open(path.clone()).unwrap().0)
            } else {
                None
            };
            at_windows_sync::arm(|stage| {
                assert!(fs::rename(stage.path(), stage.path().with_extension("other")).is_err());
                assert!(fs::write(stage.path(), "999200").is_err());
                // Same-handle corruption simulates a faulty staging writer
                // (ordinary outside handles cannot write this inode).
                let mut file = stage.as_file();
                file.seek(SeekFrom::Start(0)).unwrap();
                file.write_all(b"999200").unwrap();
                file.sync_all().unwrap();
            });
            let result = match &mut doc {
                Some(doc) => doc.save("101200").map(|_| ()),
                None => LocalDocument::save_as(path.clone(), "101200").map(|_| ()),
            };
            assert!(result.is_err(), "stage content was accepted");
            if existing {
                assert_eq!(fs::read_to_string(&path).unwrap(), "000200");
                doc.unwrap().save("102200").unwrap();
            } else {
                assert!(!path.exists());
                let external = path.clone();
                at_windows_sync::arm(move |_| fs::write(external, "999200").unwrap());
                assert!(LocalDocument::save_as(path.clone(), "101200").is_err());
                assert_eq!(fs::read_to_string(&path).unwrap(), "999200");
            }
        }
    }

    #[cfg(windows)]
    #[test]
    fn normal_save_preserves_inherited_acl_with_shared_parent() {
        let dir = tempfile::tempdir().unwrap();
        assert!(std::process::Command::new("icacls")
            .arg(dir.path())
            .args(["/grant", "*S-1-1-0:(OI)(CI)R"])
            .status()
            .unwrap()
            .success());
        let path = dir.path().join("source.63");
        fs::write(&path, "000200").unwrap();
        let security = document_metadata::win::Security::read(&File::open(&path).unwrap()).unwrap();
        assert!(!security.protected());
        let mut doc = LocalDocument::open(path.clone()).unwrap().0;
        at_windows_sync::arm(|stage| {
            // The final DACL already grants shared reads, but the new
            // unnamed source may not be opened even by this same user
            // while the save is pending.
            assert!(File::open(stage.path()).is_err());
            assert!(document_metadata::open_staged_name(stage).is_ok());
        });
        doc.save("101200").unwrap();
        assert_eq!(fs::read_to_string(&path).unwrap(), "101200");
        let next = document_metadata::win::Security::read(&File::open(&path).unwrap()).unwrap();
        assert!(security.equivalent(&next));
        doc.save("102200").unwrap();
    }

    #[cfg(target_os = "linux")]
    fn put_audit(path: &Path, value: &[u8]) {
        use std::os::fd::AsRawFd;
        let file = File::open(path).unwrap();
        assert_eq!(
            unsafe {
                libc::fsetxattr(
                    file.as_raw_fd(),
                    c"user.audit".as_ptr(),
                    value.as_ptr().cast(),
                    value.len(),
                    0,
                )
            },
            0,
            "{}",
            std::io::Error::last_os_error()
        );
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn final_save_rejects_metadata_changed_during_staged_fsync() {
        use std::os::fd::AsRawFd;
        use std::os::unix::fs::PermissionsExt;
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("source.63");
        fs::write(&path, "000200").unwrap();
        fs::set_permissions(&path, fs::Permissions::from_mode(0o644)).unwrap();
        put_audit(&path, b"old");
        let (mut doc, _) = LocalDocument::open(path.clone()).unwrap();
        let changed = path.clone();
        at_sync::arm(move || {
            fs::set_permissions(&changed, fs::Permissions::from_mode(0o600)).unwrap();
            put_audit(&changed, b"new");
        });
        assert!(
            doc.save("101200").is_err(),
            "lost external metadata after staging"
        );
        assert_eq!(fs::read_to_string(&path).unwrap(), "000200");
        assert_eq!(
            fs::metadata(&path).unwrap().permissions().mode() & 0o777,
            0o600
        );
        let mut buf = [0; 3];
        let file = File::open(&path).unwrap();
        assert_eq!(
            unsafe {
                libc::fgetxattr(
                    file.as_raw_fd(),
                    c"user.audit".as_ptr(),
                    buf.as_mut_ptr().cast(),
                    buf.len(),
                )
            },
            3
        );
        assert_eq!(&buf, b"new");
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn final_save_rejects_a_new_hard_link_or_set_id_bit() {
        use std::os::unix::fs::PermissionsExt;
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("source.63");
        fs::write(&path, "000200").unwrap();
        let (mut doc, _) = LocalDocument::open(path.clone()).unwrap();
        let changed = path.clone();
        let alias = dir.path().join("alias.63");
        let alias_for_hook = alias.clone();
        at_sync::arm(move || fs::hard_link(&changed, &alias_for_hook).unwrap());
        assert!(doc.save("101200").is_err());
        assert_eq!(fs::read_to_string(&alias).unwrap(), "000200");
        assert_eq!(fs::read_to_string(&path).unwrap(), "000200");
        fs::remove_file(&alias).unwrap();
        let changed = path.clone();
        at_sync::arm(move || {
            fs::set_permissions(&changed, fs::Permissions::from_mode(0o4644)).unwrap()
        });
        assert!(doc.save("101200").is_err());
        assert_eq!(fs::read_to_string(&path).unwrap(), "000200");
        assert_ne!(
            fs::metadata(&path).unwrap().permissions().mode() & 0o4000,
            0
        );
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn save_as_existing_does_not_clobber_a_replaced_path() {
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("destination.63");
        let other = dir.path().join("replacement.63");
        fs::write(&path, "000200").unwrap();
        fs::write(&other, "000200").unwrap();
        let changed = path.clone();
        at_sync::arm(move || fs::rename(&other, &changed).unwrap());
        assert!(LocalDocument::save_as(path.clone(), "101200").is_err());
        assert_eq!(fs::read_to_string(&path).unwrap(), "000200");
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn save_as_existing_does_not_clobber_a_concurrent_edit() {
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("destination.63");
        fs::write(&path, "000200").unwrap();
        let changed = path.clone();
        at_sync::arm(move || fs::write(&changed, "210200").unwrap());
        assert!(LocalDocument::save_as(path.clone(), "101200").is_err());
        assert_eq!(fs::read_to_string(&path).unwrap(), "210200");
    }

    #[test]
    fn preserves_bytes_and_failed_save() {
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("例 1.63");
        let source = "\u{feff}900200 日本語\r\n000200\n";
        write_source(&path, source, None).unwrap();
        assert_eq!(read_source(&path).unwrap().source, source);
        assert!(write_source(&path, &"0".repeat(MAX_SOURCE as usize + 1), None).is_err());
        assert_eq!(read_source(&path).unwrap().source, source);
        write_source(&path, "000", None).unwrap();
        assert_eq!(read_source(&path).unwrap().source, "000");
        assert!(write_source(&path.with_extension("txt"), "000", None).is_err());
        fs::write(&path, [0xff]).unwrap();
        assert!(read_source(&path).is_err());
        fs::write(&path, vec![b'0'; MAX_SOURCE as usize + 1]).unwrap();
        assert!(read_source(&path).is_err());
    }
    // Atomic replacement must preserve metadata from the file being saved,
    // not the temporary file's default mode, ACL or extended attributes.
    #[cfg(target_os = "linux")]
    #[test]
    fn normal_save_preserves_extended_attributes_and_posix_acl() {
        use std::os::unix::fs::{MetadataExt, PermissionsExt};
        use std::os::unix::io::AsRawFd;

        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("source.63");
        fs::write(&path, "000200").unwrap();
        fs::set_permissions(&path, fs::Permissions::from_mode(0o640)).unwrap();
        let file = File::open(&path).unwrap();
        let metadata = file.metadata().unwrap();
        // Linux POSIX ACL xattr: version 2, owner rw, named user r,
        // group r, mask r, other none. A named user makes the ACL extended.
        let mut acl = 2_u32.to_le_bytes().to_vec();
        for (tag, perm, id) in [
            (1_u16, 6_u16, u32::MAX),
            (2, 4, metadata.uid()),
            (4, 4, u32::MAX),
            (16, 4, u32::MAX),
            (32, 0, u32::MAX),
        ] {
            acl.extend(tag.to_le_bytes());
            acl.extend(perm.to_le_bytes());
            acl.extend(id.to_le_bytes());
        }
        let audit = b"reviewed\0binary";
        let mut attrs = vec![(c"user.audit", &audit[..])];
        let acl_result = unsafe {
            libc::fsetxattr(
                file.as_raw_fd(),
                c"system.posix_acl_access".as_ptr(),
                acl.as_ptr().cast(),
                acl.len(),
                0,
            )
        };
        if acl_result == 0 {
            attrs.push((c"system.posix_acl_access", &acl[..]));
        } else {
            assert_eq!(
                std::io::Error::last_os_error().raw_os_error(),
                Some(libc::ENOTSUP)
            );
            eprintln!("POSIX ACL test filesystem does not support ACLs; testing user xattr only");
        }
        assert_eq!(
            unsafe {
                libc::fsetxattr(
                    file.as_raw_fd(),
                    c"user.audit".as_ptr(),
                    audit.as_ptr().cast(),
                    audit.len(),
                    0,
                )
            },
            0,
            "{}",
            std::io::Error::last_os_error()
        );
        let (mut doc, _) = LocalDocument::open(path.clone()).unwrap();
        doc.save("101200").unwrap();
        let saved = File::open(&path).unwrap();
        for (name, expected) in attrs {
            let mut buf = vec![0; expected.len()];
            let len = unsafe {
                libc::fgetxattr(
                    saved.as_raw_fd(),
                    name.as_ptr(),
                    buf.as_mut_ptr().cast(),
                    buf.len(),
                )
            };
            assert_eq!(
                len,
                expected.len() as isize,
                "{}",
                std::io::Error::last_os_error()
            );
            assert_eq!(buf, expected);
        }
        let saved_meta = saved.metadata().unwrap();
        assert_eq!(
            saved_meta.permissions().mode(),
            metadata.permissions().mode()
        );
        assert_eq!(saved_meta.uid(), metadata.uid());
        assert_eq!(saved_meta.gid(), metadata.gid());
        assert_eq!(fs::read_to_string(&path).unwrap(), "101200");
        doc.save("102200").unwrap();
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn normal_save_preserves_user_inode_flags() {
        use std::os::fd::AsRawFd;
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("source.63");
        fs::write(&path, "000200").unwrap();
        let file = File::open(&path).unwrap();
        let flags = |file: &File| {
            let mut flags: libc::c_int = 0;
            let rc = unsafe { libc::ioctl(file.as_raw_fd(), libc::FS_IOC_GETFLAGS, &mut flags) };
            if rc != 0 {
                return Err(std::io::Error::last_os_error());
            }
            Ok(flags)
        };
        let original = match flags(&file) {
            Ok(flags) => flags,
            Err(err) if matches!(err.raw_os_error(), Some(libc::ENOTTY | libc::EOPNOTSUPP)) => {
                return
            }
            Err(err) => panic!("{err}"),
        };
        // FS_NODUMP_FL | FS_NOATIME_FL | FS_SYNC_FL
        const USER_FLAGS: libc::c_int = 0x40 | 0x80 | 0x08;
        let mut supported = original & USER_FLAGS;
        for flag in [0x40, 0x80, 0x08] {
            let requested = original | supported | flag;
            if unsafe { libc::ioctl(file.as_raw_fd(), libc::FS_IOC_SETFLAGS, &requested) } == 0 {
                supported = flags(&file).unwrap() & USER_FLAGS;
            } else {
                let err = std::io::Error::last_os_error();
                // tmpfs may implement GETFLAGS but not every user-settable bit.
                assert!(matches!(
                    err.raw_os_error(),
                    Some(libc::ENOTTY | libc::EOPNOTSUPP)
                ));
            }
        }
        if supported == 0 {
            eprintln!("filesystem supports none of the tested user inode flags");
            return;
        }
        let (mut doc, _) = LocalDocument::open(path.clone()).unwrap();
        doc.save("101200").unwrap();
        assert_eq!(
            flags(&File::open(&path).unwrap()).unwrap() & USER_FLAGS,
            supported
        );
        assert_eq!(fs::read_to_string(&path).unwrap(), "101200");
    }

    #[cfg(target_os = "macos")]
    #[test]
    fn normal_save_preserves_extended_attributes_and_acl() {
        use std::os::unix::io::AsRawFd;
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("source.63");
        fs::write(&path, "000200").unwrap();
        assert!(std::process::Command::new("chmod")
            .args(["+a", "everyone deny execute"])
            .arg(&path)
            .status()
            .unwrap()
            .success());
        let file = File::open(&path).unwrap();
        let value = b"reviewed\0binary";
        assert_eq!(
            unsafe {
                libc::fsetxattr(
                    file.as_raw_fd(),
                    c"com.charless.audit".as_ptr(),
                    value.as_ptr().cast(),
                    value.len(),
                    0,
                    0,
                )
            },
            0
        );
        let (mut doc, _) = LocalDocument::open(path.clone()).unwrap();
        doc.save("101200").unwrap();
        let saved = File::open(&path).unwrap();
        let mut buf = vec![0; value.len()];
        assert_eq!(
            unsafe {
                libc::fgetxattr(
                    saved.as_raw_fd(),
                    c"com.charless.audit".as_ptr(),
                    buf.as_mut_ptr().cast(),
                    buf.len(),
                    0,
                    0,
                )
            },
            value.len() as isize
        );
        assert_eq!(&buf[..], value);
        let output = std::process::Command::new("ls")
            .arg("-le")
            .arg(&path)
            .output()
            .unwrap();
        assert!(String::from_utf8_lossy(&output.stdout).contains("everyone deny execute"));
        assert_eq!(fs::read_to_string(&path).unwrap(), "101200");
        // Remove the ACL to allow the temp directory to clean up.
        assert!(std::process::Command::new("chmod")
            .arg("-N")
            .arg(&path)
            .status()
            .unwrap()
            .success());
    }

    #[cfg(unix)]
    #[test]
    fn refuse_to_transplant_privileged_mode_bits_or_split_hard_links() {
        use std::os::unix::fs::PermissionsExt;
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("source.63");
        fs::write(&path, "000200").unwrap();
        let (mut doc, _) = LocalDocument::open(path.clone()).unwrap();
        fs::set_permissions(&path, fs::Permissions::from_mode(0o4644)).unwrap();
        assert!(doc.save("101200").is_err());
        assert_eq!(fs::read_to_string(&path).unwrap(), "000200");
        fs::set_permissions(&path, fs::Permissions::from_mode(0o644)).unwrap();
        let alias = dir.path().join("alias.63");
        fs::hard_link(&path, &alias).unwrap();
        assert!(doc.save("101200").is_err());
        assert_eq!(fs::read_to_string(&alias).unwrap(), "000200");
        assert_eq!(fs::read_to_string(&path).unwrap(), "000200");
    }

    #[cfg(windows)]
    #[test]
    fn normal_save_preserves_named_streams_and_hidden_attribute() {
        use std::os::windows::{ffi::OsStrExt, fs::MetadataExt};
        use windows_sys::Win32::Storage::FileSystem::{
            SetFileAttributesW, FILE_ATTRIBUTE_ARCHIVE, FILE_ATTRIBUTE_HIDDEN,
            FILE_ATTRIBUTE_NORMAL,
        };

        for attributes in [
            FILE_ATTRIBUTE_HIDDEN,
            FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_ARCHIVE,
        ] {
            let dir = tempfile::tempdir().unwrap();
            let path = dir.path().join("source.63");
            fs::write(&path, "000200").unwrap();
            let mut stream = path.as_os_str().to_owned();
            stream.push(":audit");
            fs::write(&stream, b"reviewed\0binary").unwrap();
            let mut second_stream = path.as_os_str().to_owned();
            second_stream.push(":checks");
            fs::write(&second_stream, b"\xff\0\x01").unwrap();
            let mut empty_stream = path.as_os_str().to_owned();
            empty_stream.push(":empty");
            fs::write(&empty_stream, []).unwrap();
            // Make the original DACL protected (convert inherited ACEs to
            // explicit ones). A default temporary-file ACL is no substitute.
            assert!(std::process::Command::new("icacls")
                .arg(&path)
                .arg("/inheritance:d")
                .status()
                .unwrap()
                .success());
            let original = File::open(&path).unwrap();
            let security = document_metadata::win::Security::read(&original).unwrap();
            assert!(security.protected());
            drop(original);
            let wide: Vec<u16> = path.as_os_str().encode_wide().chain(Some(0)).collect();
            assert_ne!(unsafe { SetFileAttributesW(wide.as_ptr(), attributes) }, 0);
            let (mut doc, _) = LocalDocument::open(path.clone()).unwrap();
            doc.save("101200").unwrap();
            assert_eq!(fs::read(&stream).unwrap(), b"reviewed\0binary");
            assert_eq!(fs::read(&second_stream).unwrap(), b"\xff\0\x01");
            assert!(fs::read(&empty_stream).unwrap().is_empty());
            assert_eq!(
                fs::metadata(&path).unwrap().file_attributes() & !FILE_ATTRIBUTE_NORMAL,
                attributes | FILE_ATTRIBUTE_ARCHIVE,
                "first save must mark the change for backup and preserve other attributes"
            );
            assert_eq!(fs::read_to_string(&path).unwrap(), "101200");
            let saved = File::open(&path).unwrap();
            assert!(security.equivalent(&document_metadata::win::Security::read(&saved).unwrap()));
            drop(saved);
            doc.save("102200").unwrap();
            assert_eq!(fs::read(&stream).unwrap(), b"reviewed\0binary");
            assert_eq!(fs::read(&second_stream).unwrap(), b"\xff\0\x01");
            assert!(fs::read(&empty_stream).unwrap().is_empty());
            assert_eq!(
                fs::metadata(&path).unwrap().file_attributes() & !FILE_ATTRIBUTE_NORMAL,
                attributes | FILE_ATTRIBUTE_ARCHIVE,
                "second save must retain the archive marker and other attributes"
            );
        }
    }

    #[test]
    fn rejects_external_content_change_of_the_same_length() {
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("source.63");
        fs::write(&path, "000200").unwrap();
        let (mut doc, source) = LocalDocument::open(path.clone()).unwrap();
        assert_eq!(source, "000200");
        fs::write(&path, "210200").unwrap();
        assert!(doc.save("101200").is_err());
        assert_eq!(fs::read_to_string(&path).unwrap(), "210200");
        // No failed save may reset the expected snapshot.
        assert!(doc.save("102200").is_err());
    }

    #[test]
    fn rejects_external_replacement_even_with_identical_bytes() {
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("source.63");
        fs::write(&path, "000200").unwrap();
        let (mut doc, _) = LocalDocument::open(path.clone()).unwrap();
        let other = dir.path().join("other.63");
        fs::write(&other, "000200").unwrap();
        fs::remove_file(&path).unwrap();
        fs::rename(&other, &path).unwrap();
        assert!(doc.save("101200").is_err());
        assert_eq!(fs::read_to_string(&path).unwrap(), "000200");
    }

    #[test]
    fn rejects_deleted_document_without_recreating_it() {
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("source.63");
        fs::write(&path, "000200").unwrap();
        let (mut doc, _) = LocalDocument::open(path.clone()).unwrap();
        fs::remove_file(&path).unwrap();
        assert!(doc.save("101200").is_err());
        assert!(!path.exists());
    }

    #[test]
    fn normal_and_save_as_refresh_the_snapshot_after_success() {
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("source.63");
        fs::write(&path, "000200").unwrap();
        let (mut doc, _) = LocalDocument::open(path.clone()).unwrap();
        doc.save("101200").unwrap();
        doc.save("102200").unwrap();
        assert_eq!(fs::read_to_string(&path).unwrap(), "102200");

        let other = dir.path().join("copy.63");
        let mut doc = LocalDocument::save_as(other.clone(), "210200").unwrap();
        doc.save("211200").unwrap();
        assert_eq!(fs::read_to_string(&path).unwrap(), "102200");
        assert_eq!(fs::read_to_string(&other).unwrap(), "211200");
        fs::write(&other, "100200").unwrap();
        assert!(doc.save("101200").is_err());
        assert_eq!(fs::read_to_string(&other).unwrap(), "100200");
    }

    #[cfg(unix)]
    #[test]
    fn rejects_fifo_and_symlink_and_directory_without_waiting() {
        use std::os::unix::fs::symlink;
        use std::sync::mpsc;
        use std::time::Duration;
        let dir = tempfile::tempdir().unwrap();
        let fifo = dir.path().join("pipe.63");
        assert!(std::process::Command::new("mkfifo")
            .arg(&fifo)
            .status()
            .unwrap()
            .success());
        let link = dir.path().join("link.63");
        symlink(&fifo, &link).unwrap();
        let folder = dir.path().join("folder.63");
        fs::create_dir(&folder).unwrap();
        let regular = dir.path().join("regular.63");
        fs::write(&regular, "000200").unwrap();
        for path in [fifo, link, folder] {
            let (tx, rx) = mpsc::channel();
            std::thread::spawn(move || {
                let _ = tx.send(read_source(&path).is_err());
            });
            assert!(rx
                .recv_timeout(Duration::from_secs(2))
                .expect("opening a special file blocked"));
        }
        assert_eq!(read_source(&regular).unwrap().source, "000200");
    }
    #[test]
    fn picker_cancellation_and_failed_save_as_keep_previous_document() {
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("source.63");
        fs::write(&path, "000200").unwrap();
        let mut files = DocumentFiles::default();
        files.open(Some(path.clone())).unwrap();
        assert!(files.has_current());
        assert_eq!(files.save_as(None, "101200").unwrap(), None);
        assert_eq!(files.open(None).unwrap(), None);
        assert!(files
            .save_as(Some(path.with_extension("txt")), "101200")
            .is_err());
        files.save("101200").unwrap();
        assert_eq!(fs::read_to_string(&path).unwrap(), "101200");

        files.clear();
        assert!(!files.has_current());
        assert!(files.save("102200").is_err());
        assert_eq!(fs::read_to_string(&path).unwrap(), "101200");
    }

    #[test]
    fn source_limit_counts_utf8_bytes_and_preserves_previous_document() {
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("source.63");
        let prefix = " ".repeat(MAX_SOURCE as usize - 3);
        let source = prefix.clone() + "あ";
        let mut doc = LocalDocument::save_as(path.clone(), &source).unwrap();
        assert_eq!(read_source(&path).unwrap().source, source);
        assert!(doc.save(&(source.clone() + " ")).is_err());
        assert_eq!(fs::read_to_string(&path).unwrap(), source);
        let below = prefix + "é";
        doc.save(&below).unwrap();
        assert_eq!(read_source(&path).unwrap().source, below);
    }
    #[test]
    fn invalid_or_oversized_external_content_is_not_overwritten() {
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("source.63");
        fs::write(&path, "000200").unwrap();
        let (mut doc, _) = LocalDocument::open(path.clone()).unwrap();
        for bytes in [vec![0xff], vec![b'0'; MAX_SOURCE as usize + 1]] {
            fs::write(&path, &bytes).unwrap();
            assert!(doc.save("101200").is_err());
            assert_eq!(fs::read(&path).unwrap(), bytes);
        }
    }

    #[cfg(unix)]
    #[test]
    fn refuses_symlink_replacement_even_if_the_target_is_the_original_file() {
        use std::os::unix::fs::symlink;
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("source.63");
        fs::write(&path, "000200").unwrap();
        let (mut doc, _) = LocalDocument::open(path.clone()).unwrap();
        let other = dir.path().join("other.63");
        fs::rename(&path, &other).unwrap();
        symlink(&other, &path).unwrap();
        assert!(doc.save("101200").is_err());
        assert!(fs::symlink_metadata(&path).unwrap().is_symlink());
        assert_eq!(fs::read_to_string(&other).unwrap(), "000200");
    }
}
