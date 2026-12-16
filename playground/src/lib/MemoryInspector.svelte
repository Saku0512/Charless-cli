<script lang="ts">
  import { tick } from 'svelte';
  import { ChevronLeft, ChevronRight, Database, Layers, ListOrdered, TextCursorInput, Trash2 } from '@lucide/svelte';

  import type { MemoryKind, MemoryPage, MemoryView } from './memory';

  type Tab = MemoryKind | 'input';
  type Region = { kind: Tab; start?: number; base?: string | null };

  export let memory: MemoryPage;
  export let stdin: string;
  export let active: boolean;
  export let running: boolean;
  export let pending: boolean;
  export let inspect: (view: MemoryView) => void;

  const views = [
    ['stack', 'スタック', Layers],
    ['variables', '変数', ListOrdered],
    ['heap', 'ヒープ', Database],
    ['input', '入力', TextCursorInput],
  ] as const;
  const scrollPositions = new Map<Tab, Omit<Region, 'kind'> & { top: number }>();
  let requestedTab: Tab = memory.kind;
  $: input = requestedTab === 'input';
  $: switchingTab = requestedTab !== memory.kind;
  let editing = false;
  let destination: number | undefined;
  let selectedStart: number;
  $: pageNumber = memory.start / memory.pageSize + 1;
  $: pageCount = memory.last / memory.pageSize + 1;
  // Resync both controls even if queued actions return to the same page.
  // A reply to the previous jump must not overwrite a newer draft.
  $: if (!pending) selectedStart = memory.start;
  $: if (!editing && !pending) destination = pageNumber;
  $: pendingJump = validPage(destination) && destination <= pageCount && destination !== pageNumber;
  $: kind = input ? 'input' : memory.kind;

  // Restore only the same tab and region. Standard input has no page or block.
  function keepScroll(node: HTMLElement, { kind, start, base }: Region) {
    const saved = scrollPositions.get(kind);
    const save = () => scrollPositions.set(kind, { start, base, top: node.scrollTop });
    // The textarea cannot scroll until bind:value has populated its contents.
    tick().then(() => {
      if (!node.isConnected) return;
      if (saved && saved.start === start && saved.base === base) node.scrollTop = saved.top;
      save();
    });
    node.addEventListener('scroll', save);
    return { destroy: () => node.removeEventListener('scroll', save) };
  }

  function select(next: Tab) {
    // The old field may blur when its replacement is rendered. Retire its
    // draft immediately, while keeping same-tab edits across worker replies.
    requestedTab = next;
    if (next !== memory.kind) editing = false;
    if (next !== 'input') inspect({ action: 'select', kind: next });
  }

  function navigate(view: Exclude<MemoryView, { action: 'select' }>) {
    // An event can already be queued before the old controls become inert.
    if (requestedTab === memory.kind) inspect(view);
  }

  function validPage(page: number | undefined): page is number {
    return page !== undefined && Number.isSafeInteger(page) && page >= 1;
  }

  function jump() {
    if (!editing) return;
    editing = false;
    // The rendered maximum may still belong to the preceding heap block.
    if (!validPage(destination)) {
      destination = pageNumber;
      return;
    }
    navigate({ action: 'jump', start: (destination - 1) * memory.pageSize });
  }
</script>

