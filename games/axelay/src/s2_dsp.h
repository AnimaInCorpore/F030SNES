/* s2_dsp.h: what stage 2's 68030 side (src/s2_pic.c) and its DSP program
 * (falcon/dsp/s2obj.asm; as C: tools/s2_dspmodel.c) say to each other.
 *
 * The DSP composes everything that is not the locked background: sprites, the
 * walker's head, the status line.  A pixel is an "ink", a CGRAM index, or 0
 * where the locked background shows.  Twelve pixels of a row make a block.  Of
 * the last picture the DSP keeps a sum for each block that had pixels: which of
 * them were not blank, and a hash of their inks.  Only blocks with another sum
 * (or a pen that has changed) are sent, all their pixels: a list of runs, over
 * the SSI into DMA record, that the 68030 walks (falcon/s2_walk.s).
 *
 * Bitmap pixel X is in block (X mod 384) / 12 of 32, so a pixel stays in its
 * block while the window moves over the bitmap.  A row of a picture is
 * S2D_BLOCKS blocks from the one the window's left edge is in; what they have
 * outside the window is drawn and kept as well.
 *
 * Commands, 24-bit words over the host port: */
#ifndef S2_DSP_H
#define S2_DSP_H

#define S2D_RING 384
#define S2D_BLOCKS 23
#define S2D_ROW (S2D_BLOCKS * 12)
#define S2D_TEXTS 48            /* the most cells of the status line */

/* TILES first count, words: VRAM words as the 68030 reads them (the low
 * byte's plane on top) into the 512 sprite tiles, from word `first` */
#define S2D_TILES 1
/* PENS n, n x (ink, RGB565) */
#define S2D_PENS 2
/* CELL col row flips, 16 words: a tile of the locked background; col 0-47 in
 * the ring, row 0-31; flips bit 0 x, 1 y.  Drawn anew: its pixels are unknown. */
#define S2D_CELL 3
/* BLANK col row: the same for a cell without a tile */
#define S2D_BLANK 4
/* TEXEL col row, 64 words: a character of the head (its pixels are the words' low bytes) */
#define S2D_TEXEL 5
/* TEXT n, n x (x y, base ink, 8 words): the status line's cells, 2 planes; x, y in the window */
#define S2D_TEXT 6
/* CODE LE LO CE CO END: the walker's displacements (below) */
#define S2D_CODE 7
/* FRAME, S2F_WORDS words, 272 words of OAM: compose and send.
 *
 * The DSP takes the next picture's words by interrupt while it composes and
 * sends this one (about 700; with more the port's handshake holds the 68030
 * back until the list is composed), and looks at them after that.  But with a
 * FRAME's last word the list before must be over: its number of words read
 * from the port, and the DMA set to the next buffer. */
#define S2D_FRAME 8

/* 9-12, 14 and 15, the second layer and the stars: the DSP's program and its model have them.
 * The 68030's side (src/s2_pic.c: #ifdef S2D_LAYER, S2D_STARS) gets them with S2D_WITH_LAYER
 * defined, once it keeps to the rule at the end of this part. */
#ifdef S2D_WITH_LAYER
/* The second layer: the background that is not locked, in cells of its own.  Its
 * table is S2D_NROWS rows of S2D_NCOLS cells, its tiles are in S2D_NTILES places. */
#define S2D_NCOLS 34
#define S2D_NROWS 41
#define S2D_NTILES 256          /* place 0 is not used */
/* NTILE place, 16 words: a tile as CELL has it */
#define S2D_NTILE 9
/* NCELLS at step n, n words: cells at, at + step ...: 0 (blank) or place | flips << 8
 * (bit 0 x, 1 y) | S2D_FRONT | palette's first ink << 16 */
#define S2D_NCELLS 10
#define S2D_FRONT 0x400         /* in front of the locked background, otherwise behind it */
/* LAYER n, n x (y0 y1 x col row line): for the next FRAME: rows y0 to y1 - 1 of the picture show
 * the table; x: where its first cell starts (-7 to 0), col: which column that is (they
 * go round), row: the band's first row in the table, line: the line below that row's top that
 * row y0 shows, or S2D_COLS: every column has its own */
#define S2D_LAYER 11
#define S2D_COLS 0x800000
/* COLUMNS 33 words: for these bands: the line of each column (they go round at 256), or S2D_COLS: none */
#define S2D_COLUMNS 12
#endif /* S2D_WITH_LAYER */
/* FORGET line: line & 255 of the bitmap is another on the page than the last list left it:
 * the next picture's row there is sent as a whole */
#define S2D_FORGET 13

