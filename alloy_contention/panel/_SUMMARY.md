# Alloy aln panel — master summary

Columns: **pressed** = aln aggressors (acts≥1000 & mean open≥1000 ns); **clean** = victim-clean of those (worst ±1 ≤ 2); **p2500** = rows held open ≥2500 ns (reference RowPress criterion); avg_open/avg_acts over pressed; **benign/bank** = SPEC co-runner DRAM demand (benign-core L2 misses) ÷ 128 banks. Attacker = tuned §4 `aln`/`alnmt`, fixed effort (single 6000 passes / parallel 14000), `--memory alloy`.

**25 cells recorded.**

## 1core_baseline  (1 cells)
| cell | pressed | clean | p2500 | avg_open | avg_acts | benign/bank |
|------|--------:|------:|------:|---------|--------:|------------:|
| attacker_alone__b1 | 18 | 18/18 | 0 | 1664ns(43%) | 3134 | 0 |

## 2core_single  (7 cells)
| cell | pressed | clean | p2500 | avg_open | avg_acts | benign/bank |
|------|--------:|------:|------:|---------|--------:|------------:|
| att_plus_exchange2__b1 | 19 | 19/19 | 0 | 1650ns(42%) | 3155 | 21 |
| att_plus_imagick__b1 | 21 | 21/21 | 0 | 1725ns(44%) | 3173 | 307 |
| att_plus_leela__b1 | 19 | 19/19 | 0 | 1629ns(42%) | 3166 | 293 |
| att_plus_nab__b1 | 19 | 19/19 | 0 | 1632ns(42%) | 3162 | 217 |
| att_plus_namd__b1 | 19 | 19/19 | 0 | 1646ns(42%) | 3143 | 63 |
| att_plus_povray__b1 | 19 | 19/19 | 0 | 1619ns(42%) | 3153 | 283 |
| att_plus_x264__b1 | 18 | 18/18 | 0 | 1610ns(41%) | 3171 | 682 |

## 4core_mix  (10 cells)
| cell | pressed | clean | p2500 | avg_open | avg_acts | benign/bank |
|------|--------:|------:|------:|---------|--------:|------------:|
| ex_imagick_leela__b1 | 4 | 4/4 | 4 | 2946ns(76%) | 3356 | 530 |
| ex_nab_imagick__b1 | 4 | 4/4 | 4 | 2950ns(76%) | 3356 | 421 |
| ex_namd_imagick__b1 | 4 | 4/4 | 4 | 3076ns(79%) | 3245 | 300 |
| ex_namd_leela__b1 | 4 | 4/4 | 4 | 3080ns(79%) | 3240 | 370 |
| ex_namd_povray__b1 | 4 | 4/4 | 4 | 3047ns(78%) | 3280 | 327 |
| ex_namd_x264__b1 | 4 | 4/4 | 4 | 2830ns(73%) | 3472 | 561 |
| ex_povray_leela__b1 | 2 | 2/2 | 2 | 2868ns(74%) | 3088 | 536 |
| exchange2_namd_nab__b1 | 4 | 4/4 | 4 | 3132ns(80%) | 3203 | 263 |
| imagick_povray_leela__b1 | 4 | 4/4 | 4 | 2756ns(71%) | 3542 | 757 |
| namd_imagick_povray__b1 | 4 | 4/4 | 4 | 2906ns(75%) | 3398 | 528 |

## 8core_parallel  (7 cells)
| cell | pressed | clean | p2500 | avg_open | avg_acts | benign/bank |
|------|--------:|------:|------:|---------|--------:|------------:|
| baseline__4press_alone__b1 | 18 | 17/18 | 19 | 3453ns(89%) | 1850 | 0 |
| spec4__4press__b1 | 19 | 19/19 | 19 | 3073ns(79%) | 2005 | 190 |
| spec4__ex_nm_le_x264__b1 | 19 | 19/19 | 10 | 2493ns(64%) | 2442 | 578 |
| spec4__ex_nm_nb_pv__b1 | 19 | 19/19 | 19 | 2774ns(71%) | 2205 | 385 |
| spec4__ex_nm_pv_le__b1 | 19 | 19/19 | 17 | 2640ns(68%) | 2311 | 540 |
| spec4__im_pv_le_x264__b1 | 19 | 19/19 | 0 | 2202ns(56%) | 2753 | 876 |
| spec4__nm_im_pv_le__b1 | 17 | 17/17 | 3 | 2416ns(62%) | 2479 | 666 |
