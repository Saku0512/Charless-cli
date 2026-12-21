#![cfg_attr(target_os = "windows", windows_subsystem = "windows")]

use std::sync::{
    atomic::{AtomicBool, Ordering},
    Mutex,
};
use tauri::{AppHandle, Manager, State, WindowEvent};
use tauri_plugin_dialog::{DialogExt, MessageDialogButtons};

mod document_files;
use document_files::{DocumentFiles, Error};

#[derive(Default)]
struct Document {
    files: Mutex<DocumentFiles>,
    dirty: AtomicBool,
    confirming: AtomicBool,
}

#[tauri::command]
async fn open_document(
    app: AppHandle,
    doc: State<'_, Document>,
) -> Result<Option<(String, String)>, Error> {
    // The native picker and its result are one serialized operation. A
    // concurrent command cannot change the current backend document.
    let mut files = doc.files.try_lock().map_err(|_| "ファイル操作中です。")?;
    let Some(file) = app
        .dialog()
        .file()
        .add_filter("Charless", &["63"])
        .blocking_pick_file()
    else {
        return files.open(None);
    };
    files.open(Some(file.into_path().map_err(|e| e.to_string())?))
}

#[tauri::command]
fn close_document(doc: State<'_, Document>) -> Result<(), Error> {
    doc.files
        .try_lock()
        .map_err(|_| "ファイル操作中です。")?
        .clear();
    Ok(())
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
    let mut files = doc.files.try_lock().map_err(|_| "ファイル操作中です。")?;
    if files.has_current() && !save_as {
        return files.save(&source);
    }
    let Some(file) = app
        .dialog()
        .file()
        .add_filter("Charless", &["63"])
        .set_file_name(suggested_name(sample_name.as_deref()))
        .blocking_save_file()
    else {
        return files.save_as(None, &source);
    };
    files.save_as(Some(file.into_path().map_err(|e| e.to_string())?), &source)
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
            close_document,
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
}
