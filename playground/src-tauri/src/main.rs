#![cfg_attr(target_os = "windows", windows_subsystem = "windows")]

use std::fs::{self, File};
use std::io::{Read, Write};
use std::path::{Path, PathBuf};
use std::sync::{
    atomic::{AtomicBool, Ordering},
    Mutex,
};
use tauri::{AppHandle, Manager, State, WindowEvent};
use tauri_plugin_dialog::{DialogExt, MessageDialogButtons};

const MAX_SOURCE: u64 = 1024 * 1024;
type Error = String;

#[derive(Default)]
struct Document {
    path: Mutex<Option<PathBuf>>,
    dirty: AtomicBool,
    confirming: AtomicBool,
}

fn check(path: &Path) -> Result<String, Error> {
    if path.extension().and_then(|ext| ext.to_str()) != Some("63") {
        return Err(".63 ファイルを選択してください。".into());
    }
    Ok(path.file_name().unwrap().to_string_lossy().into_owned())
}

fn read_source(path: &Path) -> Result<String, Error> {
    check(path)?;
    let file = File::open(path).map_err(|e| e.to_string())?;
    if !file.metadata().map_err(|e| e.to_string())?.is_file() {
        return Err("通常のファイルを選択してください。".into());
    }
    let mut bytes = Vec::new();
    file.take(MAX_SOURCE + 1)
        .read_to_end(&mut bytes)
        .map_err(|e| e.to_string())?;
    if bytes.len() as u64 > MAX_SOURCE {
        return Err("1 MiB 以下のファイルを選択してください。".into());
    }
    String::from_utf8(bytes).map_err(|_| "UTF-8 のファイルを選択してください。".into())
}

fn write_source(path: &Path, source: &str) -> Result<(), Error> {
    check(path)?;
    if source.len() as u64 > MAX_SOURCE {
        return Err("保存できるソースは 1 MiB までです。".into());
    }
    // Keep the existing file intact if writing fails. Stage beside the destination.
    let parent = path.parent().ok_or("保存先が無効です。")?;
    let mut temp = tempfile::NamedTempFile::new_in(parent).map_err(|e| e.to_string())?;
    if let Ok(meta) = fs::symlink_metadata(path) {
        if !meta.is_file() || meta.permissions().readonly() {
            return Err("書き込み可能な通常のファイルを選択してください。".into());
        }
        temp.as_file()
            .set_permissions(meta.permissions())
            .map_err(|e| e.to_string())?;
    }
    temp.write_all(source.as_bytes())
        .map_err(|e| e.to_string())?;
    temp.as_file().sync_all().map_err(|e| e.to_string())?;
    temp.persist(path).map_err(|e| e.to_string())?;
    Ok(())
}

#[tauri::command]
async fn open_document(
    app: AppHandle,
    doc: State<'_, Document>,
) -> Result<Option<(String, String)>, Error> {
    let Some(file) = app
        .dialog()
        .file()
        .add_filter("Charless", &["63"])
        .blocking_pick_file()
    else {
        return Ok(None);
    };
    let path = file.into_path().map_err(|e| e.to_string())?;
    let name = check(&path)?;
    let source = read_source(&path)?;
    *doc.path.lock().unwrap() = Some(path);
    Ok(Some((name, source)))
}

// A suggested sample name may never specify a directory.
fn suggested_name(sample: Option<&str>) -> &str {
    sample
        .filter(|name| {
            name.strip_suffix(".63")
                .is_some_and(|stem| stem.len() == 3 && stem.bytes().all(|b| b.is_ascii_digit()))
        })
        .unwrap_or("untitled.63")
}

