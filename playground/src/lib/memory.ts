import type { ReadValue, VmExports } from './vm';

export type MemoryKind = 'stack' | 'variables' | 'heap';
// Only the worker knows which block and page are current when actions queue.
export type MemoryView =
  | { action: 'select'; kind: MemoryKind }
  | { action: 'jump'; start: number }
  | { action: 'page' | 'block'; direction: -1 | 1 };

type MemoryRow = { index: number; value: string | null; changed: boolean };
export type MemoryPage = {
  kind: MemoryKind;
  block: number;
  base: string | null;
  moreBlocks: boolean;
  total: number;
  start: number;
  pageSize: number;
  last: number;
  rows: MemoryRow[];
};
export type StackSummary = ReturnType<typeof stackSummary>;

// The worker reads a single window of the paused VM. Decimal values never
// pass through Number, and WebAssembly i64 addresses stay unsigned BigInts.
const decoder = new TextDecoder();
const pageSize = 16;

function decimal<T extends number | bigint>(vm: VmExports, read: ReadValue<T>, index: T) {
  const size = read(index, 0, 0);
  if (!size) return null;
  const ptr = vm.allocate(size);
  if (!ptr) return null;
  try {
    read(index, ptr, size);
    return decoder.decode(new Uint8Array(vm.memory.buffer, ptr, size - 1));
  } finally {
    vm.release(ptr);
  }
}

export function stackSummary(vm: VmExports) {
  const depth = vm.stack_depth();
  const size = vm.stack_value(0, 0, 0);
  // Only abbreviate the toolbar. The inspector always shows the full value.
  const top = size && size <= 256 ? decimal(vm, vm.stack_value, 0) : null;
  return { depth, top, topLength: Math.max(0, size - 1) };
}

export function memoryPage(
  vm: VmExports,
  request: { kind: MemoryKind } & Partial<Pick<MemoryPage, 'block' | 'start' | 'base' | 'total'>>,
  previous?: MemoryPage,
): MemoryPage {
  const { kind } = request;
  let block = request.block ?? 0;
  let start = request.start ?? 0;
  let total = vm.stack_depth();
  let base: bigint | null = null;
  let moreBlocks = false;
  let read = vm.stack_value;

  if (kind === 'variables') {
    total = vm.variable_count();
    read = vm.variable_value;
  } else if (kind === 'heap') {
    // A step can reorder live blocks. Follow the selected address, not its
    // old list position. Explicit navigation requests use the supplied index.
    if (request.base && request.total) {
      block = vm.block_index(BigInt(request.base));
      if (block === -1) { // wasm32 SIZE_MAX: selected block is gone
        block = 0;
        start = 0;
      }
    }
    base = BigInt.asUintN(64, vm.block_base(block));
    total = vm.block_length(block);
    moreBlocks = !!vm.block_base(block + 1);
  }

  const last = Math.max(0, Math.floor((total - 1) / pageSize) * pageSize);
  start = Math.min(start, last);
  const address = base === null ? null : base.toString();
  const sameView = previous?.kind === kind && previous.base === address;
  const rows: MemoryRow[] = [];
  for (let i = start; i < Math.min(total, start + pageSize); i++) {
    // Stack offsets count from the top. Label entries from the bottom so
    // values below a PUSH or POP keep their identity across steps.
    const index = kind === 'stack' ? total - i - 1 : i;
    const value = base === null ? decimal(vm, read, i) : decimal(vm, vm.cell_value, base + BigInt(i));
    const before = sameView && previous.rows.find((row) => row.index === index);
    const changed = before ? before.value !== value : sameView && index >= previous.total;
    rows.push({ index, value, changed });
  }
  return { kind, block, base: address, moreBlocks, total, start, pageSize, last, rows };
}
