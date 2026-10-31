# RowPress mapping discovery — ndc16

- cache size: 64MiB  (per pseudo-channel 8 MiB)
- attack buffer base vaddr: 0x7ffff7bfe000
- base physical frame: 0xbf (191)
- frames contiguous (page i -> frame base+i): True
- model vs device decode: MATCH (on 64 frames)

## Aggressor
- page 0 (frame 0xbf) maps its 64 lines into 4 (bank,row) pairs
- densest DRAM row: bank (3, 0, 2, 3) row 5 holds 16 of the page's lines
- aggressor offsets (bytes in page): [0, 256, 512, 768, 1024, 1280, 1536, 1792, 2048, 2304, 2560, 2816, 3072, 3328, 3584, 3840]

## Fillers (same L2 set = frame%8 == 7; must avoid aggressor bank (3, 0, 2, 3))
- clean filler pages found: 12 -> [8, 16, 24, 40, 48, 56, 72, 80, 88, 104, 112, 120]
- pages rejected (a line lands in the aggressor bank): 3

## RESULT
- 12 clean fillers overflow each 8-way L2 set; the aggressor row should stay open to refresh.

