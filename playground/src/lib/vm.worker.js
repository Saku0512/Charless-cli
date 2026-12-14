// Only the VM binary is fetched. Source, input, and output stay in this worker.
let vm;
let input;
let offset = 0;
const decoder = new TextDecoder('utf-8', { ignoreBOM: true });

function bytes(text) {
  const data = new TextEncoder().encode(text);
  const ptr = vm.allocate(data.length + 1);
  if (!ptr) throw new Error('allocation');
  const view = new Uint8Array(vm.memory.buffer, ptr, data.length + 1);
  view.set(data);
  view[data.length] = 0;
  return [ptr, data.length];
}

function execute(stdin) {
  if (input) vm.release(input[0]);
  input = bytes(stdin);
  vm.feed(...input);
  const start = performance.now();
  let last = start;
  for (;;) {
    const state = vm.advance();
    const now = performance.now();
    // Bound the update rate even for a program printing in a tight loop.
    if (!state && (now - last < 50 || vm.length() === offset)) continue;
    const type = ['running', 'done', 'error', 'waiting', 'limit'][state];
    const end = vm.length();
    const data = new Uint8Array(vm.memory.buffer, vm.buffer() + offset, end - offset);
    const text = decoder.decode(data, { stream: !state || type === 'waiting' });
    self.postMessage({
      type,
      text,
      code: vm.code(),
      opcode: vm.opcode(),
      position: vm.position(),
      time: now - last,
    });
    last = now;
    offset = end;
    if (state) return;
  }
}

self.onmessage = async ({ data }) => {
  try {
    if (!vm) {
      const response = await fetch(data.url);
      if (!response.ok) throw new Error('load');
      const { instance } = await WebAssembly.instantiate(await response.arrayBuffer());
      vm = instance.exports;
      vm._initialize();
      const source = bytes(data.source);
      vm.start(...source);
      vm.release(source[0]);
    }
    execute(data.stdin);
  } catch {
    self.postMessage({ type: vm ? 'failed' : 'unavailable' });
  }
};
