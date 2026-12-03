# QR code facts (ISO/IEC 18004, as publicly described)

**Date:** 2026-12-01. Collected by a research agent from public prose and
tables (the ISO text itself is paywalled and was not read). Values only;
no wording or code copied. Sources:
- thonky.com QR Code Tutorial: data-encoding, numeric-mode-encoding,
  alphanumeric-mode-encoding, alphanumeric-table, error-correction-coding,
  format-version-information, format-version-tables, mask-patterns,
  data-masking, structure-final-message, error-correction-table,
  alignment-pattern-locations, module-placement-matrix
  (https://www.thonky.com/qr-code-tutorial/)
- https://www.nayuki.io/page/creating-a-qr-code-step-by-step (penalty prose)
- https://en.wikipedia.org/wiki/QR_code
- https://pythonhosted.org/PyQRCode/tables.html (alignment positions, cross-check)

## Encoding
- Mode indicators: numeric 0001, alphanumeric 0010, byte 0100; terminator
  up to four 0 bits; then 0 bits to a byte; then pad bytes 0xEC, 0x11
  alternating.
- Character count bits (versions 1-9 / 10-26 / 27-40): numeric 10/12/14,
  alphanumeric 9/11/13, byte 8/16/16.
- Numeric: 3 digits in 10 bits, 2 in 7, 1 in 4. Alphanumeric: values 0-44
  (0-9, A-Z, space 36, $ 37, % 38, * 39, + 40, - 41, . 42, / 43, : 44),
  pairs as 45a+b in 11 bits, a last single in 6.

## Error correction
- Reed-Solomon over GF(256), x^8+x^4+x^3+x^2+1 (0x11D), generator
  product of (x - 2^i) for i = 0..n-1.
- Blocks: group 1 (shorter) then group 2; data codewords interleaved
  column by column, then the EC codewords the same way.
- Remainder bits: v1 0, v2-6 7, v7-13 0, v14-20 3, v21-27 4, v28-34 3,
  v35-40 0. (qr.c doesn't need the table: it counts the free modules.)
- EC codewords per block / blocks, L: 7/1, 10/1, 15/1, 20/1, 26/1, 18/2,
  20/2, 24/2, 30/2, 18/4, 20/4, 24/4, 26/4, 30/4, 22/6, 24/6, 28/6, 30/6,
  28/7, 28/8, 28/8, 28/9, 30/9, 30/10, 26/12, 28/12, 30/12, 30/13, 30/14,
  30/15, 30/16, 30/17, 30/18, 30/19, 30/19, 30/20, 30/21, 30/22, 30/24,
  30/25 (versions 1-40).
- M: 10/1, 16/1, 26/1, 18/2, 24/2, 16/4, 18/4, 22/4, 22/5, 26/5, 30/5,
  22/8, 22/9, 24/9, 24/10, 28/10, 28/11, 26/13, 26/14, 26/16, 26/17, 28/17,
  28/18, 28/20, 28/21, 28/23, 28/25, 28/26, 28/28, 28/29, 28/31, 28/33,
  28/35, 28/37, 28/38, 28/40, 28/43, 28/45, 28/47, 28/49.
- Total codewords: 26 (v1) ... 3,706 (v40); data codewords 19/16 (v1 L/M)
  ... 2,956/2,334 (v40).

## Layout
- Finders at three corners, 1-module separators, timing patterns on row 6
  and column 6 (dark at even positions), the dark module at column 8,
  row 4v+9.
- Alignment centres: 6, then evenly spaced back from size-7 (v32 uses a
  step of 26), every pair except the three over the finders. Example: v7
  6, 22, 38; v40 6, 30, 58, 86, 114, 142, 170.
- Format information: 2 EC bits (L 01, M 00, Q 11, H 10) + 3 mask bits,
  BCH(15,5) with 0x537, XOR 0x5412; two copies around the finders.
- Version information (v7+): 6 bits + 12-bit BCH with 0x1F25, two 6x3
  blocks next to the top-right and bottom-left finders.

## Masks and penalty
- Masks (row i, column j): 0 (i+j)%2; 1 i%2; 2 j%3; 3 (i+j)%3;
  4 (i/2+j/3)%2; 5 (ij)%2+(ij)%3; 6 ((ij)%2+(ij)%3)%2; 7 ((i+j)%2+(ij)%3)%2
  (module flipped where the expression is 0).
- Penalty: N1 3 + (run - 5) per run of 5+ same-colour modules in a row or
  column; N2 3 per 2x2 same-colour block (overlapping); N3 40 per
  1:1:3:1:1 finder-like pattern with four light modules before or after;
  N4 10 per full 5% the dark share is away from 50%. Lowest total wins.
