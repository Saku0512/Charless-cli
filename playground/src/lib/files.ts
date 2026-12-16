export async function openSource(file: File) {
  if (!file.name.endsWith('.63')) throw new Error('.63 ファイルを選択してください。');
  if (file.size > 1024 * 1024) throw new Error('1 MiB 以下のファイルを選択してください。');
  try {
    const source = new TextDecoder('utf-8', { fatal: true, ignoreBOM: true }).decode(
      await file.arrayBuffer(),
    );
    return { name: file.name, source };
  } catch {
    throw new Error('UTF-8 のファイルを読み込んでください。');
  }
}

export function saveSource(name: string, source: string) {
  const link = document.createElement('a');
  link.href = URL.createObjectURL(new Blob([source], { type: 'text/plain;charset=utf-8' }));
  link.download = name;
  link.click();
  setTimeout(() => URL.revokeObjectURL(link.href), 1000);
}
