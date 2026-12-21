<script lang="ts">
  import { onMount, tick } from 'svelte';
  import { asset } from '$app/paths';
  import {
    ArrowUpRight,
    BookOpen,
    Bug,
    Check,
    ChevronDown,
    CircleAlert,
    Copy,
    Cpu,
    Download,
    FilePlus2,
    Save,
    SaveAll,
    FileCode2,
    FolderOpen,
    Keyboard,
    Layers,
    Maximize2,
    Minimize2,
    Moon,
    Pause,
    Play,
    RotateCcw,
    Send,
    ShieldCheck,
    Square,
    StepForward,
    Sun,
    Terminal,
    TextCursorInput,
    Trash2,
  } from '@lucide/svelte';
  import { type Instruction, createEditor, instructionAt, sourceInstructions } from '../lib/editor';
  import { diagnostic } from '../lib/diagnostic';
  import { samples } from '../lib/samples';
  import { openSource, saveSource, supportsSavePicker } from '../lib/files';
  import { invoke, isTauri } from '@tauri-apps/api/core';
  import MemoryInspector from '../lib/MemoryInspector.svelte';
  import wasmUrl from '../lib/charless.wasm?url';
  import VmWorker from '../lib/vm.worker.ts?worker&inline';
  import type { MemoryPage, MemoryView, StackSummary } from '../lib/memory';
  import type { VmCommand, VmEvent } from '../lib/vm';
  import './playground.css';

  type DocumentInfo = { name: string; local?: boolean };
  type SourceFile = DocumentInfo & { source: string; stdin?: string };
  type VmClient = Pick<Worker, 'terminate' | 'onerror'> & {
    postMessage(command: VmCommand): void;
    onmessage: ((event: MessageEvent<VmEvent>) => void) | null;
  };

  let desktop = false,
    busy = false,
    savePicker = false,
    initialRun = true;
  $: if (desktop) invoke('dirty', { value: modified });

  const repo = 'https://github.com/Saku0512/Charless-cli';
  const labels = {
    ready: '待機中',
    starting: '準備中',
    running: '実行中',
    paused: '一時停止中',
    breakpoint: 'ブレークポイントで停止',
    done: '正常終了',
    stopped: '停止',
    waiting: '入力待ち',
    error: 'エラー',
    limit: '出力上限',
    failed: '実行失敗',
    unavailable: '読み込み失敗',
  };
  type Status = keyof typeof labels;
  const problems: Partial<Record<Status, string>> = {
    limit: '出力が 1 MiB に達したため停止しました。',
    unavailable: 'VM を読み込めません。接続を確認して再実行してください。',
    failed: 'VM が停止しました。メモリ使用量や入力内容を確認してください。',
  };
  let file: DocumentInfo = samples[0];
  let source = samples[0].source;
  let stdin = '';
  let output = '';
  let status: Status = 'ready';
  let elapsed = 0;
  let fault: ReturnType<typeof diagnostic> | null = null;
  let worker: VmClient | null = null;
  let wasm: ArrayBuffer | null | undefined;
  let wasmDownload: AbortController | undefined;
  let editor: ReturnType<typeof createEditor>;
  let editorHost: HTMLDivElement;
  let debugging = false;
  let instructions: Instruction[] = [];
  let breakpoints = new Set<number>();
  let currentInstruction: Instruction | null = null;
  let memory: MemoryPage | undefined;
  let inspectionId = 0;
  let inspecting = false;
  let stack: StackSummary | null = null;
  let chooser: HTMLDetailsElement;
  let upload: HTMLInputElement;
  let inputReply: HTMLTextAreaElement;
  let stepButton: HTMLButtonElement;
  let consoleView: HTMLDivElement;
  let reply = '';
  let copied = '';
  let toast = '';
  let line = 1,
    column = 1,
    cursorOffset = 0,
    apple = false,
    dark = false,
    expanded = false;
  let timer: ReturnType<typeof setTimeout>;
  let saved = source;
  let openGeneration = 0;
  let documentGeneration = 0;
  type PendingWebSave = { generation: number; snapshot: string };
  let pendingWebSave: PendingWebSave | null = null;
  $: modified = differsFromSaved(source, saved, documentGeneration, pendingWebSave);
  $: executing = ['starting', 'running', 'waiting'].includes(status);
  $: paused = status === 'paused' || status === 'breakpoint';
  $: active = executing || paused;
  $: cursorInstruction = instructionAt(instructions, cursorOffset);
  $: bytes = new TextEncoder().encode(source).length;
  $: shortcut = apple ? '⌘' : 'Ctrl';

  function inspect(view: MemoryView) {
    if (!worker || status === 'running') return;
    inspecting = true;
    worker.postMessage({ type: 'inspect', id: ++inspectionId, view });
  }

  function stop(next: Status = 'stopped') {
    // Retry both HTTP failures and rejected modules without the HTTP cache.
    // VM execution errors leave a working binary available for the next run.
    if (next === 'unavailable') wasm = null;
    // The download runs on the main thread and outlives worker.terminate().
    wasmDownload?.abort();
    wasmDownload = undefined;
    worker?.terminate();
    worker = null;
    memory = undefined;
    inspecting = false;
    status = next;
  }

  function stopExecution() {
    // A completed debug run retains a live worker for final inspection.
    // Closing it must not turn the successful result or diagnostic into a
    // user-interrupted run, nor discard breakpoints for the next debug run.
    stop(active ? 'stopped' : status);
    currentInstruction = stack = null;
    editor.execution(null);
  }

  function reset(edited = false) {
    stop('ready');
    debugging = false;
    instructions = [];
    currentInstruction = stack = null;
    if (edited) breakpoints = new Set();
    else if (editor) {
      editor.highlight();
      editor.instructions([]);
      editor.breakpoints([], []);
      editor.execution(null);
    }
    output = '';
    elapsed = 0;
    reply = '';
    fault = null;
  }

  function mountEditor() {
    editor?.destroy();
    line = column = 1;
    cursorOffset = 0;
    editor = createEditor(
      editorHost,
      source,
      (next) => {
        if (!desktop) invalidateOpen();
        source = next;
        reset(true);
      },
      (l, c, offset) => {
        line = l;
        column = c;
        cursorOffset = offset;
      },
      toggleBreakpoint,
    );
  }

  function invalidateOpen() {
    // A newer selection, cancellation or edit supersedes a pending Web read.
    return ++openGeneration;
  }

  function differsFromSaved(
    current: string, baseline: string, generation: number, pending: PendingWebSave | null,
  ) {
    // Until close succeeds, either the confirmed baseline or the outgoing
    // snapshot may be the durable contents (the picker can target the file
    // we opened). Undoing to the baseline is not necessarily a clean edit.
    return current !== baseline || (pending?.generation === generation && current !== pending.snapshot);
  }

  function safeToReplaceWeb() {
    // A file selected while the outgoing snapshot is staged could be the
    // very file being written. Browser file inputs expose no stable identity
    // that can be compared with the pending save picker handle.
    return !pendingWebSave && (!differsFromSaved(source, saved, documentGeneration, pendingWebSave) ||
      confirm('保存していない編集内容を破棄しますか？'));
  }

  function loadFile(next: SourceFile) {
    documentGeneration++;
    chooser.open = false;
    reset();
    breakpoints = new Set();
    file = next;
    saved = source = next.source;
    stdin = next.stdin ?? '';
    mountEditor();
  }

  async function replace(next?: SourceFile) {
    if (busy) return;
    if (!desktop) {
      invalidateOpen();
      if (next && safeToReplaceWeb()) loadFile(next);
      return;
    }
    busy = true;
    try {
      if (source !== saved && !(await invoke<boolean>('discard_changes'))) return;
      if (next) {
        await invoke('close_document');
        loadFile(next);
      } else {
        const picked = await invoke<[string, string] | null>('open_document');
        if (picked) loadFile({ name: picked[0], source: picked[1], local: true });
      }
    } catch (err) {
      notify(String(err));
    } finally {
      busy = false;
    }
  }

  function newFile() {
    return replace({ name: 'untitled.63', source: '' });
  }

  function notify(message: string) {
    clearTimeout(timer);
    toast = message;
    timer = setTimeout(() => {
      toast = '';
      copied = '';
    }, 2200);
  }

  function chooseFile() {
    if (desktop) return replace();
    if (pendingWebSave) return;
    invalidateOpen();
    upload.click();
  }

  async function open() {
    if (desktop) return;
    const request = invalidateOpen();
    const picked = upload.files?.[0];
    upload.value = '';
    if (!picked || pendingWebSave) return;
    try {
      const next = await openSource(picked);
      if (request === openGeneration && safeToReplaceWeb()) loadFile(next);
    } catch (err) {
      if (request === openGeneration) notify(err instanceof Error ? err.message : String(err));
    }
  }

  async function save(saveAs = false) {
    if (busy || pendingWebSave) return;
    if (desktop) {
      busy = true;
      try {
        const snapshot = source;
        const options = {
          source: snapshot,
          saveAs: saveAs || !file.local,
          ...(samples.some((sample) => sample === file) ? { sampleName: file.name } : {}),
        };
        const name = await invoke<string | null>('save_document', options);
        if (name) {
          file = { name, local: true };
          saved = snapshot;
          notify(name + ' を保存しました');
        }
      } catch (err) {
        notify(String(err));
      } finally {
        busy = false;
      }
      return;
    }
    invalidateOpen();
    const generation = documentGeneration;
    const snapshot = source;
    pendingWebSave = { generation, snapshot };
    chooser.open = false;
    try {
      const result = await saveSource(file.name, snapshot);
      // The editor stays usable while a Web write is pending. Only the same
      // document can adopt this snapshot, and subsequent edits remain dirty.
      if (generation !== documentGeneration) return;
      if (result.kind === 'saved') {
        if (file.name !== result.name) file = { name: result.name };
        saved = snapshot;
        notify(result.name + ' を保存しました');
      } else if (result.kind === 'download-requested') {
        notify('ダウンロードを要求しました。保存の完了は確認できません。');
      } else {
        notify('保存をキャンセルしました');
      }
    } catch (err) {
      if (generation === documentGeneration) notify(err instanceof Error ? err.message : String(err));
    } finally {
      pendingWebSave = null;
    }
  }

  async function copy(text: string, target: 'source' | 'output' | 'diagnostic') {
    try {
      await navigator.clipboard.writeText(text);
      copied = target;
      notify('コピーしました');
    } catch {
      notify('コピーできませんでした。ブラウザの設定を確認してください。');
    }
  }

  async function start(debug = false) {
    expanded = false;
    reset();
    debugging = debug;
    status = debug ? 'starting' : 'running';
    const current: VmClient = new VmWorker();
    worker = current;
    const first = initialRun;
    initialRun = false;
    function report(ok: boolean) {
      if (desktop && first) invoke('sample_finished', { ok });
    }
    current.onerror = () => {
      report(false);
      if (worker === current) stop('failed');
    };
    current.onmessage = async ({ data }) => {
      if (worker !== current) return;
      if (data.type === 'memory') {
        // All actions run in order, but only render the latest requested view.
        if (data.id !== inspectionId) return;
        inspecting = false;
        memory = data.memory;
        return;
      }
      if (data.type === 'unavailable' || data.type === 'failed') {
        stop(data.type);
        currentInstruction = stack = null;
        editor.execution(null);
        report(false);
        return;
      }
      output += data.text;
      elapsed += data.time;
      status = data.type;
      if (data.instructions) {
        instructions = sourceInstructions(source, data.instructions);
        editor.instructions(instructions);
        editor.breakpoints(instructions, breakpoints);
      }
      if (debug && data.type !== 'running') {
        currentInstruction = data.current === undefined ? null : instructions[data.current];
        stack = data.stack ?? null;
        memory = data.memory;
        editor.execution(currentInstruction);
      }
      if (status === 'error') {
        fault = diagnostic(source, data);
        editor.highlight(fault.offset);
      }
      if (!['running', 'waiting', 'paused', 'breakpoint'].includes(status)) {
        // Keep the final VM readable after HALT or a runtime error. Reset,
        // editing, a new run and unmount still terminate the worker.
        if (!data.memory) stop(status);
        report(status === 'done' && output === 'Hello, World!\n');
      }
      await tick();
      if (worker === current && status === 'waiting') inputReply?.focus();
      if (consoleView) consoleView.scrollTop = consoleView.scrollHeight;
    };
    try {
      // Keep this tab's matching binary even if a deployment replaces the site.
      // Each worker receives a copy and creates its own VM.
      if (!wasm) {
        wasmDownload = new AbortController();
        const response = await fetch(wasmUrl, {
          signal: wasmDownload.signal,
          cache: wasm === null ? 'reload' : 'default',
        });
        if (!response.ok) throw new Error('load');
        const binary = await response.arrayBuffer();
        if (worker !== current) return;
        wasmDownload = undefined;
        wasm = binary;
      }
      if (worker === current) current.postMessage({
        type: 'start', source, stdin, wasm, debug, breakpoints: [...breakpoints],
      });
    } catch {
      if (worker !== current) return;
      stop('unavailable');
      report(false);
    }
  }

  function run() {
    return start();
  }

  async function startDebug() {
    start(true);
    await tick();
    stepButton?.focus();
  }

  function debugCommand(type: 'step' | 'continue' | 'pause') {
    if (type === 'pause') {
      if (status === 'running') worker?.postMessage({ type });
    } else if (paused) {
      currentInstruction = stack = null;
      editor.execution(null);
      status = 'running';
      worker?.postMessage({ type });
    }
  }

  function toggleBreakpoint(index: number) {
    if (!debugging || !instructions[index] || instructions[index].from === instructions[index].to) return;
    const next = new Set(breakpoints);
    if (next.has(index)) next.delete(index);
    else next.add(index);
    breakpoints = next;
    editor.breakpoints(instructions, breakpoints);
    worker?.postMessage({ type: 'breakpoints', breakpoints: [...next] });
  }

  // Match bridge.c/VM tokenization, not JavaScript's wider Unicode whitespace set.
  // Non-ASCII space characters are invalid tokens and must reach the VM.
  const hasInputToken = (text: string) => /[^ \t\r\n\v\f]/.test(text);

  function resume() {
    if (!worker || !hasInputToken(reply) || status !== 'waiting') return;
    stdin += (stdin && !/[ \t\r\n\v\f]$/.test(stdin) ? '\n' : '') + reply;
    currentInstruction = stack = null;
    editor.execution(null);
    worker.postMessage({ type: 'input', stdin: reply });
    status = 'running';
    reply = '';
  }

  function editableDropTarget(target: EventTarget | null) {
    return (target instanceof HTMLElement && target.isContentEditable) ||
      ((target instanceof HTMLTextAreaElement || target instanceof HTMLInputElement) &&
        !target.disabled && !target.readOnly);
  }

  function guardDesktopDrop(event: DragEvent) {
    if (!desktop) return;
    const types = Array.from(event.dataTransfer?.types ?? []);
    // File/URL drops can navigate native WebViews. Permit only normal text
    // dragging into an editable control, not navigation or file loading.
    if (!editableDropTarget(event.target) || !types.includes('text/plain') ||
        types.some((type) => type !== 'text/plain' && type !== 'text/html')) {
      event.preventDefault();
      event.stopPropagation();
      if (event.dataTransfer) event.dataTransfer.dropEffect = 'none';
    }
  }

  function key(event: KeyboardEvent) {
    if (
      desktop &&
      (['F5', 'BrowserRefresh', 'BrowserBack', 'BrowserForward'].includes(event.key) ||
        ((event.metaKey || event.ctrlKey) && event.key.toLowerCase() === 'r') ||
        (event.altKey && ['ArrowLeft', 'ArrowRight'].includes(event.key) && !editableDropTarget(event.target)))
    ) {
      event.preventDefault();
      return;
    }
    if (busy || event.isComposing) return;
    if (event.key === 'Escape') {
      chooser.open = false;
      if (active || memory) stopExecution();
      expanded = false;
      return;
    }
    if (!event.metaKey && !event.ctrlKey) return;
    if (event.key === 'Enter') {
      event.preventDefault();
      event.stopPropagation();
      // This capture handler runs before the page field's keydown. Commit
      // its change now so the worker receives inspect before continue/input.
      if (event.target instanceof HTMLInputElement && event.target.type === 'number') {
        event.target.blur();
      }
      if (status === 'waiting') resume();
      else if (paused) debugCommand('continue');
      else if (!active) run();
    } else if (event.key.toLowerCase() === 's') {
      event.preventDefault();
      save(event.shiftKey);
    } else if (desktop && event.key.toLowerCase() === 'o') {
      event.preventDefault();
      replace();
    } else if (desktop && event.key.toLowerCase() === 'n') {
      event.preventDefault();
      newFile();
    }
  }

  onMount(() => {
    desktop = isTauri();
    savePicker = !desktop && supportsSavePicker();
    apple = /Mac|iPhone|iPad/.test(navigator.platform);
    try {
      dark = localStorage.getItem('charless-theme') === 'dark';
    } catch {
      /* Storage may be disabled. */
    }
    mountEditor();
    run();
    return () => {
      invalidateOpen();
      documentGeneration++;
      stop();
      editor.destroy();
      clearTimeout(timer);
    };
  });

  function toggleTheme() {
    dark = !dark;
    try {
      localStorage.setItem('charless-theme', dark ? 'dark' : 'light');
    } catch {
      /* Keep the current tab's theme. */
    }
  }