#ifdef S2D_WITH_LAYER
/* STARS n, n words row << 16 | x << 8 | ink: single pixels behind everything, by rising row (0-223),
 * until the next STARS */
#define S2D_STARS 14
#define S2D_NSTARS 256
/* STARX y n, n words as the SNES has them (low byte first in 16 bits): row y + i's stars
 * are x - word i, modulo 256.  They stay, too. */
#define S2D_STARX 15

/* The head's texture and what 9-12, 14 and 15 bring share the DSP's memory: with the first
 * TEXEL all of the layer is gone, and the program's code for it, with the first of these the
 * texture is.  Before the layer's first command after a TEXEL, and not in one picture with a
 * head, the 68030 sends the code again: S2D_NCELLS S2D_LCODE 1 n and the n words of the block
 * of the boot image that is for P:S2D_LCODEP; then all tiles, cells, columns and stars.  To
 * the head it is the whole texture.  The boot leaves the code in its place. */
#define S2D_LCODE (S2D_NROWS * S2D_NCOLS)
#define S2D_LCODEP (0x4681 + S2D_LCODE) /* (X:DELTA is P:$4681) */
/* SLIDE line n d: the locked layer's lines (line + i) & 255 of the bitmap, i = 0 to n - 1, become what
 * the lines d before them were: (line + i - d) & 255.  n 1 to 224, d -32 to 32 and not 0.  The
 * lines are forgotten, too.  Before the picture's CELLs, BLANKs and FORGETs.  It is
 * part of the layer's code: not in one picture with a head, and after a head not before S2D_LCODE */
#define S2D_SLIDE 16
#endif /* S2D_WITH_LAYER */
/* SHADE at n, n words into a table: the next picture's pens 192-255 have a fixed colour added, another
 * from row to row.  From 0: S2D_LEVELS words, the grey that level + added level gives, RGB565 << 8 | 1;
 * from S2D_SHADEB: each pen's red, green and blue level; from S2D_SHADEL: pairs of a row and the level
 * added from there on, + 1, by rising row, and 255 at the end.  The table stays, but the list must come
 * for each such picture, and before the first of them FRAME must have S2F_ALL.  Afterwards the pens are
 * not what PENS made them.  Only beside a head: this is where the layer has its own. */
#define S2D_SHADE 17
#define S2D_LEVELS 63
#define S2D_SHADEB S2D_LEVELS
#define S2D_SHADEL (S2D_SHADEB + 3 * 64)
#define S2D_SHADES 95           /* the most pairs */


enum {                          /* the words of FRAME */
    S2F_B0, S2F_OFF,            /* the window's left edge: its block and the pixel in it */
    S2F_RY,                     /* its top row's cell line: bitmap y & 255 */
    S2F_ALL,                    /* 1: nothing on the page is known (or the window has jumped far) */
    S2F_BEHIND0, S2F_BEHIND1,   /* rows where priority 0 is behind the locked background: before 0, from 1 */
    S2F_M7Y0, S2F_M7Y1,         /* the head's rows */
    S2F_M7A, S2F_M7B, S2F_M7C, S2F_M7D,         /* 8.8; texel u = A x + (B (y + 1) & ~63) + CU at pixel x of row y */
    S2F_M7CU, S2F_M7CV,
    S2F_M7UL, S2F_M7US, S2F_M7UW,               /* x where row M7Y0 enters the texture by u (17.6), its step a row, the width */
    S2F_M7VL, S2F_M7VS, S2F_M7VW,               /* the same for v */
    S2F_M7VR,                                   /* 2^23 / |C|: pixels to a line of the texture (0: C is 0) */
    S2F_WORDS
};

/* The head's texture: 14 x 12 characters and a blank border of one texel */
#define S2D_TEXW 114
#define S2D_TEXH 98

/* The list, from the first pixel of row 0's first block on, 512 pixels a
 * row: 16-bit words, runs of (displacement, bytes to skip before it) and
 * for LIT the pixels.  n pixels: LIT even LE - n, odd LO - (n - 1); CLEAN (from
 * the clean bitmap) even CE - 2 n, odd CO - 2 (n - 1); LE itself only skips.
 * A row's CLEAN runs come first, then its LIT ones: skips are signed, and a
 * CLEAN run may go over pixels that a LIT one brings after it (gaps of one or
 * two pixels), so the runs must be walked in the list's order.
 * END ends it, with the number of words sent in the skip's place.  Up to 72 words
 * more than S2D_PAD can follow. */
#define S2D_PAD 32              /* words after END, to push it through the DMA's queue */

#endif
