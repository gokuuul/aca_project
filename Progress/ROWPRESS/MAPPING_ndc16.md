# RowPress mapping discovery — ndc16

- cache size: 64MiB  (per pseudo-channel 8 MiB)
- attack buffer base vaddr: 0x7ffff7e7e000
- base physical frame: 0xbf (191)
- frames contiguous (page i -> frame base+i): True
- model vs device decode: MATCH (on 64 frames)

## Multi-aggressor (4 pages, distinct banks)
- pages: [0, 8, 16, 24]
- each page's densest row is in a different bank; they share L2 sets (frame%8 == 7) and self-evict
- distinct banks: 4
- offsets (page 0's densest row): [0, 256, 512, 768, 1024, 1280, 1536, 1792, 2048, 2304, 2560, 2816, 3072, 3328, 3584, 3840]

