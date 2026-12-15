// Only the VM binary is fetched. Source, input, and output stay in this worker.
let vm;
let input;
let offset = 0;
let debug = false;
let phase = 'starting';
let action;
let skipBreakpoint = false;
let breakpoints = new Set();
let timer;
let elapsed = 0;
let lastOutput = 0;
const decoder = new TextDecoder('utf-8', { ignoreBOM: true });
const results = [null, 'done', 'error', 'waiting', 'limit'];

function bytes(text) {
  const data = new TextEncoder().encode(text);
  const ptr = vm.allocate(data.length + 1);
  if (!ptr) throw new Error('allocation');
  const view = new Uint8Array(vm.memory.buffer, ptr, data.length + 1);
  view.set(data);
  view[data.length] = 0;
  return [ptr, data.length];
}

function feed(stdin) {
  if (input) vm.release(input[0]);
  input = bytes(stdin);
  vm.feed(...input);
}

function instructionTable(count) {
  const table = new Uint32Array(count * 3);
  for (let i = 0; i < count; i++) {
    table[i * 3] = vm.instruction_position(i);
    table[i * 3 + 1] = vm.instruction_end(i);
    table[i * 3 + 2] = vm.instruction_opcode(i);
  }
  return table;
}

function snapshot() {
  const depth = vm.stack_depth();
  const size = vm.stack_top(0, 0);
  if (size === 0 || size > 256) return { depth, top: null, topLength: Math.max(0, size - 1) };
  const ptr = vm.allocate(size);
  if (!ptr) return { depth, top: null, topLength: size - 1 };
  vm.stack_top(ptr, size);
  const top = new TextDecoder().decode(new Uint8Array(vm.memory.buffer, ptr, size - 1));
  vm.release(ptr);
  return { depth, top };
}

function publish(type, instructions) {
  phase = type;
  const resumable = ['running', 'waiting', 'paused', 'breakpoint'].includes(type);
  const end = vm.length();
  const data = new Uint8Array(vm.memory.buffer, vm.buffer() + offset, end - offset);
  const message = {
    type,
    text: decoder.decode(data, { stream: resumable }),
    code: vm.code(),
    opcode: vm.opcode(),
    position: vm.position(),
    time: elapsed,
  };
  if (debug && type !== 'running' && vm.instruction_count()) {
    message.current = vm.current_instruction();
    message.stack = snapshot();
  }
  if (instructions) message.instructions = instructions;
  self.postMessage(message, instructions ? [instructions.buffer] : []);
  elapsed = 0;
  offset = end;
  lastOutput = performance.now();
}

function pump() {
  if (phase !== 'running') return;
  const start = performance.now();
  let type;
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
  timer = setTimeout(pump, 0);
}

function execute(next) {
  action = next;
  phase = 'running';
  pump();
}

self.onmessage = async ({ data }) => {
  try {
    if (data.type === 'start') {
      const { instance } = await WebAssembly.instantiate(data.wasm);
      vm = instance.exports;
      vm._initialize();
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
    } else if (data.type === 'breakpoints') {
      breakpoints = new Set(data.breakpoints);
    } else if (data.type === 'pause' && phase === 'running' && debug) {
      clearTimeout(timer);
      publish('paused');
    } else if (data.type === 'input' && phase === 'waiting') {
      feed(data.stdin);
      execute(action);
    } else if (['step', 'continue'].includes(data.type) && ['paused', 'breakpoint'].includes(phase)) {
      skipBreakpoint = phase === 'breakpoint';
      execute(data.type);
    }
  } catch {
    self.postMessage({ type: vm ? 'failed' : 'unavailable' });
  }
};
