const MAX_SOURCE = 1024 * 1024;

export async function openSource(file: File) {
  if (!file.name.endsWith('.63')) throw new Error('.63 ファイルを選択してください。');
  if (file.size > MAX_SOURCE) throw new Error('1 MiB 以下のファイルを選択してください。');
  try {
    const source = new TextDecoder('utf-8', { fatal: true, ignoreBOM: true }).decode(
      await file.arrayBuffer(),
    );
    return { name: file.name, source };
  } catch {
    throw new Error('UTF-8 のファイルを読み込んでください。');
  }
}

type SaveResult =
  | { kind: 'saved'; name: string }
  | { kind: 'download-requested' }
  | { kind: 'cancelled' };

// Not all browsers expose the File System Access picker, even though the
// standard FileSystemFileHandle / WritableStream types are available.
type PickerWindow = Window & {
  showSaveFilePicker?: (options: {
    suggestedName: string;
    types: { description: string; accept: Record<string, string[]> }[];
    excludeAcceptAllOption: boolean;
  }) => Promise<FileSystemFileHandle>;
};

export function supportsSavePicker() {
  return typeof (window as PickerWindow).showSaveFilePicker === 'function';
}

export async function saveSource(name: string, source: string): Promise<SaveResult> {
  const blob = new Blob([source], { type: 'text/plain;charset=utf-8' });
  if (blob.size > MAX_SOURCE) throw new Error('保存できるソースは 1 MiB までです。');
  if (supportsSavePicker()) {
    let handle: FileSystemFileHandle;
    try {
      // Call the picker while the user's click or shortcut still has transient
      // activation. Asking for a destination each time also avoids silently
      // overwriting a previously exported file.
      handle = await (window as PickerWindow).showSaveFilePicker!({
        suggestedName: name,
        types: [{ description: 'Charless', accept: { 'text/plain': ['.63'] } }],
        excludeAcceptAllOption: true,
      });
    } catch (err) {
      if (err instanceof DOMException && err.name === 'AbortError') return { kind: 'cancelled' };
      throw err;
    }
    if (!handle.name.endsWith('.63')) throw new Error('.63 ファイルを選択してください。');
    const stream = await handle.createWritable();
    try {
      await stream.write(blob);
      await stream.close();
    } catch (err) {
      // Closing commits the staged contents. On failure, discard the staged
      // write where the browser still allows it; never report a saved file.
      try { await stream.abort(); } catch { /* Already errored or closed. */ }
      throw err;
    }
    return { kind: 'saved', name: handle.name };
  }
  const link = document.createElement('a');
  link.href = URL.createObjectURL(blob);
  link.download = name;
  link.click();
  setTimeout(() => URL.revokeObjectURL(link.href), 1000);
  // An anchor click is only a request: the browser may block or cancel it.
  return { kind: 'download-requested' };
}