<section class="panel inspector" class:running={running && !input} aria-label="メモリと入力">
  <div class="views" role="group" aria-label="表示内容">
    {#each views as [key, label, icon]}
      <button aria-pressed={kind === key} disabled={running} on:click={() => select(key)}>
        <svelte:component this={icon} size={15} />{label}
      </button>
    {/each}
  </div>
  {#if input}
    <textarea use:keepScroll={{ kind: 'input' }} readonly={active} bind:value={stdin}
      aria-label="標準入力" spellcheck="false"
      placeholder="入力値をスペースまたは改行で区切って入力"></textarea>
    {#if !active}
      <button class="clear" disabled={!stdin} on:click={() => (stdin = '')}>
        <Trash2 size={15} />入力をクリア
      </button>
    {/if}
  {:else if !memory.total}
    <p class="empty">{kind === 'heap' ? '確保中のブロックはありません' : 'スタックは空です'}</p>
  {:else}
    {#if kind === 'heap'}
      <div class="blocks" inert={switchingTab}>
        <button
          aria-label="前のブロック"
          disabled={memory.block === 0 && !pending}
          on:click={() => navigate({ action: 'block', direction: -1 })}><ChevronLeft size={16} /></button>
        <span>先頭 <code>{memory.base}</code> ・ {memory.total} セル</span>
        <button
          aria-label="次のブロック"
          disabled={!memory.moreBlocks && !pending}
          on:click={() => navigate({ action: 'block', direction: 1 })}><ChevronRight size={16} /></button>
      </div>
    {/if}
    <div class="columns" inert={switchingTab}>
      <span>{kind === 'stack' ? '位置' : kind === 'variables' ? '変数 ID' : '添字'}</span>
      <span>値</span>
      {#if memory.last}
        <div class="pages">
          <button
            aria-label="前のページ"
            disabled={!memory.start && !pendingJump && !pending}
            on:click={() => navigate({ action: 'page', direction: -1 })}><ChevronLeft size={15} /></button>
          {#if pageCount <= 33}
            <select
              aria-label="表示ページ"
              bind:value={selectedStart}
              on:change={(event) => navigate({ action: 'jump', start: Number(event.currentTarget.value) })}>
              {#each Array(pageCount) as _, i}
                <option value={i * memory.pageSize}>{i + 1} / {pageCount}</option>
              {/each}
            </select>
          {:else}
            <input
              type="number" inputmode="numeric" min="1" max={pageCount}
              aria-label="移動先ページ" bind:value={destination}
              on:input={() => (editing = requestedTab === memory.kind)}
              on:blur={jump}
              on:keydown={(event) => {
                if (event.key === 'Enter' && !event.ctrlKey && !event.metaKey) {
                  event.preventDefault();
                  jump();
                }
              }}
            />
            <span>/ {pageCount}</span>
          {/if}
          <button
            aria-label="次のページ"
            disabled={memory.start === memory.last && !pendingJump && !pending}
            on:click={() => navigate({ action: 'page', direction: 1 })}><ChevronRight size={15} /></button>
        </div>
      {/if}
    </div>
    {#key [kind, memory.start, memory.base].join('/')}
      <dl use:keepScroll={memory}>
        {#each memory.rows as row}
          {@const top = kind === 'stack' && row.index === memory.total - 1}
          <div class="row" class:changed={row.changed} data-index={row.index}>
            <dt>{row.index}{#if top}<b>先頭</b>{/if}</dt>
            <dd>{row.value ?? '取得不可'}</dd>
          </div>
        {/each}
      </dl>
    {/key}
  {/if}
  {#if running && !input}
    <p class="notice">実行中です。一時停止すると値を確認できます。</p>
  {/if}
</section>

<style>
  .inspector {
    min-width: 0;
    position: relative;
    container-type: inline-size;
    --index-width: 88px;
  }
  /* Keep the scroll container mounted at the same size during each step. */
  .running .blocks, .running .columns, .running dl, .running .empty {
    visibility: hidden;
  }
  .notice {
    position: absolute;
    inset: 46px 0 0;
    display: grid;
    place-items: center;
  }
  .views, .blocks, .pages, .columns, dt {
    display: flex;
    align-items: center;
  }
  .views {
    padding: 0 10px;
    border-bottom: 1px solid var(--edge);
  }
  .views button {
    flex: 1;
    font-size: 13px;
    height: 45px;
    color: var(--muted);
    border-radius: 0;
    padding: 0 4px;
    gap: 5px;
    border-bottom: 2px solid transparent;
  }
  .views button[aria-pressed='true'] {
    color: var(--accent);
    border-color: currentColor;
    font-weight: 650;
  }
  .clear {
    align-self: end;
    margin: 6px;
    font-size: 12px;
  }
  p {
    margin: auto;
    padding: 12px;
    color: var(--muted);
    font-size: 13px;
  }
  .columns, .blocks {
    font-size: 12px;
    color: var(--muted);
    padding: 0 12px 0 18px;
    min-height: 34px;
    border-bottom: 1px solid var(--edge);
  }
  .columns > span:first-child {
    width: var(--index-width);
  }
  .pages {
    margin-left: auto;
  }
  .blocks {
    justify-content: space-between;
    padding: 0 8px;
  }
  .blocks code {
    font: 600 13px var(--mono);
    color: var(--text);
  }
  .pages button, .blocks button {
    height: 28px;
    padding: 0 5px;
  }
  select, input {
    background: var(--panel);
    color: var(--text);
    font: 12px var(--mono);
    border: 1px solid var(--edge);
    border-radius: 5px;
    max-width: 120px;
  }
  input {
    width: 8ch;
    min-width: 0;
    padding: 2px 4px;
    margin-right: 4px;
    text-align: right;
    appearance: textfield;
  }
  input::-webkit-inner-spin-button {
    appearance: none;
  }
  .pages span {
    font: 12px var(--mono);
    white-space: nowrap;
  }
  dl {
    margin: 0;
    min-height: 0;
    overflow: auto;
    font: 13px/1.55 var(--mono);
  }
  .row {
    display: grid;
    grid-template-columns: var(--index-width) minmax(0,1fr);
    padding: 7px 18px;
    border-bottom: 1px solid var(--edge);
  }
  dt {
    color: var(--muted);
    align-self: start;
    gap: 6px;
  }
  b {
    font-size: 11px;
    color: var(--accent);
  }
  dd {
    margin: 0;
    overflow-wrap: anywhere;
  }
  .changed {
    border-left: 3px solid var(--accent);
    padding-left: 15px;
    background: color-mix(in srgb, var(--accent) 10%, transparent);
  }
  @container (max-width: 370px) {
    .views button :global(svg) { display: none; }
    .views { padding: 0 4px; }
    .views button { font-size: 12px; }
    .columns, .row { --index-width: 72px; }
  }
</style>
