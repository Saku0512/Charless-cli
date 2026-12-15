import hello from '../../../tests/001.63?raw';
import onePlusOne from '../../../tests/002.63?raw';
import heap from '../../../tests/003.63?raw';
import compare from '../../../tests/004.63?raw';
import counters from '../../../tests/005.63?raw';
import check from '../../../tests/006.63?raw';
import add from '../../../tests/007.63?raw';

export const samples = [
  { title: 'Hello, World!', name: '001.63', source: hello },
  { title: '1 + 1', name: '002.63', source: onePlusOne },
  { title: 'ヒープの読み書き', name: '003.63', source: heap },
  { title: '文字列の比較', name: '004.63', source: compare, stdin: '265 265' },
  { title: '2個のカウンタ', name: '005.63', source: counters, stdin: '39 3' },
  { title: '42 を出力', name: '006.63', source: check },
  { title: '2つの整数の加算', name: '007.63', source: add, stdin: '39 3' },
];