</script>

<svelte:head>
  <title>Charless {desktop ? 'Desktop' : 'Playground'}</title>
  <meta
    name="description"
    content="数字だけのプログラミング言語 Charless をブラウザで編集・実行できます。"
  />
</svelte:head>
<svelte:window
  on:keydown|capture={key}
  on:contextmenu|capture={(event) => {
    // Even the production WebKit context menu exposes Reload, bypassing
    // the keyboard guard and native dirty-document close confirmation.
    // Other WebView runtimes may expose different navigation actions.
    if (desktop) event.preventDefault();
  }}
  on:dragover|capture={guardDesktopDrop}
  on:drop|capture={guardDesktopDrop}
  on:click={(e) => {
    if (e.target instanceof Node && !chooser.contains(e.target)) chooser.open = false;
  }}
  on:beforeunload={(event) => {
    // Even a clean snapshot may be exporting a new copy; navigation can
    // interrupt that write before the browser confirms its completion.
    if (pendingWebSave || differsFromSaved(source, saved, documentGeneration, pendingWebSave)) {
      event.preventDefault();
      event.returnValue = true;
    }
  }}
/>

<div class="shell" class:dark class:expanded>
  <header>
    <div class="wrap top">
      <h1>
        <img src={asset('mark.svg')} width="37" height="37" alt="" />Charless
        <span>{desktop ? 'Desktop' : 'Playground'}</span>
      </h1>
      <nav>
        <a
          href="{repo}/blob/main/command-set.md"
          target="_blank"
          rel="noreferrer"
          aria-label="言語仕様"
        >
          <BookOpen size={17} /><span>言語仕様</span><ArrowUpRight size={14} />
        </a>
        <a href={repo} target="_blank" rel="noreferrer" aria-label="GitHub">
          <svg width="19" height="19" viewBox="0 0 24 24" fill="currentColor" aria-hidden="true">
            <path
              d="M12 .5a12 12 0 0 0-3.79 23.39c.6.11.82-.26.82-.58v-2.25c-3.34.72-4.04-1.42-4.04-1.42-.55-1.39-1.33-1.75-1.33-1.75-1.09-.75.08-.73.08-.73 1.2.09 1.84 1.24 1.84 1.24 1.07 1.83 2.81 1.3 3.5.99.11-.78.42-1.31.76-1.61-2.67-.31-5.47-1.34-5.47-5.94 0-1.31.47-2.39 1.24-3.23-.12-.3-.54-1.52.12-3.18 0 0 1.01-.32 3.3 1.23a11.5 11.5 0 0 1 6 0c2.29-1.55 3.3-1.23 3.3-1.23.66 1.66.24 2.88.12 3.18.77.84 1.24 1.92 1.24 3.23 0 4.61-2.81 5.63-5.48 5.93.43.38.81 1.11.81 2.23v3.31c0 .32.22.7.83.58A12 12 0 0 0 12 .5Z"
            />
          </svg><span>GitHub</span>
        </a>
        <button
          class="icon theme"
          on:click={toggleTheme}
          title={dark ? 'ライトテーマ' : 'ダークテーマ'}
        >
          {#if dark}<Sun size={19} />{:else}<Moon size={18} />{/if}
        </button>
      </nav>
    </div>
  </header>

  <main class="wrap" inert={busy}>
    <div class="toolbar">
      <details bind:this={chooser}>
        <summary aria-disabled={!!pendingWebSave} on:click={(event) => {
          if (pendingWebSave) event.preventDefault();
        }}><Layers size={18} />サンプル<ChevronDown size={15} /></summary>
        <div class="menu">
          {#each samples as sample}
            <button disabled={!!pendingWebSave} on:click={() => replace(sample)}>
              <span>{sample.title}<small>{sample.name}</small></span>
              {#if file === sample}<Check size={16} />{/if}
            </button>
          {/each}
        </div>
      </details>
      <div class="files">
        <input hidden type="file" accept=".63" disabled={!!pendingWebSave}
          bind:this={upload} on:change={open} on:cancel={invalidateOpen} />
        {#if desktop}
          <button title="新規作成" disabled={busy} on:click={newFile}>
            <FilePlus2 size={17} /><span>新規</span>
          </button>
        {/if}
        <button title="開く" disabled={busy || !!pendingWebSave} on:click={chooseFile}>
          <FolderOpen size={18} /><span>開く</span>
        </button>
        <button title="保存" aria-label={pendingWebSave ? '保存中' : '保存'} aria-busy={!!pendingWebSave}
          disabled={busy || !!pendingWebSave} on:click={() => save()}>
          {#if desktop || savePicker}<Save size={17} />{:else}<Download size={17} />{/if}
          <span>{pendingWebSave ? '保存中' : '保存'}</span>
        </button>
        {#if desktop}
          <button class="save-as" title="名前を付けて保存" disabled={busy} on:click={() => save(true)}>
            <SaveAll size={17} /><span>名前を付けて保存</span>
          </button>
        {/if}
      </div>
      <div class="actions">
        <button
          class="stop"
          disabled={!active && !memory}
          on:click={stopExecution}
          title="停止 (Esc)"
          aria-label="停止"
        >
          <Square size={13} fill="currentColor" /><span>停止</span>
        </button>
        {#if !debugging}
          <button
            class="debug-start"
            on:click={startDebug}
            disabled={executing}
            title="デバッグ開始"
            aria-label="デバッグ開始"
          >
            <Bug size={17} /><span>デバッグ開始</span>
          </button>
        {/if}
        <button class="run" on:click={run} disabled={executing} aria-label="実行">
          <Play size={16} fill="currentColor" />実行 <kbd>{shortcut} ↵</kbd>
        </button>
      </div>
    </div>

    {#if debugging}
      <div class="debug-bar" role="group" aria-label="デバッグ操作">
        <button bind:this={stepButton} aria-disabled={!paused} on:click={() => debugCommand('step')}>
          <StepForward size={16} />1ステップ
        </button>
        <button aria-disabled={!paused} on:click={() => debugCommand('continue')}>
          <Play size={16} />続行
        </button>
        <button aria-disabled={status !== 'running'} on:click={() => debugCommand('pause')}>
          <Pause size={16} />一時停止
        </button>
        <button on:click={() => start(true)}>
          <RotateCcw size={16} />先頭から再実行
        </button>
      </div>
      <div class="debug-location" role="status">
        {#if currentInstruction}
          <span data-current-instruction>
            {status === 'error' ? '失敗した命令' : status === 'done' ? '終了命令' : '次の命令'}
            <strong>{String(currentInstruction.opcode).padStart(3, '0')}</strong>
            ・{currentInstruction.position}{#if currentInstruction.end === currentInstruction.position}
              バイト目（ファイル末尾・暗黙の HALT）
            {:else}
              〜{currentInstruction.end - 1} バイト目
            {/if}
          </span>
          {#if stack}
            <span>スタック {stack.depth} 件{#if stack.top != null}・先頭 <code>{stack.top}</code>
              {:else if stack.topLength}・先頭 {stack.topLength} 文字{/if}</span>
          {/if}
        {/if}
      </div>
    {/if}

    <div class="workspace" class:inspecting={!!memory}>
      <section class="editor panel" aria-label="エディタ">
        <div class="bar">
          <h2>
            <FileCode2 size={18} /><span>{file.name}</span>{#if modified}<i aria-label="未保存"
              ></i>{/if}
          </h2>
          <div class="tools">
            {#if debugging}
              <button
                class="toggle-breakpoint"
                title="カーソル位置のブレークポイント"
                aria-label="カーソル位置のブレークポイント"
                aria-pressed={breakpoints.has(cursorInstruction)}
                disabled={cursorInstruction < 0}
                on:click={() => toggleBreakpoint(cursorInstruction)}
              >
                <i></i>
              </button>
            {/if}
            <button title="コードをコピー" on:click={() => copy(source, 'source')}>
              {#if copied === 'source'}<Check size={16} />{:else}<Copy size={16} />{/if}
            </button>
            <button
              title={expanded ? '縮小' : '拡大'}
              disabled={active}
              on:click={() => (expanded = !expanded)}
            >
              {#if expanded}<Minimize2 size={17} />{:else}<Maximize2 size={17} />{/if}
            </button>
          </div>
        </div>
        <div class="host" bind:this={editorHost}></div>
        <div class="editor-foot">
          <span>Ln {line}, Col {column}</span>
          <span>{bytes} bytes</span>
          <span>UTF-8</span>
        </div>
      </section>

      {#if memory}
        <MemoryInspector
          {memory}
          bind:stdin
          {active}
          running={status === 'running'}
          {inspect}
          pending={inspecting}
        />
      {:else}
        <section class="input panel">
          <div class="bar">
            <h2><TextCursorInput size={18} />標準入力 <small>stdin</small></h2>
            <div class="tools">
              <button title="入力をクリア" disabled={active || !stdin} on:click={() => (stdin = '')}>
                <Trash2 size={17} />
              </button>
            </div>
          </div>
          <textarea
            bind:value={stdin}
            readonly={active}
            aria-label="標準入力"
            spellcheck="false"
            placeholder="入力値をスペースまたは改行で区切って入力"></textarea>
        </section>
      {/if}

      <section class="output panel">
        <div class="bar">
          <h2><Terminal size={19} />標準出力 <small>stdout</small></h2>
          <div class="tools">
            <button
              title="出力をコピー"
              disabled={!output}
              on:click={() => copy(output, 'output')}
            >
              {#if copied === 'output'}<Check size={16} />{:else}<Copy size={16} />{/if}
            </button>
            <button title="出力をクリア" disabled={active || status === 'ready'} on:click={() => reset()}>
              <Trash2 size={17} />
            </button>
          </div>
        </div>
        <div class="console" bind:this={consoleView}>
          <pre aria-label="実行結果">{output}</pre>
          {#if fault}
            <div class="error" role="alert">
              <strong><CircleAlert size={16} />{fault.numeric}</strong>
              {fault.message}
              <button title="診断をコピー" on:click={() => fault && copy(fault.numeric, 'diagnostic')}>
                {#if copied === 'diagnostic'}<Check size={14} />{:else}<Copy size={14} />{/if}
                診断をコピー
              </button>
              {#if fault.position}
                <button on:click={() => fault?.offset != null && editor.jump(fault.offset)}>
                  {fault.line} 行 {fault.column} 列目（{fault.position} バイト目）<ArrowUpRight
                    size={14}
                  />
                </button>
              {/if}
            </div>
          {:else if problems[status]}
            <div class="error" role="alert">{problems[status]}</div>
          {:else if status === 'ready'}
            <p>実行結果がここに表示されます</p>
          {/if}
        </div>
        {#if status === 'waiting'}
          <form on:submit|preventDefault={resume}>
            <textarea
              bind:this={inputReply}
              bind:value={reply}
              rows="2"
              spellcheck="false"
              placeholder="追加入力して Enter"
              aria-label="追加入力"
              on:keydown={(event) => {
                if (event.key !== 'Enter' || event.shiftKey || event.isComposing) return;
                event.preventDefault();
                resume();
              }}
            ></textarea>
            <button title="送信" disabled={!hasInputToken(reply)}><Send size={17} /></button>
          </form>
        {/if}
        <div class="status" role="status" data-status={status}>
          <span><i></i>{labels[status]}</span>
          {#if status === 'done' || status === 'error'}
            <span>{elapsed < 0.1 ? '< 0.1' : elapsed.toFixed(1)} ms</span>
          {/if}
        </div>
      </section>
    </div>
    <footer>
      <span><Cpu size={16} /> WebAssembly VM</span>
      <span>
        <ShieldCheck size={16} />{desktop
          ? 'コードは端末内で実行されます'
          : 'コードはブラウザ内で実行されます'}
      </span>
      <span><Keyboard size={16} />{shortcut} + Enter で実行</span>
    </footer>
  </main>
  {#if toast}<div class="toast" role="status">{toast}</div>{/if}
</div>
