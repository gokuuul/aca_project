# RowPress mapping discovery — alloy

- cache size: 64MiB  (per pseudo-channel 8 MiB)
- attack buffer base vaddr: 0x7ffff7e7e000
- base physical frame: 0xbf (191)
- frames contiguous (page i -> frame base+i): True
- model vs device decode: MATCH (on 64 frames)

## Aggressor
- page 0 (frame 0xbf) maps its 64 lines into 6 (bank,row) pairs
- densest DRAM row: bank (3, 1, 3, 2) row 6 holds 14 of the page's lines
- aggressor offsets (bytes in page): [128, 192, 256, 320, 384, 448, 512, 576, 640, 704, 768, 832, 896, 960]

## Fillers (same L2 set = frame%8 == 7; must avoid aggressor bank (3, 1, 3, 2))
- clean filler pages found: 12 -> [8, 16, 24, 32, 40, 48, 64, 72, 80, 88, 96, 104]
- pages rejected (a line lands in the aggressor bank): 1

## RESULT
- 12 clean fillers overflow each 8-way L2 set; the aggressor row should stay open to refresh.

