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