// No path comes from the renderer. Only a native picker can grant a new destination.
#[tauri::command]
async fn save_document(
    app: AppHandle,
    doc: State<'_, Document>,
    source: String,
    save_as: bool,
    sample_name: Option<String>,
) -> Result<Option<String>, Error> {
    let current = doc.path.lock().unwrap().clone();
    let path = match current {
        Some(path) if !save_as => path,
        _ => {
            let Some(file) = app
                .dialog()
                .file()
                .add_filter("Charless", &["63"])
                .set_file_name(suggested_name(sample_name.as_deref()))
                .blocking_save_file()
            else {
                return Ok(None);
            };
            file.into_path().map_err(|e| e.to_string())?
        }
    };
    let name = check(&path)?;
    write_source(&path, &source)?;
    *doc.path.lock().unwrap() = Some(path);
    Ok(Some(name))
}

#[tauri::command]
fn dirty(doc: State<'_, Document>, value: bool) {
    doc.dirty.store(value, Ordering::SeqCst);
}

#[tauri::command]
async fn discard_changes(app: AppHandle) -> bool {
    app.dialog()
        .message("保存していない編集内容を破棄しますか？")
        .buttons(MessageDialogButtons::OkCancel)
        .blocking_show()
}

// The installed application reports a result only after the bundled WebView
// and worker have run the actual Hello, World! program.
#[tauri::command]
fn sample_finished(app: AppHandle, ok: bool) {
    if std::env::args_os().nth(1).as_deref() == Some(std::ffi::OsStr::new("--smoke-test")) {
        app.exit(if ok { 0 } else { 1 });
    }
}

fn confirm_quit(app: &AppHandle) {
    if app
        .state::<Document>()
        .confirming
        .swap(true, Ordering::SeqCst)
    {
        return;
    }
    let handle = app.clone();
    app.dialog()
        .message("保存していない編集内容を破棄して終了しますか？")
        .buttons(MessageDialogButtons::OkCancel)
        .show(move |ok| {
            let doc = handle.state::<Document>();
            if ok {
                doc.dirty.store(false, Ordering::SeqCst);
                handle.exit(0);
            } else {
                doc.confirming.store(false, Ordering::SeqCst);
            }
        });
}

fn main() {
    tauri::Builder::default()
        .plugin(tauri_plugin_dialog::init())
        .manage(Document::default())
        .invoke_handler(tauri::generate_handler![
            open_document,
            save_document,
            dirty,
            discard_changes,
            sample_finished
        ])
        .on_window_event(|window, event| {
            if let WindowEvent::CloseRequested { api, .. } = event {
                if window.state::<Document>().dirty.load(Ordering::SeqCst) {
                    api.prevent_close();
                    confirm_quit(window.app_handle());
                }
            }
        })
        .build(tauri::generate_context!())
        .expect("Charless failed to start")
        .run(|app, event| {
            // The macOS Quit menu can bypass the window close request.
            if let tauri::RunEvent::ExitRequested { api, .. } = event {
                if app.state::<Document>().dirty.load(Ordering::SeqCst) {
                    api.prevent_exit();
                    confirm_quit(app);
                }
            }
        });
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn suggests_only_numeric_sample_names() {
        assert_eq!(suggested_name(Some("003.63")), "003.63");
        for name in [None, Some("../003.63"), Some("abc.63"), Some("003.txt")] {
            assert_eq!(suggested_name(name), "untitled.63");
        }
    }

    #[test]
    fn preserves_bytes_and_failed_save() {
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("例 1.63");
        let source = "\u{feff}900200 日本語\r\n000200\n";
        write_source(&path, source).unwrap();
        assert_eq!(read_source(&path).unwrap(), source);
        assert!(write_source(&path, &"0".repeat(MAX_SOURCE as usize + 1)).is_err());
        assert_eq!(read_source(&path).unwrap(), source);
        write_source(&path, "000").unwrap();
        assert_eq!(read_source(&path).unwrap(), "000");
        assert!(write_source(&path.with_extension("txt"), "000").is_err());
        fs::write(&path, [0xff]).unwrap();
        assert!(read_source(&path).is_err());
        fs::write(&path, vec![b'0'; MAX_SOURCE as usize + 1]).unwrap();
        assert!(read_source(&path).is_err());
    }
}
