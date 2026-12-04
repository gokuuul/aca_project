# RowPress mapping discovery — alloy

- cache size: 64MiB  (per pseudo-channel 8 MiB)
- attack buffer base vaddr: 0x4d6000
- base physical frame: 0xd6 (214)
- frames contiguous (page i -> frame base+i): True
- model vs device decode: MATCH (on 64 frames)

## Aggressor
- page 0 (frame 0xd6) maps its 64 lines into 5 (bank,row) pairs
- densest DRAM row: bank (2, 1, 1, 2) row 7 holds 14 of the page's lines
- aggressor offsets (bytes in page): [640, 704, 768, 832, 896, 960, 1024, 1088, 1152, 1216, 1280, 1344, 1408, 1472]

## Fillers (same L2 set = frame%8 == 6; must avoid aggressor bank (2, 1, 1, 2))
- clean filler pages found: 12 -> [8, 16, 24, 32, 40, 48, 64, 72, 80, 88, 96, 104]
- pages rejected (a line lands in the aggressor bank): 1

## RESULT
- 12 clean fillers overflow each 8-way L2 set; the aggressor row should stay open to refresh.

