export const samples = [
  {
    title: 'Hello, World!',
    name: 'hello.63',
    source: `900200 Hello, World!

900200 Print "Hello, "
0102002723101310831083111244232200

900200 Print "World!"
0102002873111311431083100233200

210200
000200`,
  },
  {
    title: '2つの整数の加算',
    name: 'add.63',
    stdin: '39 3',
    source: `900200 Read two integers
101200
101200

900200 Add and print
600200
020200
000200`,
  },
  {
    title: 'ヒープの読み書き',
    name: 'heap.63',
    source: `900200 Allocate two cells
5002009902200 520200 5102009900200

900200 Store 42 in the second cell
5112009900200 5002009901200 600200
50020099042200 523200

900200 Read and print
5112009900200 5002009901200 600200
524200 020200

900200 Free the block
5112009900200 521200
000200`,
  },
];
