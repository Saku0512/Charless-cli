import type { MemoryPage, MemoryView, StackSummary } from './memory';

// Function signatures exported by bridge.c. Only WebAssembly i64 uses bigint.
export type ReadValue<T> = (index: T, dest: number, size: number) => number;
export type VmExports = {
  memory: WebAssembly.Memory;
  _initialize(): void;
  allocate(size: number): number;
  release(ptr: number): void;
  start(ptr: number, length: number): void;
  feed(ptr: number, length: number): void;
  advance(budget: number): number;
  buffer(): number;
  length(): number;
  code(): number;
  opcode(): number;
  position(): number;
  instruction_count(): number;
  instruction_position(index: number): number;
  instruction_end(index: number): number;
  instruction_opcode(index: number): number;
  current_instruction(): number;
  stack_depth(): number;
  stack_value: ReadValue<number>;
  stack_top(dest: number, size: number): number;
  variable_count(): number;
  variable_value: ReadValue<number>;
  block_index(base: bigint): number;
  block_base(index: number): bigint;
  block_length(index: number): number;
  cell_value: ReadValue<bigint>;
};

// Older binaries can run the initial sample without supporting inspection.
// Keep this runtime check exhaustive as the bridge's TypeScript API changes.
const arities = {
  _initialize: 0, allocate: 1, release: 1, start: 2, feed: 2, advance: 1,
  buffer: 0, length: 0, code: 0, opcode: 0, position: 0,
  instruction_count: 0, instruction_position: 1, instruction_end: 1,
  instruction_opcode: 1, current_instruction: 0,
  stack_depth: 0, stack_value: 3, stack_top: 2, variable_count: 0, variable_value: 3,
  block_index: 1, block_base: 1, block_length: 1, cell_value: 3,
} satisfies { [K in Exclude<keyof VmExports, 'memory'>]: Parameters<VmExports[K]>['length'] };

export function isVmExports(exports: WebAssembly.Exports): exports is VmExports {
  return exports.memory instanceof WebAssembly.Memory && Object.entries(arities).every(([name, count]) => {
    const fn = exports[name];
    return typeof fn === 'function' && fn.length === count;
  });
}

export type VmCommand =
  | { type: 'start'; wasm: ArrayBuffer; source: string; stdin: string; debug: boolean; breakpoints: number[] }
  | { type: 'inspect'; id: number; view: MemoryView }
  | { type: 'breakpoints'; breakpoints: number[] }
  | { type: 'input'; stdin: string }
  | { type: 'step' | 'continue' | 'pause' };

export type VmPhase = 'running' | 'paused' | 'breakpoint' | 'waiting' | 'done' | 'error' | 'limit';
export type VmDiagnostic = { code: number; opcode: number; position: number };
export type VmUpdate = VmDiagnostic & {
  type: VmPhase;
  text: string;
  time: number;
  current?: number;
  stack?: StackSummary;
  memory?: MemoryPage;
  instructions?: Uint32Array<ArrayBuffer>;
};
export type VmEvent =
  | VmUpdate
  | { type: 'memory'; id: number; memory: MemoryPage }
  | { type: 'failed' }
  | { type: 'unavailable' };
