<script>
  import { onMount, tick } from 'svelte';
  import { asset } from '$app/paths';
  import {
    ArrowUpRight,
    BookOpen,
    Check,
    ChevronDown,
    CircleAlert,
    Copy,
    Cpu,
    Download,
    FileCode2,
    FolderOpen,
    Keyboard,
    Layers,
    Maximize2,
    Minimize2,
    Moon,
    Play,
    Send,
    ShieldCheck,
    Square,
    Sun,
    Terminal,
    TextCursorInput,
    Trash2,
  } from '@lucide/svelte';
  import { createEditor } from '../lib/editor.js';
  import { diagnostic } from '../lib/diagnostic.js';
  import { samples } from '../lib/samples.js';
  import { openSource, saveSource } from '../lib/files.js';
  import './playground.css';

  const repo = 'https://github.com/Saku0512/Charless-cli';
  const labels = {
    ready: '待機中',
    running: '実行中',
    done: '正常終了',
    stopped: '停止',
    waiting: '入力待ち',
    error: 'エラー',
    limit: '出力上限',
    failed: '実行失敗',
    unavailable: '読み込み失敗',
  };
  const problems = {
    limit: '出力が 1 MiB に達したため停止しました。',
    unavailable: 'VM を読み込めません。接続を確認して再実行してください。',
    failed: 'VM が停止しました。メモリ使用量や入力内容を確認してください。',
  };
  let file = samples[0],
    source = file.source,
    stdin = '',
    output = '';
  let status = 'ready',
    elapsed = 0,
    fault,
    worker,
    editor,
    editorHost;
  let chooser,
    upload,
    inputReply,
    consoleView,
    reply = '',
    copied,
    toast = '';
  let line = 1,
    column = 1,
    timer,
    apple = false,
    dark = false,
    expanded = false;
  let saved = source;
  $: modified = source !== saved;
  $: active = status === 'running' || status === 'waiting';
  $: bytes = new TextEncoder().encode(source).length;
  $: shortcut = apple ? '⌘' : 'Ctrl';

  function stop(next = 'stopped') {
    worker?.terminate();
    worker = null;
    status = next;
  }

  function reset() {
    stop('ready');
    editor?.highlight(null);
    output = '';
    elapsed = 0;
    reply = '';
    fault = null;
  }

  function mountEditor() {
    editor?.destroy();
    line = column = 1;
    editor = createEditor(
      editorHost,
      source,
      (next) => {
        source = next;
        if (status !== 'ready') reset();
      },
      (l, c) => {
        line = l;
        column = c;
      },
    );
  }

  function loadFile(next) {
    chooser.open = false;
    if (modified && !confirm('保存していない編集内容を破棄してファイルを開きますか？')) return;
    reset();
    file = next;
    saved = source = next.source;
    stdin = next.stdin ?? '';
    mountEditor();
  }

  function notify(message) {
    clearTimeout(timer);
    toast = message;
    timer = setTimeout(() => {
      toast = '';
      copied = '';
    }, 2200);
  }

  async function open() {
    const picked = upload.files[0];
    upload.value = '';
    if (!picked) return;
    try {
      loadFile(await openSource(picked));
    } catch (err) {
      notify(err.message);
    }
  }

  function save() {
    saveSource(file.name, source);
    saved = source;
    notify(file.name + ' をダウンロードしました');
  }

  async function copy(text, target) {
    try {
      await navigator.clipboard.writeText(text);
      copied = target;
      notify('コピーしました');
    } catch {
      notify('コピーできませんでした。ブラウザの設定を確認してください。');
    }
  }

  function run() {
    expanded = false;
    reset();
    status = 'running';
    const current = new Worker(new URL('../lib/vm.worker.js', import.meta.url), { type: 'module' });
    worker = current;
    current.onerror = () => {
      if (worker === current) stop('failed');
    };
    current.onmessage = async ({ data }) => {
      if (worker !== current) return;
      output += data.text ?? '';
      elapsed += data.time ?? 0;
      status = data.type;
      if (status === 'error') {
        fault = diagnostic(source, data);
        editor.highlight(fault.offset);
      }
      if (status !== 'running' && status !== 'waiting') stop(status);
      await tick();
      if (status === 'waiting') inputReply?.focus();
      if (consoleView) consoleView.scrollTop = consoleView.scrollHeight;
    };
    current.postMessage({ source, stdin, url: new URL(asset('charless.wasm'), location.href).href });
  }

  function resume() {
    if (!reply.trim() || status !== 'waiting') return;
    stdin += (stdin && !/\s$/.test(stdin) ? '\n' : '') + reply;
    worker.postMessage({ stdin: reply });
    status = 'running';
    reply = '';
  }

  function key(event) {
    if (event.isComposing) return;
    if (event.key === 'Escape') {
      chooser.open = false;
      if (active) stop();
      else expanded = false;
      return;
    }
    if (!event.metaKey && !event.ctrlKey) return;
    if (event.key === 'Enter') {
      event.preventDefault();
      event.stopPropagation();
      if (status === 'waiting') resume();
      else if (!active) run();
    } else if (event.key.toLowerCase() === 's') {
      event.preventDefault();
      save();
    }
  }

  onMount(() => {
    apple = /Mac|iPhone|iPad/.test(navigator.platform);
    try {
      dark = localStorage.getItem('charless-theme') === 'dark';
    } catch {
      /* Storage may be disabled. */
    }
    mountEditor();
    run();
    return () => {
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
  <title>Charless Playground</title>
  <meta
    name="description"
    content="数字だけのプログラミング言語 Charless をブラウザで編集・実行できます。"
  />
</svelte:head>
<svelte:window
  on:keydown|capture={key}
  on:click={(e) => {
    if (!chooser.contains(e.target)) chooser.open = false;
  }}
  on:beforeunload={(event) => {
    if (modified) {
      event.preventDefault();
      event.returnValue = true;
    }
  }}
/>

<div class="shell" class:dark class:expanded>
  <header>
    <div class="wrap top">
      <h1>
        <img src={asset('mark.svg')} width="37" height="37" alt="" />Charless <span>Playground</span>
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

  <main class="wrap">
    <div class="toolbar">
      <details bind:this={chooser}>
        <summary><Layers size={18} />サンプル<ChevronDown size={15} /></summary>
        <div class="menu">
          {#each samples as sample}
            <button on:click={() => loadFile(sample)}>
              <span>{sample.title}<small>{sample.name}</small></span>
              {#if file === sample}<Check size={16} />{/if}
            </button>
          {/each}
        </div>
      </details>
      <div class="files">
        <input hidden type="file" accept=".63" bind:this={upload} on:change={open} />
        <button title="開く" on:click={() => upload.click()}>
          <FolderOpen size={18} /><span>開く</span>
        </button>
        <button title="保存" on:click={save}><Download size={17} /><span>保存</span></button>
      </div>
      <div class="actions">
        <button
          class="stop"
          disabled={!active}
          on:click={() => stop()}
          title="停止 (Esc)"
          aria-label="停止"
        >
          <Square size={13} fill="currentColor" /><span>停止</span>
        </button>
        <button class="run" on:click={run} disabled={active} aria-label="実行">
          <Play size={16} fill="currentColor" />実行 <kbd>{shortcut} ↵</kbd>
        </button>
      </div>
    </div>

    <div class="workspace">
      <section class="editor panel" aria-label="エディタ">
        <div class="bar">
          <h2>
            <FileCode2 size={18} /><span>{file.name}</span>{#if modified}<i aria-label="未保存"
              ></i>{/if}
          </h2>
          <div class="tools">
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

      <section class="output panel">
        <div class="bar">
          <h2><Terminal size={19} />標準出力 <small>stdout</small></h2>
          <div class="tools">
            <button
              title="出力をコピー"
              disabled={!output && !fault}
              on:click={() => copy(output + (fault?.numeric ?? ''), 'output')}
            >
              {#if copied === 'output'}<Check size={16} />{:else}<Copy size={16} />{/if}
            </button>
            <button title="出力をクリア" disabled={active || status === 'ready'} on:click={reset}>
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
              {#if fault.position}
                <button on:click={() => editor.jump(fault.offset)}>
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
            <input
              bind:this={inputReply}
              bind:value={reply}
              placeholder="追加入力して Enter"
              aria-label="追加入力"
            />
            <button title="送信" disabled={!reply.trim()}><Send size={17} /></button>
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
      <span><ShieldCheck size={16} />コードはブラウザ内で実行されます</span>
      <span><Keyboard size={16} />{shortcut} + Enter で実行</span>
    </footer>
  </main>
  {#if toast}<div class="toast" role="status">{toast}</div>{/if}
</div>
