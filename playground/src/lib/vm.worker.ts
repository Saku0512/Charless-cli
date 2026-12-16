import { memoryPage, stackSummary, type MemoryPage, type MemoryKind, type MemoryView } from './memory';

import { isVmExports, type VmCommand, type VmEvent, type VmExports, type VmPhase, type VmUpdate } from './vm';

// Only the VM binary is fetched. Source, input, and output stay in this worker.
let vm: VmExports;
let input: [number, number] | undefined;
let offset = 0;
let debug = false;
const pages = new Map<MemoryKind, { stop: number; page: MemoryPage }>();
const changedRows = new Set<string>();
let selected: MemoryKind = 'stack';
let stopNumber = 0;
let phase: VmPhase | 'starting' = 'starting';
let action: 'step' | 'continue';
let skipBreakpoint = false;
let breakpoints = new Set<number>();
let timer: number;
let elapsed = 0;
let lastOutput = 0;
const decoder = new TextDecoder('utf-8', { ignoreBOM: true });
const results = [null, 'done', 'error', 'waiting', 'limit'] as const;

function send(message: VmEvent, transfer: Transferable[] = []) {
  self.postMessage(message, { transfer });
}

function bytes(text: string): [number, number] {
  const data = new TextEncoder().encode(text);
  const ptr = vm.allocate(data.length + 1);
  if (!ptr) throw new Error('allocation');
  const view = new Uint8Array(vm.memory.buffer, ptr, data.length + 1);
  view.set(data);
  view[data.length] = 0;
  return [ptr, data.length];
}

function feed(stdin: string) {
  if (input) vm.release(input[0]);
  input = bytes(stdin);
  vm.feed(...input);
}

function instructionTable(count: number) {
  const table = new Uint32Array(count * 3);
  for (let i = 0; i < count; i++) {
    table[i * 3] = vm.instruction_position(i);
    table[i * 3 + 1] = vm.instruction_end(i);
    table[i * 3 + 2] = vm.instruction_opcode(i);
  }
  return table;
}

// Keep only the last page per tab. Remember changed row identities separately
// so revisiting a page or block at this stop does not require caching its values.
function inspect(view: MemoryView) {
  if (view.action === 'select') selected = view.kind;
  const saved = pages.get(selected);
  let page: MemoryPage;
  if (!saved) {
    page = memoryPage(vm, { kind: selected });
  } else if (view.action === 'select') {
    if (saved.stop === stopNumber) return saved.page;
    const previous = saved.stop === stopNumber - 1 ? saved.page : undefined;
    page = memoryPage(vm, saved.page, previous);
  } else {
    // Resolve each action against the preceding one, not the rendered page.
    const { block, moreBlocks, start, pageSize, last } = saved.page;
    if (view.action === 'block') {
      if (selected !== 'heap' || (view.direction < 0 ? block === 0 : !moreBlocks)) return saved.page;
      page = memoryPage(vm, { kind: selected, block: block + view.direction, start: 0 });
    } else {
      // Validate against the block selected by prior queued actions. An
      // out-of-range jump leaves the page unchanged, just like an end arrow.
      const next = view.action === 'jump' ? view.start : start + view.direction * pageSize;
      if (!Number.isSafeInteger(next) || next < 0 || next > last || next % pageSize !== 0 || next === start) {
        return saved.page;
      }
      page = memoryPage(vm, { kind: selected, block, start: next });
    }
  }
  for (const row of page.rows) {
    const key = `${page.kind}/${page.base}/${row.index}`;
    if (row.changed) changedRows.add(key);
    else row.changed = changedRows.has(key);
  }
  pages.set(selected, { stop: stopNumber, page });
  return page;
}

function publish(type: VmPhase, instructions?: Uint32Array<ArrayBuffer>) {
  phase = type;
  const resumable = ['running', 'waiting', 'paused', 'breakpoint'].includes(type);
  const end = vm.length();
  const data = new Uint8Array(vm.memory.buffer, vm.buffer() + offset, end - offset);
  const message: VmUpdate = {
    type,
    text: decoder.decode(data, { stream: resumable }),
    code: vm.code(),
    opcode: vm.opcode(),
    position: vm.position(),
    time: elapsed,
  };
  if (debug && type !== 'running' && vm.instruction_count()) {
    message.current = vm.current_instruction();
    message.stack = stackSummary(vm);
    changedRows.clear();
    stopNumber++;
    message.memory = inspect({ action: 'select', kind: selected });
  }
  if (instructions) message.instructions = instructions;
  send(message, instructions ? [instructions.buffer] : []);
  elapsed = 0;
  offset = end;
  lastOutput = performance.now();
}

function pump() {
  if (phase !== 'running') return;
  const start = performance.now();
  let type: VmPhase | null;
  do {
    if (debug && action === 'continue' && !skipBreakpoint && breakpoints.has(vm.current_instruction())) {
      type = 'breakpoint';
      break;
    }
    const result = vm.advance(debug ? 1 : 4096);
    type = results[result];
    // An input wait leaves the instruction unexecuted, including a skipped breakpoint.
    if (type !== 'waiting') skipBreakpoint = false;
    if (!type && action === 'step') type = 'paused';
  } while (!type && performance.now() - start < 8);

  elapsed += performance.now() - start;
  if (type) {
    publish(type);
    return;
  }
  if (vm.length() !== offset && performance.now() - lastOutput >= 50) publish('running');
  // Give pending messages a task boundary, including on WebViews without Scheduler.
  timer = self.setTimeout(pump, 0);
}

function execute(next: 'step' | 'continue') {
  action = next;
  phase = 'running';
  pump();
}

self.onmessage = async ({ data }: MessageEvent<VmCommand>) => {
  try {
    if (data.type === 'start') {
      const { instance } = await WebAssembly.instantiate(data.wasm);
      const { exports } = instance;
      if (!isVmExports(exports)) {
        send({ type: 'unavailable' });
        return;
      }
      exports._initialize();
      vm = exports;
      debug = data.debug;
      breakpoints = new Set(data.breakpoints);
      const source = bytes(data.source);
      vm.start(...source);
      vm.release(source[0]);
      if (vm.code()) publish('error');
      else {
        feed(data.stdin);
        if (debug) publish('paused', instructionTable(vm.instruction_count()));
        else execute('continue');
      }
    } else if (data.type === 'inspect' && stopNumber && phase !== 'running') {
      send({ type: 'memory', id: data.id, memory: inspect(data.view) });
    } else if (data.type === 'breakpoints') {
      breakpoints = new Set(data.breakpoints);
    } else if (data.type === 'pause' && phase === 'running' && debug) {
      clearTimeout(timer);
      publish('paused');
    } else if (data.type === 'input' && phase === 'waiting') {
      feed(data.stdin);
      execute(action);
    } else if ((data.type === 'step' || data.type === 'continue') && ['paused', 'breakpoint'].includes(phase)) {
      skipBreakpoint = phase === 'breakpoint';
      execute(data.type);
    }
  } catch {
    send({ type: vm ? 'failed' : 'unavailable' });
  }
};
