// Test raw bytes through the same Wasm bridge that the browser uses. A text
// field would conflate an embedded NUL with a UI/encoding transformation.
import assert from 'node:assert/strict';
import { readFile } from 'node:fs/promises';
import test from 'node:test';

const binary = await readFile(new URL('../src/lib/charless.wasm', import.meta.url));
const module = await WebAssembly.compile(binary);
const MORE = 0, DONE = 1, ERROR = 2, INPUT = 3, OUTPUT_LIMIT = 4;

async function machine(source) {
  const { exports: vm } = await WebAssembly.instantiate(module);
  vm._initialize();
  const bytes = Buffer.from(source);
  let ptr = vm.allocate(bytes.length + 1);
  assert.ok(ptr);
  const view = new Uint8Array(vm.memory.buffer);
  view.set(bytes, ptr);
  view[ptr + bytes.length] = 0;
  vm.start(ptr, bytes.length);
  vm.release(ptr);
  let previous;
  return {
    vm,
    feed(data) {
      const bytes = Buffer.from(data);
      if (previous) vm.release(previous);
      previous = vm.allocate(bytes.length + 1);
      assert.ok(previous);
      new Uint8Array(vm.memory.buffer).set(bytes, previous);
      vm.feed(previous, bytes.length);
    },
    advance() {
      let result;
      do { result = vm.advance(10000); } while (result === MORE);
      return { result, diagnostic: [vm.code(), vm.opcode(), vm.position()],
        output: Buffer.from(new Uint8Array(vm.memory.buffer, vm.buffer(), vm.length())) };
    },
  };
}

async function check(source, data, result, output = '', diagnostic = [0, 0, 0]) {
  const m = await machine(source);
  m.feed(data);
  const actual = m.advance();
  assert.equal(actual.result, result);
  assert.deepEqual(actual.output, Buffer.from(output));
  if (result === ERROR) assert.deepEqual(actual.diagnostic, diagnostic);
}

test('100 rejects raw NUL, control-Z, invalid or multiple byte encodings', async () => {
  const source = '100200040200';
  for (const input of ['297\0garbage', '\0', '297\x1a', '297298', '0', '9', '31x1', '3256'])
    await check(source, input, ERROR, '', [6101, 100, 1]);
  await check(source, '10', DONE, '\0');
  await check(source, ' \t\r\n\v\f297', DONE, 'a');
  await check(source, '3255', DONE, Buffer.from([255]));
});

test('102 validates the complete 1023-byte token before saving a string', async () => {
  const source = '102200030200';
  const boundary = '297'.repeat(341);
  await check(source, boundary, DONE, 'a'.repeat(341) + '\n');
  for (const input of [boundary.slice(0, -3) + '3195', boundary + '298',
                        '297\0garbage', '297\x1a', '10x', '297103256'])
    await check(source, input, ERROR, '', [6101, 102, 1]);
  await check(source, '10', DONE, '\n');
  await check(source, '29710298', DONE, 'a\n');
  const twice = source + '100200040200';
  await check(twice, boundary + '298', ERROR, '', [6101, 102, 1]);
  await check(twice, boundary + '\t298', DONE, 'a'.repeat(341) + '\nb');

  // The interactive bridge treats exhausted input as a wait, not an EOF
  // error. A token ending at a feed boundary must still be accepted intact.
  const m = await machine(twice);
  m.feed('');
  assert.equal(m.advance().result, INPUT);
  m.feed(boundary);
  assert.equal(m.advance().result, INPUT);
  m.feed('298');
  const done = m.advance();
  assert.equal(done.result, DONE);
  assert.deepEqual(done.output, Buffer.from('a'.repeat(341) + '\nb'));
});

test('the output cap does not consume an operand when a print fails', async () => {
  const source = '010200' + '265'.repeat(1024 * 1024) + '20050020099042200020200';
  const m = await machine(source);
  m.feed('');
  const result = m.advance();
  assert.equal(result.result, OUTPUT_LIMIT);
  assert.equal(result.output.length, 1024 * 1024);
  assert.equal(m.vm.stack_depth(), 1);
  const ptr = m.vm.allocate(3);
  assert.equal(m.vm.stack_value(0, ptr, 3), 3);
  assert.deepEqual(new Uint8Array(m.vm.memory.buffer, ptr, 3), Uint8Array.of(52, 50, 0));
  m.vm.release(ptr);
});


// Source byte literals use the same range as encoded input, including a
// width-nine token with leading zeroes.
test('010 keeps valid byte literals and rejects out-of-range source values', async () => {
  await check('0102001032559000000255200', '', DONE, Buffer.from([0, 255, 255]));
  for (const digits of ['3256', '3999', '9999999999']) {
    const m = await machine('010200' + digits + '200');
    m.feed('');
    assert.equal(m.advance().result, ERROR);
    // The first decimal value digit follows the instruction and length digit.
    assert.deepEqual([m.vm.code(), m.vm.opcode(), m.vm.position()], [3064, 10, 8]);
    assert.equal(m.vm.length(), 0);
  }
});
