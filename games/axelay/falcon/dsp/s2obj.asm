; s2obj.asm: stage 2's DSP program.  It composes what is not the locked
; background (sprites, the walker's head, the status line), compares each row
; with the one the page has and sends the differences as a list of runs over
; the SSI into DMA record.  What goes in and out: src/s2_dsp.h.  The same as
; plain C, which this must equal word for word: tools/s2_dspmodel.c; the check:
; tools/s2_dspsim.c.
;
; A row is LINE, one ink a word (with FLAG; 0 is blank), from the window's first block
; on.  Sprites are records in drawing order; two lists hold the ones on the current
; row, those behind the head (priority 0) and those in front.  The last picture is kept
; as one record a row in a circular heap: a word with a bit per block that sprites, the
; head or the status line reach, then two words for each of these: a sum over its 12
; pixels that holds which of them are not blank, and is another for other inks.
;
; Memory (32K words: Y:a is P:a, X:a is P:$4000 + a)
;   internal X  the colours: RGB565 << 8 by ink; bit 0 1, bit 1: a new colour, bit 2:
;               the head or the status line has it
;   internal Y  tables and scalars
;   internal P  the loops
;   Y:$0100 a row's lists  $0302 SPR  $0604 BUCKET  $0800 RING  $0C00 IN  $1000 MASK  $2000 TILES
;   X:$0100 LINE  $0300 KROW  $0400 lists, status line  $0681 DELTA
;   X:$1021 TEX  $1FB7 the heap
; Pictures with a second layer have no head: from DELTA to the heap there are then the
; layer's cells, its code, tiles and tables (LCELLS ...).

	include	'ioequ.inc'

TIE	equ	14

BLOCKS	equ	23
TEXTS	equ	48
FWORDS	equ	21			; S2F_WORDS
PAD	equ	32			; S2D_PAD

; external Y (P is the same memory).  Y:0, 1, 3, 6, $C, $18, $30, $60, $C0, $180, $301
; and $603 hold 0 to 11: the pixel that a bit of a mask stands for, times CS
CS	equ	$180C
BUF	equ	$0100			; 16
RTAB	equ	$0108			; a sprite's routine: at its size (8 or 16) + its flips
DREC	equ	$0114			; 4: the record that ends a list
TXG	equ	$011C			; status line, cells in a row: their y, first << 16 | how many; 0
RL	equ	$0181			; a row's runs of one kind: first pixel, the one after the last
ELIST	equ	$0296			; a row's blocks with pixels to send: first pixel and mask, and 0
CLIST	equ	$02C5			; and the ones with pixels to clear
SPR	equ	$0302			; 128 records of 6
BUCKET	equ	$0604			; by row: the first sprite that starts there; ENDF: one ends there
LDIS	equ	$06E4			; the displacement for n LIT pixels, << 8
RING	equ	$0800			; 1024 words to the SSI (16 bits, on top); between pictures OAM and tables
RINGM	equ	$03FF
IN	equ	$0C00			; 1024 words from the host port, as they came
SLACK	equ	320			; room for what comes until the next look at how full it is
TAIL	equ	72			; zeros behind a list: the SSI may go on into them
MASK	equ	$1000			; 256 lines of 16 words: the locked background is opaque
TILES	equ	$2000			; 32 x 16 characters as one sheet: 32 words a line, four pens a word

; external X (P is $4000 further)
CODE1	equ	$4000			; P: 256 words that no data access reaches (X:0-$FF is internal)
LINE	equ	$0100
LROW	equ	LINE+16			; (sprites start up to 15 pixels before)
ZEROS	equ	$0234			; an empty row's record
FRESH	equ	$0240			; 32 rows of 2 words: cells drawn anew
TEXTI	equ	$0280			; status line: x y, base ink
TXF	equ	$02E0			; by row, 32: the words of a record that is only status line, or 0
KROW	equ	$0300			; by line of the bitmap: its record, 0: not known
ACT0	equ	$0400			; the row's sprites behind the head, and DREC
ACT1	equ	$0480			; and before it
TEXTD	equ	$0501			; status line: 8 words a cell, two bits a pixel
DELTA	equ	$0681			; the head: steps through TEX, 16 phases of NT words
NT	equ	154
TEX	equ	$1021			; the head's texture: three thirds of 35 lines of 114, a byte each
TEXW	equ	114
THIRD	equ	33*TEXW
ROOM	equ	2*BLOCKS+2		; the most a record takes, and one
SCRAP	equ	$1FB7			; where a row goes that the heap has no room for
HEAP	equ	SCRAP+ROOM
HEAPE	equ	$35B0
CODE2	equ	HEAPE+$4000		; P
CDIS	equ	$3EE8			; the displacement for n CLEAN pixels, << 8; below: a row's STARX

; with a second layer, from DELTA to TEX's end (and what the heap can spare)
S2NC	equ	34			; S2D_NCOLS
LCELLS	equ	DELTA			; S2D_NROWS x 34
LCODE	equ	LCELLS+41*S2NC		; its code (P is $4000 further)
LCMAX	equ	806
LVAR	equ	LCODE+LCMAX
LNB	equ	LVAR			; the bands for the next picture
LHD	equ	LVAR+1			; 8: the columns that change on rows 8 n + i
LENT	equ	LHD+8			; 33 x 5: the cells to draw
LENTE	equ	LENT+33*5
LTILE	equ	LENTE-16		; 16 words a tile, from tile 1 on
LTEND	equ	LTILE+256*16
LSTAR	equ	HEAP			; 256 and an end
LBAND	equ	LSTAR+257		; 4 x 6: y0 y1 x col row line, and 255
LCOL	equ	LBAND+25		; 33: the columns' lines
LSLOT	equ	LCOL+33			; 33 x 4: the columns
LHEAP	equ	LSLOT+33*4
LOWL	equ	440			; LOWS, with a layer
; or, beside a head, for a fixed colour that changes from row to row (S2D_SHADE)
SHW	equ	LSTAR			; 63 greys
SHB	equ	SHW+63			; 64 x 3 levels
SHL	equ	SHB+192			; row, level + 1 ..., 255
SHP	equ	LHEAP-1			; the next pair

LOWS	equ	230			; words that must be queued for a row, with 4 a sprite
LOWT	equ	250			; and while there are rows of the status line to come
FLAG	equ	$400000			; an ink in LINE has it, a blank is 0

; internal Y
T	equ	$02			; the row's blocks with pixels
LPOS	equ	$04			; the walker's place, in LINE's addresses
YY	equ	$05			; the row
Y32	equ	$07			; 32 times
NACT0	equ	$0D			; sprites in ACT0
NACT1	equ	$0E			; and ACT1
TL0	equ	$0F			; their blocks; bit 0: with pens that have changed
TL1	equ	$10
BK	equ	$11			; its word in BUCKET
HP	equ	$12			; the heap: where the next record goes
HPS	equ	$6C			; (and where it is while there is no room)
HLIM	equ	$14			; the last place where one fits
KP	equ	$15			; KROW's place for the row
SEP	equ	$6D			; the first record before the head
HRP	equ	$17			; IN: the first word that is not read
RP	equ	$19			; the ring: where the next row's words go
CP	equ	$2A			; CLIST: where the next entry goes
INF	equ	$36			; IN: with more words there the host must wait
WORDS	equ	$1A			; sent before this row
LOW	equ	$1B			; the words that must be queued for the SSI to run
OB	equ	$1C			; the old record's blocks
FB	equ	$1D			; the row's blocks with fresh cells
FM	equ	$1E			; blocks that are not known
CU	equ	$6F			; blocks the window has uncovered
MB	equ	$6E			; and how many it has moved
CHG	equ	$21			; pens have changed: bit 0 any, bit 1 one below 128
ANYF	equ	$22			; there are fresh cells
PICSP	equ	$23			; rows may be slow ones
TXON	equ	$24			; bit 0: the SSI has had its first word; bit 1: a list goes out
TXNEW	equ	$25			; the status line has changed
TXSP	equ	$26			; there are rows of it to come
TXHERE	equ	$27			; this is one
TXOK	equ	$28			; bit 0: the ones without sprites are as they were; bit 1: TEX is
					; not clean, bit 2: there is a second layer, bit 3: its
					; columns have lines of their own, bit 4: the sprites'
					; upper pens change from row to row
TXM	equ	$29			; its blocks
CNT	equ	$2C
HV	equ	$2D			; v + 512 at the segment's start
HK	equ	$2E			; its third
TMP0	equ	$2F
TMP1	equ	$31
TMP2	equ	$32
M12	equ	$33			; a block's pixels in its first word: bits 10 to 21
C400	equ	$34
C12	equ	$35
MANY	equ	CNT			; sprites started in this row
BE0	equ	$37			; F_BE0, F_BE1, F_Y0, F_Y1
BE1	equ	$38
HY0	equ	$1F
HY1	equ	$20
BYU	equ	$39			; B (y + 1), D (y + 1)
BYV	equ	$3A
KLE	equ	$61			; displacement << 8: LE, a skip
KEND	equ	$62			; and END
OLDY	equ	$63			; the last picture's top line
NTEXT	equ	$64			; the status line's cells
TXY0	equ	$65			; its rows
TXY1	equ	$66
XT	equ	$67			; DELTA's first pixel
OLDB	equ	$68			; the last picture's first block
OLDO	equ	$69			; and pixel in it
TABA	equ	$6A			; the matrix DELTA is for
TABC	equ	$6B
DXT	equ	$AF			; DELTA - XT
HCU	equ	$B0			; F_CU + 256 + 256 TEX: the column with TEX on it
HCV	equ	$B1			; F_CV + 512
ENDF	equ	$B2			; what BUCKET is to say of a last row: bit 23, and 22 behind the head, 21 before
LOWB	equ	$FC			; LOWS or LOWT
SEP3	equ	$FD			; the first record of priority 3
HEAPV	equ	$FE			; HEAP or LHEAP
LOWV	equ	$FF			; LOWS or LOWL
LOWU	equ	$EE			; LOWT or LOWL
; with a layer, where the head has its own
NB	equ	BYU			; how many cells are behind the locked background
NF	equ	BYV			; and before it
LQ	equ	HV			; 2 (a column's line - y)
ZERO	equ	$B3			; 0
CL	equ	$B4			; 12: constants, as addspr needs them
RMSK	equ	$3B			; the ring as a mask
QMAX	equ	$3C			; as many words may be queued before a row
PST	equ	$3D			; bit 0: cmpe is a jump to chk; bit 1: the ring may lack room for a row
ONE	equ	$3E
C32	equ	$3F
K12	equ	$13			; a twelfth
CEND	equ	$16			; the stop's r3 as a block
MOVED	equ	$2B			; the window has moved to other blocks
MUL4	equ	$08			; 4: pixel k of a tile word to the bottom
MUL8	equ	$40			; 8: pixel k of a status line word
HB	equ	$48			; 8: what brings OAM's high bits of sprite 7 - k to bits 16 and 17
T4	equ	$50			; 16: four bits to four pens
T2	equ	$70			; 16: to four of a status line word
PCH	equ	$80			; 8: 1 for a palette with changed pens
FLD	equ	$88			; 3: field k of three: its mask's complement
FSH	equ	$8B			; 3: and its factor
TSH	equ	$8E			; 3: TEX's: minus the factor that brings third k down
BND	equ	$91			; 2: v where the second and the last third begin
ONES	equ	$93			; 28: blocks from i - 2 on
POW	equ	$C1			; 24: 2^i
FR	equ	$D9			; FRAME's words
F_B0	equ	FR+0
F_OFF	equ	FR+1
F_RY	equ	FR+2
F_ALL	equ	FR+3
F_BE0	equ	FR+4
F_BE1	equ	FR+5
F_Y0	equ	FR+6
F_Y1	equ	FR+7
F_A	equ	FR+8
F_B	equ	FR+9
F_C	equ	FR+10
F_D	equ	FR+11
F_CU	equ	FR+12
F_CV	equ	FR+13
F_UL	equ	FR+14
F_US	equ	FR+15
F_UW	equ	FR+16
F_VL	equ	FR+17
F_VS	equ	FR+18
F_VW	equ	FR+19
F_VR	equ	FR+20
; (with a layer there is no matrix)
LDD	equ	F_A			; a column's address, twice, and this is its first pixel in LINE
LBP	equ	F_B			; the next band
LBE	equ	F_C			; the row after this one, 255: there is none
LSP	equ	F_D			; the next star
LLIM	equ	F_CU			; the cells go round here
LLN	equ	F_CV			; the band's line
EB	equ	F_UL			; the ends of the lists
EF	equ	F_US
UB	equ	F_UW			; their cells' blocks
UF	equ	F_VL
UBO	equ	F_VS			; and of the ones that may be from before
UFO	equ	F_VW
LST	equ	F_VR
HM	equ	$F0			; 12: the blocks' weights: 2^(11 + pixel) and a little

; a sprite's record
S_TP	equ	0			; its words on row 0, if it had one: 32 more a row (or less: upside down)
S_DP	equ	1			; its first pixel in LINE
S_RT	equ	2			; its routine
S_BI	equ	3			; its palette's ink
S_LL	equ	4			; last row - 128 << 16 | next in the bucket
S_TM	equ	5			; its blocks; bit 0: some of its pens have changed
	org	p:$0000
	jmp	start2
; (vectors that nothing uses.)  Four pens of a cell of the second layer, all of them lit: y0
; the word, y1 = $20 takes the first to a1 and leaves the rest in a0, x0 the ink; to r0 on in
; steps of n0.  It ends two loops: a cell's two words, and the cells (drw).
lop:	mpy	y0,y1,a
	add	x0,a	a0,y0
	dup	3
	mpy	y0,y1,a	a1,x:(r0)+n0
	add	x0,a	a0,y0
	endm
lend:	move	a1,x:(r0)+n0
lnxt:	move	(r5)+
lrts:	rts

	if	LTEND>SCRAP
	fail	LTEND>SCRAP
	fail	'the tiles of the layer are too long'
	endif
	org	p:$0010			; SSI transmit data: a fast interrupt
	movep	y:(r6)+,x:m_tx
	nop
	movep	y:(r6)+,x:m_tx		; (with an underrun: the same)
	nop

	org	p:$0020			; a word from the host: likewise (r7 is only for this)
	movep	x:m_hrx,y:(r7)+
	nop

; (vectors that nothing uses)
	org	p:$0014

; The locked background over a block (r2): where a's bits are set from the top on, x0 = 0
mskm:	do	#12,_g
	lsl	a	x:(r2),b
	tcs	x0,b
	move	b1,x:(r2)+
_g:	rts
mskf:	rep	#12				; a1 = 0
	move	a1,x:(r2)+
	rts
	if	@cvi(*)>$20
	fail	'too much before the host vectors'
	endif

	org	p:$0022

; n3 pixels of the head from r0 on, over what is there.  x0 holds the texture word of
; the first, r5 points at the second's, n5 is the step to the third's, r1 at the next
; step in DELTA; y1 = TSH's, x1 = $FF, y0 = FLAG.
hdt:	do	n3,_e
	mpy	-x0,y1,a	x:(r5)+n5,x0
	and	x1,a	x:(r0),b
	tne	y0,b
	add	a,b	x:(r1)+,n5
	move	b1,x:(r0)+
_e:	rts
; The same where there is nothing yet; r2 = ZERO
hdb:	move	x:-(r0),b
	do	n3,_e
	mpy	-x0,y1,a	b,x:(r0)+
	and	x1,a	x:(r5)+n5,x0	y:(r2),b
	tne	y0,b
	add	a,b	x:(r1)+,n5
_e:	move	b,x:(r0)+
	rts
; NT steps of u (r4, a holds the first) and v (r1, x0 the first) make a phase of DELTA (r2)
dsum:	do	#NT,_e
	add	x0,a	y:(r1)+,x0
	move	a,x:(r2)+	y:(r4)+,a
_e:	rts
or8:	move	a1,x0				; b = both planes' bytes of a, or'ed
	move	#>$8000,y0
	mpy	x0,y0,b
	or	x0,b
	and	x1,b
	rts
	if	@cvi(*)>$40
	fail	'too much for the vectors'
	endif

; Four bits of w, f times too low, to the bottom, as a table's index (y0) in d
nib	macro	w,f,d				; four bits of w >> 23 - log2 f, as pens
	move	#>f,y1
	mpy	w,y1,a
	and	x1,a
	or	y0,a
	move	a1,d
	endm

; ---------------------------------------------------------------------------
; Internal P

	org	p:$0040

; A list's sprites, from r3 on: its last entry's routine is dlend.  n1 = 32 rows down,
; n0 = 4, x1 = 15, y1 = MUL4's first, r4 at its second, m4 = 3.
next1	macro				; on to the sprite of record r2
	move	y:(r2)+,r1
	move	y:(r2)+,r0
	move	y:(r2)+,r5
	move	y:(r2)+,x0
	jmp	(r5)
	endm
dlist:	move	x:(r3)+,r2
	nop
	next1

; Four pens a word (y0); a pen of 0 leaves the pixel.  tne: the palette's ink takes
; the old one's place, and the pen is added to either.
px4	macro	dir
	mpy	y0,y1,a	x:(r0),b	y:(r4)+,y1
	and	x1,a
	tne	x0,b
	add	a,b
	mpy	y0,y1,a	b,x:(r0)dir	y:(r4)+,y1
	and	x1,a	x:(r0),b
	tne	x0,b
	add	a,b
	mpy	y0,y1,a	b,x:(r0)dir	y:(r4)+,y1
	and	x1,a	x:(r0),b
	tne	x0,b
	add	a,b
	mpy	y0,y1,a	b,x:(r0)dir	y:(r4)+,y1
	and	x1,a	x:(r0),b
	tne	x0,b
	endm
; Four words or two, the next one looked at while the last pixel goes out.  wn draws
; word n, kn leaves it out.
sprow	macro	dir,skip,w1,w2,w3,k0,k1,k2,k3
	move	y:(r1)+,a
	tst	a	a,y0
	jeq	<k0
	px4	dir
	add	a,b	y:(r1)+,a
	tst	a	b,x:(r0)dir	a,y0
	jeq	<k1
w1:	px4	dir
	add	a,b	y:(r1)+,a
	tst	a	b,x:(r0)dir	a,y0
	jeq	<k2
w2:	px4	dir
	add	a,b	y:(r1)+,a
	tst	a	b,x:(r0)dir	a,y0
	jeq	<k3
w3:	px4	dir
	add	a,b	x:(r3)+,r2
	move	b,x:(r0)dir
	next1
k0:	move	y:(r1)+,a
	tst	a	x:(r0)skip,b	a,y0
	jne	<w1
k1:	move	y:(r1)+,a
	tst	a	x:(r0)skip,b	a,y0
	jne	<w2
k2:	move	y:(r1)+,a
	tst	a	x:(r0)skip,b	a,y0
	jne	<w3
k3:	move	x:(r3)+,r2
	nop
	next1
	endm
sf4v:	move	(r1)-n1
	jmp	<sf4b
sf4:	move	(r1)+n1
sf4b:	sprow	+,+n0,sfw1,sfw2,sfw3,sfk0,sfk1,sfk2,sfk3
sf2v:	move	(r1)-n1
	jmp	<sf2b
sf2:	move	(r1)+n1
sf2b:	move	y:(r1)+,a
	tst	a	a,y0
	jeq	<sfk2
	jmp	<sfw2
sb4v:	move	(r1)-n1
	jmp	<sb4b
sb4:	move	(r1)+n1
sb4b:	sprow	-,-n0,sbw1,sbw2,sbw3,sbk0,sbk1,sbk2,sbk3
sb2v:	move	(r1)-n1
	jmp	<sb2b
sb2:	move	(r1)+n1
sb2b:	move	y:(r1)+,a
	tst	a	a,y0
	jeq	<sbk2
	jmp	<sbw2
dlend:	rts

; A row against the one the page has.  A block's sum of 2 x LINE x HM has, FLAG being
; 2^22 and HM[k] about 2^(11 + k), a bit for each pixel that is not blank, the first in
; bit 10 of a1, and below them something of all its inks: the two words of its record.
; The same sum: done with, and blank again; another: the pixels to send go to ELIST, the
; ones to clear (blank now but not before) to CLIST.
; b, from the top: the blocks to look at, 24 bits, the last a stop; the ones that both
; pictures have.  r3 a block before the first, n3 = 12; r1 the old record's words, r5 the
; new one's, r4 HM, m4 = 11, r2 ELIST, CP CLIST.
cmpr:	asl	b	(r3)+n3
	jcc	<cmpr
cmp2:	move	r3,r0
	jclr	#8,b1,odd
	clr	a	x:(r0)+,x0	y:(r4)+,y0
	dup	11
	mac	x0,y0,a	x:(r0)+,x0	y:(r4)+,y0
	endm
	mac	x0,y0,a	x:(r1)+,x1
	move	a,x:(r5)+	a,y1
	move	x:(r1)+,x0
	sub	x,a	a0,x:(r5)+
	jne	<cmpc
cmpe:	move	a,x:(r3)+			; (or a jump to chk)
	dup	11
	move	a,x:(r3)+
	endm
	asl	b
	jcs	<cmp2
	jmp	<cmpr
cmpc:	tfr	y1,a	y:<M12,x0
	and	x0,a	y:<CP,r0
	jeq	<_n
	move	r3,y:(r2)+
	move	a1,y:(r2)+
_n:	not	a
	and	x1,a
	and	x0,a
	jeq	<cmpr
	lsl	a	a1,x1			; what is lit in gaps of one or two pixels comes after
	or	x1,a				; it: clear those, too
	lsl	a	a1,x1
	or	x1,a
	lsr	a	a1,x1
	and	x1,a
	lsr	a	a1,x1
	and	x1,a	r3,y:(r0)+
	move	a1,y:(r0)+
	asl	b	r0,y:<CP
	move	(r3)+n3
	jcs	<cmp2
	jmp	<cmpr

; The same sum, but there are pens with new colours: is one of them in it?
chk:	tfr	y1,a	r1,n1
	tst	a	(r0)-
	jeq	<_z
	move	x:(r0)-,r1
	clr	a	#0,y0
	move	r2,n2
	do	#6,_l
	or	y0,a	x:(r0)-,r2
	move	x:(r1),y0
	or	y0,a	x:(r0)-,r1
	move	x:(r2),y0
_l:	or	y0,a	n1,r1
	move	n2,r2
	jset	#1,a1,cmpc
_z:	clr	a
	rep	#12
	move	a,x:(r3)+
	asl	b
	jcs	<cmp2
	jmp	<cmpr

; The runs of a list of blocks and masks (r0), to RL: r1.  With s = c & -c the lowest bit
; of c, the first pixel of its first run, c + s has the bit after that run as its lowest,
; and without that one it is the rest of c.  y1 = CS.
edges:	move	#>RL,r1
	move	y:(r0)+,a
edg0:	tst	a	a1,y0			; y0: the block's first pixel
	jeq	<_z
	move	y:(r0)+,a
_r:	neg	a	a1,x0
	and	x0,a
	add	x0,a	a1,x1
	mpy	x1,y1,b	a1,x0
	neg	a	b1,r2
	and	x0,a
	eor	x0,a	a1,x1			; a the rest, x1 the end's bit, r2 for the start's
	jeq	<_q
	mpy	x1,y1,b	y:(r2),x1
	tfr	y0,b	b1,r2
	add	x1,b
	tfr	y0,b	b,y:(r1)+
	move	y:(r2),x1
	add	x1,b
	move	b,y:(r1)+
	jmp	<_r
_q:	jset	#22,x1,_o
	mpy	x1,y1,b	y:(r2),x1
	tfr	y0,b	b1,r2
	add	x1,b
	tfr	y0,b	b,y:(r1)+
	move	y:(r2),x1
	add	x1,b	y:(r0)+,a
	move	b,y:(r1)+
	jmp	<edg0
_o:	tfr	y0,b	y:(r2),x1		; to the block's end
	add	x1,b
	move	b,y:(r1)+
_n:	tfr	y0,b	y:<C12,x0		; and on into the next?
	move	y:(r0)+,a
	add	x0,b	a1,y0
	cmp	b,a	y:<C400,x0
	jne	<_x
	move	y:(r0)+,a
	add	x0,a
	jset	#22,a1,_n			; through all of it
	neg	a	a1,x0
	and	x0,a
	eor	x0,a	a1,x1
	mpy	x1,y1,b	a1,a			; (the rest, clean again)
	tfr	y0,b	b1,r2
	nop
	move	y:(r2),x1
	add	x1,b
	tst	a	b,y:(r1)+
	jne	<_r
	move	y:(r0)+,a
	jmp	<edg0
_x:	move	b,y:(r1)+
	jmp	<edg0
_z:	rts

; x1 LIT runs from RL (r0).  r5 LDIS, y0 = $100, y1 = 1, m4 = RINGM, b the walker's place.
; Two pointers to the colours take turns; the inks are blank again behind them.  a and
; the ring (r4): a pixel behind, the first word written is the skip.
lit:	move	y:(r0)+,a
	do	x1,_r
	sub	b,a	a1,x1
	move	a,x0	y:(r0)+,b
	mpy	x0,y0,a	x1,r3
	tfr	b,a	a0,x0
	sub	x1,a	x:(r3),r1
	add	y1,a	a1,n5
	lsr	a	a1,n4
	move	y:(r5+n5),x1
	move	x1,y:(r4)+
	tfr	x0,a	a1,n3
	move	#0,x0
	lua	(r4)+n4,n5
	do	n3,_e
	move	x0,x:(r3)+
	move	x:(r3),r2
	move	x:(r1),a	a,y:(r4)+
	move	x0,x:(r3)+
	move	x:(r3),r1
	move	x:(r2),a	a,y:(r4)+
_e:	move	a,y:(r4)
	move	n5,r4
	move	y:(r0)+,a
_r:	rts

; Cells of the status line: x0 of them; r3 in TEXTI, r1 their words of this row, n1 = 8,
; n0 = F_OFF, x1 = 3, y1 = MUL8's first, r4 at its second, m4 = 7.
cells:	do	x0,_c
	move	x:(r3)+,r0
	move	x:(r3)+,x0
	move	(r0)+n0
	move	x:(r1)+n1,y0
	mpy	y0,y1,a	y:(r4)+,y1
	do	#7,_p
	and	x1,a	x:(r0),b
	tne	x0,b
	add	a,b
	mpy	y0,y1,a	b,x:(r0)+	y:(r4)+,y1
_p:	and	x1,a	x:(r0),b
	tne	x0,b
	add	a,b
	move	b,x:(r0)
_c:	rts

; x1 CLEAN ones.  r3 CDIS, r4 and m4 the ring
cln:	move	y:(r0)+,a
	do	x1,_r
	sub	b,a	a1,x1
	move	a,x0	y:(r0)+,b
	mpy	x0,y0,a
	tfr	b,a	a0,x0
	sub	x1,a
	move	a1,n3
	move	y:(r0)+,a
	move	x:(r3+n3),x1
	move	x1,y:(r4)+
	move	x0,y:(r4)+
_r:	rts

; The loader, for what is not internal P: blocks of space (0 P, 1 X, 2 Y),
; address, count, words; 3 ends them.
OVL	equ	*				; (once it has run, `out` comes here)
start2:
	movep	#1,x:m_pbc
ld_blk:	jsr	<getw
	move	#>3,x0
	cmp	x0,a
	jeq	init
	move	a1,x1
	jsr	<getw
	move	a1,r0
	jsr	<getw
	move	a1,x0
	move	x1,a
	tst	a
	jeq	<_p
	do	x0,_ye
	jsr	<getw
	move	a1,y:(r0)+
_ye:	jmp	ld_blk
_p:	do	x0,_pe
	jsr	<getw
	movem	a1,p:(r0)+
_pe:	jmp	ld_blk
getw:	jclr	#m_hrdf,x:m_hsr,getw
	movep	x:m_hrx,a
	rts
	if	@cvi(*)>$200
	fail	'internal P is full'
	endif

; ---------------------------------------------------------------------------
; Internal Y as it starts

	org	y:$0000
	dc	0,1,0,2,0,0,3,0	; $00
	dc	$10,$400,$10000,$400000,4,0,0,0	; $08
	dc	0,0,HEAP,699051,0,0,22+BLOCKS,IN	; $10
	dc	5,0,0,0,0,0,0,0	; $18
	dc	0,0,0,0,0,1,0,0	; $20
	dc	2,0,0,0,0,0,0,0	; $28
	dc	6,0,0,$3FFC00,$000400,12,RINGM-SLACK,0	; $30
	dc	0,0,0,RINGM,RINGM-583,0,1,32	; $38
	dc	$4,$10,$40,$100,$400,$1000,$4000,$10000	; $40
	dc	$200,$800,$2000,$8000,$2,$8,$20,$80	; $48
	dc	0,$2,$80,$82,$2000,$2002,$2080,$2082	; $50
	dc	$80000,$80002,$80080,$80082,$82000,$82002,$82080,$82082	; $58
	dc	7,0,0,0,0,0,0,0	; $60
	dc	0,0,0,0,HEAP,0,0,0	; $68
	dc	0,$8000,$20000,$28000,$80000,$88000,$A0000,$A8000	; $70
	dc	$200000,$208000,$220000,$228000,$280000,$288000,$2A0000,$2A8000	; $78
	dc	0,0,0,0,0,0,0,0	; $80
	dc	$00FFFF,$FF00FF,$FFFF00,$10000,$100,1,$FFFF80,$FF8000	; $88
	dc	$800000,34*256,67*256,$FFFFFE,$FFFFFE,$FFFFFE,$7FFFFE,$3FFFFE	; $90
	dc	$1FFFFE,$0FFFFE,$07FFFE,$03FFFE,$01FFFE,$00FFFE,$007FFE,$003FFE	; $98
	dc	$001FFE,$000FFE,$0007FE,$0003FE,$0001FE,$0000FE,$00007E,$00003E	; $A0
	dc	$00001E,$00000E,$000006,$000002,0,0,0,0	; $A8
	dc	0,0,0,0,$40,$100,16,$FF	; $B0
	dc	224,256,$10000,$80000,$1E,$F00,TILES,$1000	; $B8
	dc	8,$1,$2,$4,$8,$10,$20,$40	; $C0
	dc	$80,$100,$200,$400,$800,$1000,$2000,$4000	; $C8
	dc	$8000,$10000,$20000,$40000,$80000,$100000,$200000,$400000	; $D0
	dc	$800000,0,0,0,0,0,0,0	; $D8
	dc	0,0,0,0,0,0,0,0	; $E0
	dc	0,0,0,0,0,0,LOWT,0	; $E8
	dc	$00087B,$001012,$002005,$004065,$008009,$0100C6,$020005,$040007	; $F0
	dc	$08006A,$100090,$20006D,$400019,0,0,HEAP,LOWS	; $F8
	org	y:RTAB+8
	dc	sf2,sb2,sf2v,sb2v
	dc	0,LROW,dlend,0			; DREC
	dc	sf4,sb4,sf4v,sb4v
	org	y:$0180
	dc	9
	org	y:$0301
	dc	10
	org	y:$0603
	dc	11

; ---------------------------------------------------------------------------
; External P

	org	p:RING				; once, before there is anything in the ring
init:	andi	#$fb,omr			; X/Y:$0100-$01FF external
	move	#>OVLAT,r0
	move	#>OVL,r1
	do	#OVLN,_o
	movem	p:(r0)+,x0
	movem	x0,p:(r1)+
_o:
	movep	#0,x:m_bcr
	movep	#0,x:m_crb
	movep	#$4000,x:m_cra			; 16-bit words
	movep	#$01C0,x:m_pcc
	movep	#$0030,x:m_pcddr
	movep	#$1a00,x:m_crb			; TE, network, synchronous
	movep	#$0020,x:m_pcd			; SC2 high: record may take words
	movep	#$3800,x:m_ipr			; the SSI before the host
	move	#$ffff,m0
	move	m0,m1
	move	m0,m2
	move	m0,m3
	move	m0,m4
	move	m0,m5
	move	#>RINGM,m6
	move	m6,m7
	clr	a	#>1,x1
	move	#0,r0
	do	#256,_w				; colours are never 0 but for ink 0
	move	x1,x:(r0)+
_w:	move	a,x:$0000
	move	#>LCODE-$100,x0			; (the first head clears TEX)
	do	x0,_x
	move	a,x:(r0)+
_x:	move	#>MASK,r0
	move	#>$4000-MASK,x0
	do	x0,_z
	move	a,y:(r0)+
_z:	move	#>IN,r7
	andi	#$fc,mr
	jmp	mainr

	org	p:RING+96
; The walker's displacements for n pixels, as the SSI sends them.
; (Only between the boot and the first picture: this is the ring.)
c_code:	move	#5,n0
	jsr	need
	jsr	get8
	move	a0,y:KLE
	jsr	get8
	move	a0,y:<TMP1
	jsr	get8
	move	a0,y:<TMP2
	jsr	get8
	move	a0,y:<TMP0
	jsr	get8
	move	a0,y:KEND
	move	#>LDIS,r1			; n even: LE - n, odd: LO - (n - 1)
	move	y:KLE,a
	move	y:<TMP1,b
	move	#>$200,x0
	do	#BLOCKS*6+1,_a
	move	a1,y:(r1)+
	sub	x0,a	b1,y:(r1)+
	sub	x0,b
_a:	move	#>CDIS,r1			; CE - 2 n, CO - 2 (n - 1)
	move	y:<TMP2,a
	move	y:<TMP0,b
	move	#>$400,x0
	do	#BLOCKS*6+1,_b
	move	a1,x:(r1)+
	sub	x0,a
	move	b1,x:(r1)+
	sub	x0,b
_b:	rts

OVLAT	equ	RING+64
	org	p:OVL,p:OVLAT			; to where the loader was
out:	move	y:(r3),b
	tst	b	b1,x0
	jeq	<_x
	move	r0,r1
	move	r0,n4
	move	#2,n3
	clr	a
	do	x0,_l
	move	x:(r0)+,x0
	move	x0,r2
	nop
	move	(r2)+n2
	move	y:(r2)+,b
	cmp	y0,b	y:(r2),y1
	jlt	<_n
	or	y1,a	x0,x:(r1)+
_n:	nop
_l:	move	a1,y:(r3+n3)
	move	#>DREC,x0
	move	x0,x:(r1)
	move	r1,a
	move	n4,x0
	sub	x0,a
	move	a1,y:(r3)
_x:	rts
OVLN	equ	*-OVL
	if	@cvi(*)>$200
	fail	'too much for the place of the loader'
	endif

	org	p:CODE2
; The commands are read from IN by r0 (m0 = RINGM), up to where n words have come:
want	macro	n
	move	#n,n0
	jsr	need
	endm
mainr:	move	y:<HRP,r0
	move	y:<RMSK,m0
main:	want	2				; (every command has a word more)
	move	y:(r0)+,n1
	move	#>cmds,r1
	nop
	movem	p:(r1+n1),r1
	nop
	jsr	(r1)
	jmp	main
; Wait for n0 words.  The host is let in while there is room, and a list that is still
; going out is looked after.
need:	jclr	#1,y:<TXON,_b
	jsr	drain
_b:	move	r7,a
	move	r0,x0
	sub	x0,a	y:<RMSK,x0
	and	x0,a	y:<INF,x0
	move	a1,a
	cmp	x0,a	n0,x0
	jgt	ndfull
	bset	#m_hrie,x:m_hcr
ndc:	cmp	x0,a
	jge	ndx
get:	jmp	need
ndfull:	bclr	#m_hrie,x:m_hcr
	jmp	ndc
ndx:	rts
; All of the list is out, but for some zeros: stop, and its length to the 68030
drain:	jsr	queue
	move	#>TAIL,x0
	cmp	x0,a	y:<WORDS,x0
	jgt	_x
	bclr	#TIE,x:m_crb
	bclr	#1,y:<TXON
	movep	x0,x:m_htx
_x:	rts
; a = the words in the ring, x0 = RINGM.  Whoever waits for it must look after the host, too
; (among commands HRP is not up to date: need puts that right)
queue:	jsr	flow
	move	y:<RP,a
	move	r6,x0
	sub	x0,a	y:<RMSK,x0
	and	x0,a
	move	a1,a
	rts
; While a picture is made: is there still room for what may come until the next look?
flow:	move	r7,a
	move	y:<HRP,x0
	sub	x0,a	y:<RMSK,x0
	and	x0,a	y:<INF,x0
	move	a1,a
	cmp	x0,a
	jle	_x
	bclr	#m_hrie,x:m_hcr
_x:	rts
cmds:	dc	ndx,c_tiles,c_pens,c_cell,c_blank,c_texel,c_text,c_code,c_frame
	dc	l_tile,c_ncell,l_layer,l_cols,c_forget,l_stars,l_starx
	dc	c_slide				; (this is with the layer)
	dc	c_shade

; Cells of the second layer: n of them, `step` places apart.  Its code comes this way, too.
c_ncell:
	want	3
	move	y:(r0)+,b
	move	#>LCODE-LCELLS,x0
	cmp	x0,b
	jge	_c
	jsclr	#2,y:<TXOK,enter		; (leaves b)
_c:	bset	#1,y:<TXOK			; (the code goes over DELTA, too)
	move	#>LCELLS,x0
	add	x0,b
	move	b1,r1
	move	y:(r0)+,n1
	move	y:(r0)+,x0
	jmp	lget
; x0 words to X:r1 on
lget1:	move	#1,n1
lget:	move	x0,a
	tst	a
	jeq	_x
	do	x0,_x
	want	1
	move	y:(r0)+,x0
	move	x0,x:(r1)+n1
_x:	rts
; The last list must be out.  (From here on `flow` is right among commands, too.)
lout:	move	r0,y:<HRP
	jclr	#1,y:<TXON,_x
	jsr	drain
	jmp	lout
_x:	rts

; A line of the bitmap is not known any more: the row there is sent as a whole
c_forget:
	move	y:(r0)+,a
forgot:
	move	#>$FF,x0
	and	x0,a	#>KROW,x0
	or	x0,a
	move	a1,r1
	clr	a
	move	a,x:(r1)
	rts

; The table for `shade`: n words from `at` on.  The heap makes room for it.
c_shade:
	want	2
	move	y:(r0)+,a
	move	#>SHW,x0
	add	x0,a	y:(r0)+,x0
	move	a1,r1
	bset	#4,y:<TXOK
	move	#>SHL,a
	move	a1,x:SHP
	move	#>LOWL,a			; (a row can take longer)
	move	a1,y:LOWV
	move	#>LHEAP,a
	move	a1,y:HEAPV
	move	y:<HP,b
	cmp	a,b
	jge	lget1
	move	a1,y:<HP
	jmp	lget1
; Pens 192 to 255 for this row, if another level is added from here on
shade:	move	#0,r2
	move	x:SHP,r1
	move	y:<YY,a
_l:	move	x:(r1)+,x0
	cmp	x0,a
	jlt	_e
	move	x:(r1)+,r2
	move	r1,x:SHP
	jmp	_l
_e:	move	r2,a
	tst	a	#>SHW-1,x0
	jeq	_x
	add	x0,a	#>$F80001,x1		; red, and "never 0"
	move	a1,r0
	move	a1,r2
	move	a1,r5
	move	#>SHB,r1
	move	#192,r3
	move	#>$07E000,x0			; green
	move	#>$001F00,y1			; blue
	do	#64,_x
	move	x:(r1)+,n0
	move	x:(r1)+,n2
	move	x:(r1)+,n5
	move	x:(r0+n0),a
	and	x1,a	x:(r2+n2),b
	and	x0,b	x:(r5+n5),y0
	add	b,a	y0,b
	and	y1,b
	add	b,a
	move	a1,x:(r3)+
_x:	rts

; A character of the head: line 2 + 8 row + j of 100, in one or two of the thirds
c_texel:
	jsset	#1,y:<TXOK,leave
	want	2
	move	y:(r0)+,a
	rep	#3
	lsl	a
	move	#>1,x0
	add	x0,a
	move	a1,y:<TMP0			; its first texel in a line
	move	y:(r0)+,a
	rep	#3
	lsl	a
	move	#>2,x0
	add	x0,a
	move	a1,y:<TMP1
	do	#8,_l
	want	8
	move	#BUF,r2
	do	#8,_g
	move	y:(r0)+,a
	move	#>$FF,x0
	and	x0,a
	move	a1,r1
	move	a1,y:(r2)+
	bset	#2,x:(r1)
_g:	move	y:<TMP1,a			; third k has lines 33 k to 33 k + 34
	move	#FLD,r3
	move	#FSH,r4
	do	#3,_t
	tst	a	a,b
	jlt	_s
	move	#>35,x0
	cmp	x0,b
	jge	_s
	move	b1,x0
	move	#>TEXW,y0
	mpy	x0,y0,b	y:<TMP0,x0
	asr	b	y:(r3),x1
	move	b0,b
	add	x0,b
	move	#>TEX,x0
	add	x0,b	y:(r4),y1
	move	b1,r1
	move	#BUF,r2
	move	a1,y:<TMP2
	do	#8,_p
	move	y:(r2)+,x0
	mpy	x0,y1,a	x:(r1),b
	asr	a
	and	x1,b
	move	a0,x0
	or	x0,b
	move	b1,x:(r1)+
_p:	move	y:<TMP2,a
_s:	move	(r3)+
	move	(r4)+
	move	#>33,x0
	sub	x0,a
_t:	move	y:<TMP1,a
	move	#>1,x0
	add	x0,a
	move	a1,y:<TMP1
_l:	clr	a				; (ink 0 is none)
	move	a,x:$0000
	rts

; A picture's head: what goes on from row to row, and DELTA when the matrix is new
headt:	jsr	flow
	move	y:<HY1,a
	move	y:<HY0,x0
	sub	x0,a
	jle	_x
	move	a1,n2
	; the columns it is in, from the least of the rows' left ends ...
	move	y:F_UL,x0
	move	y:F_VL,x1
	move	y:F_US,y0
	move	y:F_VS,y1
	move	#>$7FFFFF,a
	do	n2,_a
	tfr	x0,b
	cmp	x1,b
	tlt	x1,b
	cmp	b,a
	tgt	b,a
	tfr	x0,b
	add	y0,b
	tfr	x1,b	b1,x0
	add	y1,b
	move	b1,x1
_a:	move	#>63,x0
	add	x0,a	#>$20000,y1
	jge	_b
	clr	a
_b:	move	a1,x0
	mpy	x0,y1,a
	move	a1,y:<TMP0
	jsr	flow
	; ... to the greatest of their right ones
	move	y:F_UL,a
	move	y:F_UW,x0
	add	x0,a	y:F_VL,b
	move	y:F_VW,x1
	add	x1,b	a1,x0
	move	b1,x1
	move	y:F_VS,y1
	move	#>$800000,a
	do	n2,_c
	tfr	x0,b
	cmp	x1,b
	tgt	x1,b
	cmp	b,a
	tlt	b,a
	tfr	x0,b
	add	y0,b
	tfr	x1,b	b1,x0
	add	y1,b
	move	b1,x1
_c:	move	#>16383,x0
	cmp	x0,a	#>$20000,y1
	tgt	x0,a
	move	a1,x0
	mpy	x0,y1,a
	move	a1,y:<TMP1
	move	y:F_CU,a
	move	#>256*TEX+256,x0
	add	x0,a	y:F_CV,b
	move	a1,y:HCU
	move	#>512,x0
	add	x0,b
	move	b1,y:HCV
	move	y:<HY0,a			; B (y + 1), D (y + 1)
	move	#>1,x0
	add	x0,a	y:F_B,y0
	move	a1,x0
	mpy	x0,y0,a	y:F_D,y0
	asr	a
	move	a0,y:<BYU
	mpy	x0,y0,a
	asr	a
	move	a0,y:<BYV

	move	y:<TMP0,a			; do DELTA's columns do?
	move	y:XT,x0
	cmp	x0,a	y:<TMP1,b
	jlt	_new
	sub	x0,b	#>NT-3,x1
	cmp	x1,b	y:F_A,a
	jgt	_new
	move	y:TABA,x0
	cmp	x0,a	y:F_C,b
	jne	_new
	move	y:TABC,x0
	cmp	x0,b
	jeq	_x
_new:	clr	a	y:<TMP0,x1
	move	a1,y:<TMP1			; (the phase, for steps)
	move	x1,y:XT
	move	y:F_A,y1
	move	y1,y:TABA
	move	#RING,r1			; 4 x NT steps in u
	do	#4,_u
	jsr	steps
	jsr	flow
	nop
_u:	move	y:F_C,y1
	move	y1,y:TABC
	move	#DELTA,r2
	do	#4,_v				; and a phase of v after the other: 114 times
	jsr	flow
	move	#RING+4*NT,r1
	jsr	steps
	move	y1,y:<TMP2
	move	#RING+4*NT,r1
	move	#RING+4*NT,r4
	move	#>TEXW/2,y0
	move	y:(r1)+,x0
	do	#NT,_w
	mpy	x0,y0,a	y:(r1)+,x0
	move	a0,y:(r4)+
_w:	move	#RING,r4
	do	#4,_s
	move	#RING+4*NT,r1
	move	y:(r4)+,a
	move	y:(r1)+,x0
	jsr	<dsum
	move	(r4)-
	nop
_s:	move	y:<TMP2,y1
	nop
_v:	move	#>DELTA,a
	move	y:XT,x0
	sub	x0,a
	move	a1,y:DXT
_x:	rts

; NT steps of floor((y1 x + phase) / 256) from x = XT on, to y:(r1)+; the phase
; (TMP1) then goes on by a quarter
steps:	move	y:XT,x0
	mpy	x0,y1,a	y:<TMP1,x0
	asr	a	#>64,x1
	move	a0,a
	add	x0,a	x0,b
	add	x1,b	#>$C0,x1
	and	x1,b	a1,x0
	move	b1,y:<TMP1
	move	#>$8000,y0
	mpy	x0,y0,a				; a = the value << 16: a1 its whole part
	mpy	y1,y0,b
	move	b1,x1
	move	b0,x0
	move	a1,y0
	do	#NT,_s
	add	x,a
	move	a1,b
	sub	y0,b	a1,y0
	move	b1,y:(r1)+
_s:	rts

cellat:	want	2
	move	y:(r0)+,a				; r1, TMP1: the cell's place in MASK; fresh
	move	a1,y:<TMP0
	move	y:(r0)+,a
	move	a1,y:<TMP1			; the row
	bset	#0,y:<ANYF
	clr	b
	move	b1,y:<TMP2
	move	#>FRESH,x0
	asl	a	y:<TMP0,b
	add	x0,a
	move	#>24,x0
	move	a1,r1
	cmp	x0,b
	jlt	_l
	sub	x0,b	(r1)+
_l:	move	#>23,a
	move	b1,x0
	sub	x0,a
	move	#POW,r2
	move	a1,n2
	move	x:(r1),b
	move	y:(r2+n2),x0
	or	x0,b
	move	b1,x:(r1)
	move	y:<TMP0,x0			; column / 3
	move	#>2796203,x1
	mpy	x0,x1,a
	move	a1,x1
	move	x0,b
	sub	x1,b
	sub	x1,b
	sub	x1,b
	move	y:<TMP1,a
	rep	#7
	lsl	a
	add	x1,a
	move	#>MASK,x0
	add	x0,a
	move	a1,r1
	move	b1,y:<TMP1
	rts


; The status line's cells, two bits a pixel
c_text:	move	y:(r0)+,a
	move	a1,y:NTEXT
	bset	#0,y:<TXNEW
	clr	b	#>255,x0
	move	b1,y:<TXM
	move	b1,y:TXY1
	move	x0,y:TXY0
	tst	a
	jeq	_x
	move	#TEXTI,r1
	move	#TEXTD,r5
	move	a1,x0
	do	x0,_x
	want	10
	move	y:(r0)+,a
	move	a1,x0
	move	#>$8000,x1
	mpy	x0,x1,a	x0,b			; a1 x, a0 y << 16
	move	a0,x0
	or	x0,a
	move	a1,x:(r1)+
	tfr	b,a	#>$FF,x0
	and	x0,a	y:TXY0,x0		; its rows
	cmp	x0,a
	jge	_a
	move	a1,y:TXY0
_a:	move	#>8,x0
	add	x0,a	y:TXY1,x0
	cmp	x0,a
	jle	_b
	move	a1,y:TXY1
_b:	move	y:(r0)+,a
	move	a1,r2
	move	#>FLAG,x0
	or	x0,a	(r2)+
	move	a1,x:(r1)+
	bset	#2,x:(r2)+
	bset	#2,x:(r2)+
	bset	#2,x:(r2)+
	do	#8,_l
	move	y:(r0)+,a
	move	a1,x0
	move	#>15,x1
	move	#>T2,y0
	nib	x0,$800,r2			; plane 0, left half
	nib	x0,$80000,r3			; 1, left
	nib	x0,$8000,r4			; 0, right
	move	x0,a
	and	x1,a
	or	y0,a	y:(r3),b
	move	a1,r3
	asl	b	y:(r2),x0
	add	x0,b	y:(r4),x1
	move	y:(r3),a
	asl	a
	add	x1,a
	move	a1,x0
	move	#>$8000,y1
	mpy	x0,y1,a
	move	a1,x0
	or	x0,b
	move	b1,x:(r5)+
_l:	nop
_x:	move	#>TXG,r2			; the cells in groups, on the same rows
	move	#>TEXTI,r1
	move	#2,n1
	move	#>-1,x1
	clr	b	y:NTEXT,a		; b: a cell << 16
	tst	a	a1,x0
	jeq	_z
	do	x0,_z
	move	x:(r1)+n1,x0
	move	#>$80,y0
	mpy	x0,y0,a	#>$FF,y0
	and	y0,a
	move	a1,a
	cmp	x1,a	a1,x1
	jeq	_s
	move	x1,y:(r2)+			; a new one
	move	b1,y:(r2)+
_s:	move	(r2)-
	move	#>$10000,x0
	move	y:(r2),a
	move	y:<ONE,y0
	add	y0,a
	move	a1,y:(r2)+
	add	x0,b
_z:	clr	a
	move	a,y:(r2)+
	move	a,y:(r2)+
	rts

; ---------------------------------------------------------------------------
; A picture

c_frame:
	move	#>FWORDS+272,n0
	jsr	need
	move	#FR,r1
	do	#FWORDS,_f
	move	y:(r0)+,x0
	move	x0,y:(r1)+
_f:	jsr	lout
	move	#RING,r1
	do	#272,_o
	move	y:(r0)+,x0
	move	x0,y:(r1)+
_o:	move	r0,y:<HRP
	move	#$ffff,m0
	bset	#m_hrie,x:m_hcr
	move	y:F_BE0,x0
	move	x0,y:<BE0
	move	y:F_BE1,x0
	move	x0,y:<BE1
	move	y:F_Y0,x0
	move	x0,y:<HY0
	move	y:F_Y1,x0
	move	x0,y:<HY1
	; how many blocks has the window moved?  MB > 0: to the right
	move	y:F_B0,a
	move	y:OLDB,x0
	sub	x0,a	a1,y:OLDB
	move	#>31,x0
	and	x0,a
	move	a1,a
	move	#>16,x0
	cmp	x0,a
	jlt	_m0
	move	#>32,x0
	sub	x0,a
_m0:	move	a1,y:MB
	move	#ONES+2,r1
	clr	b
	tst	a	a1,n1
	jeq	_m2
	jlt	_m1
	move	#>ONES+2+BLOCKS,b		; the last MB blocks
	move	a1,x0
	sub	x0,b
	move	b1,r1
	nop
	move	y:(r1),b
	jmp	_m2
_m1:	neg	a	y:(r1),b		; or the first
	move	a1,n1
	nop
	move	y:(r1+n1),x0
	sub	x0,b
_m2:	move	b1,y:CU
	move	y:MB,a
	move	b1,x0
	or	x0,a
	move	a1,y:<MOVED
	; lines outside the window are not known any more
	move	y:F_RY,a
	move	#>KROW,x0
	or	x0,a
	move	a1,y:<KP
	move	#>$FF,m0
	move	a1,r0
	move	#224,n0
	clr	a
	move	(r0)+n0
	rep	#32
	move	a,x:(r0)+
	move	y:F_ALL,b
	tst	b
	jeq	_k0
	do	#256,_k0
	move	a,x:(r0)+
_k0:	move	#$ffff,m0
	; is there more than the usual to look at in a row?
	movem	p:cno,x0
	movem	x0,p:cmpe
	move	y:CU,a
	move	y:<ANYF,x0
	or	x0,a	#>1,x0
	jeq	_s0
	tfr	x0,a
_s0:	move	a1,y:<PICSP
	; are the status line's rows as they were?
	move	y:<CHG,b
	move	#>2,x0
	and	x0,b
	move	b1,x0
	or	x0,a	y:<TXNEW,x0
	or	x0,a	y:F_ALL,x0
	or	x0,a	y:OLDO,b
	move	y:F_OFF,x0
	cmp	x0,b	x0,y:OLDO
	jne	_t0
	move	y:OLDY,b
	move	y:F_RY,x0
	cmp	x0,b
	jne	_t0
	move	y:F_Y0,b
	move	y:TXY1,x0
	cmp	x0,b
	jlt	_t0
	tst	a
	jne	_t0
	bset	#0,y:<TXOK
	jmp	_t1
_t0:	bclr	#0,y:<TXOK
_t1:	move	y:F_RY,x0
	move	x0,y:OLDY
	clr	a
	move	a1,y:<TXNEW
	move	a1,y:<TXHERE
	move	y:NTEXT,a
	tst	a	#>1,x0
	tne	x0,a
	move	a1,y:<TXSP

	move	y:F_OFF,a			; from here on a place in LINE
	move	#>LROW,x0
	add	x0,a
	move	a1,y:F_OFF
	jsr	sprites
	jsr	headt
	jsr	textm
	jsset	#2,y:<TXOK,layfrm

; ---------------------------------------------------------------------------
; The rows

	; the page
	move	#RING,r6
	bset	#m_hrie,x:m_hcr
	clr	a	#>LROW,x0
	move	a1,y:<YY
	move	a1,y:<Y32
	move	a1,y:<WORDS
	move	a1,y:<NACT0
	move	a1,y:<NACT1
	move	a1,y:<TL0
	move	a1,y:<TL1
	move	a1,y:<FB
	move	x0,y:<LPOS
	move	#>DREC,x0
	move	x0,x:ACT0
	move	x0,x:ACT1
	move	y:LOWV,x0
	jclr	#0,y:<TXSP,_t
	move	y:LOWU,x0
_t:	move	x0,y:LOWB
	move	x0,y:<LOW
	move	r6,y:<RP
	move	a1,y:<FM
	move	a1,y:<PST
	jclr	#1,y:<CHG,_p
	bset	#0,y:<PST
	movem	p:cjp,x0
	movem	x0,p:cmpe
_p:
	move	y:<KP,r1
	jsr	hroomr

	; The SSI runs only while what is queued lasts longer than a row can take.
rows:
gate:	move	y:<RP,b
	move	r6,x0
	sub	x0,b	y:<RMSK,x1
	and	x1,b	y:<QMAX,x0
	move	b1,b
	cmp	x0,b	y:<LOW,x0
	jgt	full
	cmp	x0,b
	jlt	gateoff
gateon:	jsr	txon
	jmp	queued
gateoff:
	bclr	#TIE,x:m_crb
	; may the host go on?
queued:	move	r7,a
	move	y:<HRP,x0
	sub	x0,a	y:<INF,x0
	and	x1,a	#>BUCKET,r0
	move	a1,a
	cmp	x0,a	y:<YY,n0
	jgt	hold
	; the sprites that start here
held:	move	y:(r0+n0),a
	tst	a	a1,y:<BK
	jne	start
strtd:	; a row of the status line that had and has nothing else is as it was
	jset	#0,y:<TXSP,textrow
notxt:	move	y:<TL0,a
	tst	a	a1,y:<T
rowhb:	jeq	>rowh				; (with a second layer: jmp layb)
	move	#>ACT0,r3
	move	#MUL4+1,r4
	move	#3,m4
	move	y:<MUL4,y1
	move	#>15,x1
	move	#4,n0
	move	y:<Y32,n1
	jsr	<dlist
rowm:	move	y:<YY,a				; behind the locked background, too?
	move	y:<BE0,x0
	cmp	x0,a	y:<BE1,x0
	jlt	_b
	cmp	x0,a
	jlt	rowh
_b:	jsr	maskrow
rowh:	move	y:<YY,a
	move	y:<HY0,x0
	cmp	x0,a	y:<HY1,x0
	jlt	_f
	cmp	x0,a
	jslt	head
_f:	move	y:<TL1,a
	tst	a	y:<T,x0
rowhf:	jeq	>rowt				; (jmp layf)
rowf:	or	x0,a	#>ACT1,r3
	move	a1,y:<T
	move	#MUL4+1,r4
	move	#3,m4
	move	y:<MUL4,y1
	move	#>15,x1
	move	#4,n0
	move	y:<Y32,n1
	jsr	<dlist
rowt:	jsset	#0,y:<TXHERE,text

; ---------------------------------------------------------------------------
; The row is composed: compare, send, keep
comp:	jsset	#4,y:<TXOK,shade
	move	y:<KP,r3
	move	#HM,r4
	move	#11,m4
	jset	#0,y:<T,chgon			; (pens of a sprite here have changed)
	jset	#0,y:<PST,chgoff
chgr:	move	x:(r3),a
	tst	a	a,r1
	jeq	slow				; not known
	jset	#0,y:<PICSP,slow
usual:	move	x:(r1)+,a
	move	y:<T,x1
	tfr	a,b	a1,y:<OB
	and	x1,a	y:<HP,r5
	or	x1,b
	jeq	empty
	; r3 KROW's place, r5 the new record, x1 its blocks, b1 all to look at, a1 the usual ones
cmpg:	move	r5,x:(r3)
	move	x1,x:(r5)+
	bset	#0,b1
	move	a1,b0
	move	#>ELIST,r2
	move	#>CLIST,r0
	move	r0,y:<CP
	move	#>LROW-12,r3
	move	#12,n3
	rep	#8
	asl	b
	jmp	<cmpr

	; Not one that both have and that is known, or the end.  r3 = LROW + 12 i -> its bit
odd:	move	r3,x0
	move	y:<K12,x1
	mpy	x0,x1,a	y:<CEND,x0
	cmp	x0,a	a1,n0
	jge	compd
	move	#>POW+45,r0
	nop
	move	(r0)-n0
	nop
	move	y:(r0),x0
	move	y:<FM,a
	and	x0,a	#0,y1
	jne	_f
	move	y:<T,a
	and	x0,a
	jeq	_o
	jsr	_b				; only new
	move	#0,x1
	jmp	<cmpc
_o:	move	x:(r1)+,x1			; only old
	move	(r1)+
	jmp	<cmpc
_f:	move	y:<T,a				; not known: every pixel is sent or cleared
	and	x0,a	x0,y:<TMP0
	jeq	_g
	jsr	_b
_g:	move	y:<TMP0,x0
	move	y:<OB,a
	and	x0,a	#>$3FFC00,x1
	jeq	<cmpc
	move	(r1)+
	move	(r1)+
	jmp	<cmpc
_b:	move	r3,r0
	nop
	clr	a	x:(r0)+,x0	y:(r4)+,y0
	rep	#11
	mac	x0,y0,a	x:(r0)+,x0	y:(r4)+,y0
	mac	x0,y0,a
	move	a,x:(r5)+	a,y1
	move	a0,x:(r5)+
	rts

compd:	jsset	#0,y:<TXHERE,textdone
	move	y:<CP,r0
	clr	b	r2,n2
	move	b,y:(r2)			; the lists' ends
	move	b,y:(r0)
	move	r5,a
	move	y:<HLIM,x0
	cmp	x0,a	r5,y:<HP
	jsgt	hroom
	; The clean runs first: they may go over pixels that are lit
	move	y:<RP,r4
	move	y:<RMSK,m4
	move	#>CLIST,r0
	move	#>CS,y1
	move	y:(r0),a
	tst	a
	jeq	_c
	jsr	<edges
	move	r1,a				; how many
	move	#>RL,x0
	sub	x0,a	x0,r0
	lsr	a	#>24,x0
	cmp	x0,a	a1,x1
	jle	_a
	bclr	#TIE,x:m_crb			; with many, what is queued may not last
_a:	jsset	#1,y:<PST,room
	move	#>CDIS,r3
	move	#>$100,y0
	move	y:<LPOS,b
	jsr	<cln
	move	b1,y:<LPOS
_c:	move	#>ELIST,r0
	nop
	move	y:(r0),a
	tst	a
	jeq	lag
	jsr	<edges
	move	r1,a
	move	#>RL,x0
	sub	x0,a	x0,r0
	lsr	a	#>24,x0
	cmp	x0,a	a1,x1
	jle	_b
	bclr	#TIE,x:m_crb
_b:	jsset	#1,y:<PST,room
	bclr	#1,y:<PST
	move	#>$100,y0
	move	y:<ONE,y1
	move	#>LDIS,r5
	move	y:<LPOS,b
	jsr	<lit
	move	#>-512,x0			; (on the next row)
	add	x0,b
	move	b1,y:<LPOS
next:	move	r4,a
	move	y:<RP,x0
	sub	x0,a	y:<RMSK,x1
	and	x1,a	y:<WORDS,x0
	add	x0,a	r4,y:<RP
	move	a1,y:<WORDS
	jset	#23,y:<BK,ends
nextd:	move	y:<KP,r3
	move	y:<Y32,a
	move	y:<C32,x0
	add	x0,a	(r3)+
	move	a1,y:<Y32
	move	r3,y:<KP
	jclr	#10,y:<KP,_k			; (KROW + 256 -> KROW)
	move	#>KROW,x0
	move	x0,y:<KP
_k:	move	y:<YY,a
	move	y:<ONE,x0
	add	x0,a	#>224,x0
	cmp	x0,a	a1,y:<YY
	jlt	rows
	jmp	finish

; A row without lit pixels to send: the walker's place falls back.  A skip has 16 bits:
; 8192 pixels in advance, if there is another row.
lag:	move	y:<LPOS,a
	move	#>-512,x0
	add	x0,a	#>LROW-8192,x0
	cmp	x0,a	a1,y:<LPOS
	jgt	next
	move	#>8192,x0
	add	x0,a	#>223,x0
	move	a1,x1
	move	y:<YY,a
	cmp	x0,a	y:KLE,x0
	jge	next
	move	x1,y:<LPOS
	move	y:<RMSK,m4
	move	#>$400000,x1
	move	x0,y:(r4)+
	move	x1,y:(r4)+
	jmp	next

; So much is queued that a row's words might not fit: they are counted before they go in
full:	bset	#1,y:<PST
	jmp	gateon
; Wait until there is room for x1 runs and all pixels of the blocks in ELIST
room:	move	n2,a
	move	#>ELIST,x0
	sub	x0,a	x1,b
	asl	b	a1,x0
	asl	a	#>RINGM-4,y0
	add	x0,a
	asl	a
	add	b,a
	neg	a
	add	y0,a
	move	a1,y0
_w:	jsr	queue
	cmp	y0,a	y:<LOW,x0
	jlt	_n
	jsr	txon
	jmp	_w
_n:	cmp	x0,a
	jlt	<lrts				; what is queued may not last to the end of the row
txon:	jset	#0,y:<TXON,_k
	bset	#0,y:<TXON			; the first word ever starts it
	movep	y:(r6)+,x:m_tx
_k:	bset	#TIE,x:m_crb
	rts
; IN is as good as full: the host waits, but for two words a row
hold:	bclr	#m_hrie,x:m_hcr
	move	#>RINGM-3,x0
	cmp	x0,a
	jge	held
	do	#2,_e
	jclr	#m_hrdf,x:m_hsr,_n
	movep	x:m_hrx,y:(r7)+
_n:	nop
_e:	jmp	held

empty:	move	#>ZEROS,x0
	move	x0,x:(r3)
	move	y:<RP,r4
	jmp	lag

; Colours have changed: blocks with the same sum must be looked at closely in this row,
; or not any more (if none of the head or the status line has)
chgon:	bclr	#0,y:<T
	jset	#0,y:<PST,chgr
	bset	#0,y:<PST
	movem	p:cjp,x0
	movem	x0,p:cmpe
	jmp	chgr
chgoff:	jset	#1,y:<CHG,chgr
	bclr	#0,y:<PST
	movem	p:cno,x0
	movem	x0,p:cmpe
	jmp	chgr
cno:	move	a,x:(r3)+
cjp:	jmp	<chk

; Of a row with status line: may its record be used again?
textdone:
	move	y:<TL0,a
	move	y:<TL1,x0
	or	x0,a	#TXF,r1
	jne	_a
	move	r5,a
	move	y:<HP,x0
	sub	x0,a	y:<YY,n1
	nop
	move	a1,x:(r1+n1)
_a:	rts

; The heap: HP is where the next record goes, HLIM the last place where one fits
; before the oldest one that is still needed, or before the end.  HP is past it:
; look again, or go round, or write the next row to SCRAP.
hroom:	move	y:<HP,a
	move	y:HEAPV,x0
	cmp	x0,a	y:<KP,r1
	jge	_a
	clr	b	y:HPS,x1		; the row did go there: it is not known
	move	b,x:(r1)
	move	x1,y:<HP
_a:	move	#$FF,m1
	nop
	move	(r1)+
hroomr:	bclr	#TIE,x:m_crb			; (this may take long)
	jsr	flow
	move	#$FF,m1				; r1: KROW from the next row on, old records and then new ones
	move	y:<HP,a
	move	y:HEAPV,x0
	cmp	x0,a	y:HPS,x1
	jge	_o
	move	x1,y:<HP			; (the last row of all went to SCRAP)
_o:	clr	b
	do	#256,_c
	move	x:(r1)+,a
	cmp	x0,a
	jlt	_n
	tfr	a,b
	enddo
	jmp	_c
_n:	nop
_c:	move	#$ffff,m1
	move	y:<HP,a
	move	#>ROOM,x1
	tst	b
	jeq	_e
	cmp	a,b
	jlt	_e
	sub	x1,b				; the oldest is behind HP
	cmp	b,a
	jle	_s
_f:	move	a1,y:HPS			; no room
	move	#>SCRAP,a
	clr	b
	jmp	_s
_e:	move	b1,x0				; before it, or none
	move	#>HEAPE-ROOM,b
	cmp	b,a
	jle	_s
	move	y:HEAPV,a			; round
	move	x0,b
	tst	b
	jne	_g
	move	#>HEAPE,b
_g:	sub	x1,b
	cmp	b,a
	jle	_s
	move	y:<HP,a
	jmp	_f
_s:	move	a1,y:<HP
	move	b1,y:<HLIM
	rts

; A row with blocks that are not known (FM: every pixel of theirs is sent or
; cleared) or whose blocks have moved
slow:	bset	#0,y:<PICSP			; (FM is for this row only)
	jset	#0,y:<ANYF,fresh
frshd:	move	y:<FB,a				; is it like the others after all?
	move	y:<MOVED,x0
	or	x0,a	y:<KP,r3
	jne	_z
	clr	b
	move	x:(r3),a
	tst	a	a,r1
	jeq	_z
	move	b1,y:<FM
	jmp	usual
_z:	move	y:CU,a
	move	y:<FB,x0
	or	x0,a
	move	a1,y:<FM
	clr	b	#>$FFFFFE,y0
	move	x:(r3),a
	tst	a	a,r1
	jeq	_u
	move	#2,n1
	move	x:(r1)+,a			; the old record's blocks, moved to where they are now
	move	y:MB,b
	tst	b	b1,x1
	jeq	_o
	jlt	_n
	do	x1,_k				; to the right: the first ones are gone
	lsl	a
	jcc	_s
	move	(r1)+n1
_s:	nop
	nop
_k:	jmp	_o
_n:	neg	b
	move	b1,x1
	rep	x1
	lsr	a
_o:	and	y0,a
	jmp	_g
_u:	move	y0,y:<FM
	jsr	flow
	clr	a
_g:	move	a1,y:<OB
	move	y:<T,x1
	and	x1,a	a1,x0
	move	y:<FM,b
	not	b	b1,y0
	move	b1,y1
	and	y1,a
	tfr	x1,b	y:<HP,r5
	or	x0,b
	or	y0,b
	jeq	empty
	jmp	cmpg

	; the row's blocks with fresh cells: every eight lines, and at the top
fresh:	move	y:<YY,a
	move	y:F_RY,x0
	tst	a
	jeq	_a
	add	x0,a	#>7,x1
	and	x1,a
	jne	frshd
	move	y:<YY,a
_a:	add	x0,a	#>$F8,x1
	and	x1,a	#>FRESH,x1
	lsr	a				; row * 8 -> FRESH + row * 2
	lsr	a
	add	x1,a
	move	a1,r1
	clr	b
	move	b1,y:<FB
	move	x:(r1)+,x1
	move	x:(r1)-,x0
	move	x1,a
	or	x0,a
	jeq	frshd
	; three cells are two blocks: of the first and the second, of the second and the third
	clr	b	x1,a
	move	x1,y0
	lsl	a	x0,y1
	or	y0,a
	do	#8,_c
	lsl	a
	rol	b
	lsl	a
	rol	b
	lsl	a
_c:	move	y1,a
	lsl	a	b1,x1			; x1 blocks 0 to 15, y0 16 to 31
	or	y1,a	#0,b
	do	#8,_d
	lsl	a
	rol	b
	lsl	a
	rol	b
	lsl	a
_d:	move	b1,y0
	move	y:F_B0,a			; the one the window starts in on top, and then on
	move	#>16,x0				; and on: 16, the other 16, the first ones again
	cmp	x0,a
	jlt	_e
	sub	x0,a	x1,b
	move	y0,x1
	move	b1,y0
_e:	move	#>$8000,y1
	mpy	y0,y1,b	#>$80,y1
	move	a1,n3
	mpy	x1,y1,a	x1,x0
	move	a0,x1
	add	x,b	n3,a
	tst	a	#>$FFFFFE,x0
	jeq	_g
	rep	n3
	asl	b
_g:	and	x0,b
	move	b1,y:<FB
	jmp	frshd

; A row of the status line: one without anything else, then and now, keeps its record
textrow:
	move	y:<YY,a
	move	y:TXY0,x0
	cmp	x0,a	y:TXY1,x0
	jlt	notxt
	cmp	x0,a	a1,n1
	jlt	_a
	bclr	#0,y:<TXSP			; that was the last one
	bclr	#0,y:<TXHERE
	move	y:LOWV,x0
	move	x0,y:LOWB
	jsr	low
	jmp	notxt
_a:	bset	#0,y:<TXHERE
	move	#TXF,r1
	move	y:<TL0,a
	move	y:<TL1,x0
	or	x0,a
	jne	_n				; sprites
	jclr	#0,y:<TXOK,_n
	move	y:<KP,r3
	move	x:(r1+n1),b
	tst	b	b1,x1
	jeq	_n
	move	x:(r3),a
	tst	a	a,r1
	jeq	_n
	move	y:<HP,r5
	move	#>ELIST,r2
	move	r5,x:(r3)
	move	#>CLIST,r0
	move	r0,y:<CP
	do	x1,_c
	move	x:(r1)+,x0
	move	x0,x:(r5)+
_c:	jmp	compd
_n:	move	#TXF,r1
	clr	b
	move	b1,x:(r1+n1)
	jmp	notxt
; The sprites that start on this row, from the bucket's list (a), into the lists,
; which are in the records' order
start:	move	#>$FFFF,x1			; (above: some end here)
	and	x1,a	#S_LL,n1
	jeq	strtd
	move	#2,n3				; TL0 and TL1 are 2 behind NACT0 and NACT1
	move	#>12,x0
	move	x0,y:<MANY
_a:	move	a1,r1
	move	y:SEP,x0
	move	a1,a
	cmp	x0,a	#>ACT0,r0
	move	#NACT0,r3
	jlt	_l
	move	#>ACT1,r0
	move	#NACT1,r3
_l:	move	(r1)+n1
	move	a1,x1
	move	y:(r3+n3),a			; the list's blocks, and its
	move	y:(r3),n0
	move	y:(r1)+,y0			; next | last row << 16
	move	y:(r1),y1
	or	y1,a	y:<ONE,x0
	move	a1,y:(r3+n3)
	move	y:(r3),a
	tst	a	(r0)+n0
	add	x0,a	#>DREC,x0
	move	a1,y:(r3)
	move	(r0)+
	move	x0,x:(r0)-
	move	n0,a
	tst	a
	jeq	_i
	do	n0,_i				; move the ones in front of it up
	move	x:-(r0),a
	cmp	x1,a	(r0)+
	jgt	_m
	enddo
	jmp	_i
_m:	move	a1,x:(r0)-
	nop
_i:	move	x1,x:(r0)
	move	y:<MANY,a			; with a great many, what is queued may not last
	move	y:<ONE,x0
	sub	x0,a	#>$FFFF,x1
	move	a1,y:<MANY
	jgt	_j
	bclr	#TIE,x:m_crb
_j:	tfr	y0,a
	and	x1,a
	jne	_a
	jsr	low
	jmp	strtd

; The ones whose last row this is, out of the lists; TL0 and TL1 anew
ends:	move	y:<YY,a				; (y + 1 - 128) << 16: more than theirs, not than the others'
	move	#>-127,x0
	add	x0,a	#>$8000,x1
	move	a1,x0
	mpy	x0,x1,a	#>ACT0,r0
	move	a0,y0
	move	#S_LL,n2
	move	#NACT0,r3
	jsset	#22,y:<BK,out
	move	#>ACT1,r0
	move	#NACT1,r3
	jsset	#21,y:<BK,out
	jsr	low
	jmp	nextd

; After a change: the words that must be queued for the SSI to run while a row is made
low:	move	y:<NACT0,a
	move	y:<NACT1,x0
	add	x0,a	y:LOWB,x0
	asl	a
	asl	a
	add	x0,a
	move	a1,y:<LOW
	rts

; The locked background over the sprites so far: pixels to 0 where it is opaque
maskrow:
	move	y:<YY,a
	move	y:F_RY,x0
	add	x0,a	#>$FF,x0
	and	x0,a	#>MASK,x0
	rep	#4
	lsl	a
	or	x0,a	y:F_B0,b
	move	b1,x1
	lsr	b
	move	b1,x0
	move	#15,m1
	add	x0,a	#12,n0
	move	a1,r1
	move	#>LROW-12,r0
	clr	b	y:<T,y1
	move	y1,b1
	jclr	#0,x1,_v
	lsr	b	(r0)-n0			; the first block is a word's second
_v:	move	#>$FFF000,y0
	move	#>$800,y1
	do	#12,_e
	lsl	b	(r0)+n0
	jcs	_a
_b:	lsl	b	(r0)+n0
	jcs	_c
_d:	move	(r1)+
_e:	move	#$ffff,m1
	rts
_a:	move	y:(r1),a
	and	y0,a
	jeq	_b
	jsr	_m
	tst	b
	jne	_b
	enddo
	jmp	_e
_c:	move	y:(r1),x0
	mpy	x0,y1,a				; the lower 12 bits up
	move	a0,a
	tst	a
	jeq	_d
	jsr	_m
	tst	b
	jne	_d
	enddo
	jmp	_e
_m:	eor	y0,a	r0,r2
	jeq	<mskf				; all of it
	eor	y0,a	b1,x1
	move	#0,x0
	jsr	<mskm
	move	x1,b1
	rts

; The status line: textm its blocks, text the cells on row a
textm:	clr	a
	move	a1,y:<TXM
	move	y:NTEXT,a
	tst	a	a1,x0
	jeq	_x
	move	#TEXTI,r1
	move	#2,n1
	do	x0,_x
	move	x:(r1)+n1,a			; y << 16 | x
	move	#>$FFFF,x0
	and	x0,a	y:F_OFF,x0
	move	a1,a
	add	x0,a
	move	a1,x0
	move	#>8,x1
	jsr	blocks
	move	y:<TXM,x0
	or	x0,a
	move	a1,y:<TXM
	nop
_x:	rts

; a = the blocks of x1 pixels from x0 in LINE on (LROW - 24 or more).  Leaves n3 = 3.
blocks:	move	x1,a
	add	x0,a	#>35-LROW,x1
	add	x1,a	#>699051,y1		; a twelfth
	move	x0,b
	move	#>24-LROW,x1
	add	x1,b	a1,x0
	mpy	x0,y1,a	b1,x1
	mpy	x1,y1,b	a1,n3
	move	#ONES,r3
	nop
	move	y:(r3+n3),x0
	move	b1,n3
	nop
	move	y:(r3+n3),a
	sub	x0,a	#3,n3
	rts

text:	move	y:<TXM,x0
	move	y:<T,b
	or	x0,b	#>TXG,r5
	move	b1,y:<T
	move	#MUL8+1,r4
	move	#7,m4
	move	y:MUL8,y1
	move	#8,n1
	move	y:F_OFF,n0
_g:	move	y:(r5)+,x0			; the group's first row
	move	y:(r5)+,b
	tst	b	y:<YY,a
	jeq	_x
	sub	x0,a	#>7,x1
	jlt	_g
	cmp	x1,a	b1,x0
	jgt	_g
	move	#>$80,y0
	mpy	x0,y0,b	#>TEXTI,x1		; its first cell
	move	b1,b
	asl	b	b1,y0
	add	x1,b	#>TEXTD,x1
	move	b1,r3
	tfr	y0,b
	asl	b
	asl	b
	asl	b
	add	a,b
	add	x1,b	#>3,x1
	move	b1,r1
	jsr	<cells
	jsr	flow
	jmp	_g
_x:	rts

; END, the number of words, and what pushes them through the DMA's queue
finish:	jsr	txon
	move	y:<RP,r4
	move	y:<RMSK,m4
_r:	jsr	queue				; (is there room?)
	move	#>RINGM-PAD-TAIL-4,x0
	cmp	x0,a	y:KEND,x0
	jgt	_r
	move	x0,y:(r4)+
	move	y:<WORDS,a
	move	#>2,x0
	add	x0,a	#>$80,x1
	move	a1,x0
	mpy	x0,x1,a	x0,y:<WORDS
	move	a0,y:(r4)+
	clr	a
	do	#PAD+TAIL,_p
	move	a,y:(r4)+
_p:	move	#$ffff,m4
	move	r4,y:<RP
	bset	#1,y:<TXON			; (need and drain do the rest)
	bclr	#4,y:<TXOK
	; marks that were for this picture
	jclr	#0,y:<ANYF,_a
	clr	a
	move	a1,y:<ANYF
	move	#FRESH,r0
	do	#64,_a				; (rep would keep the SSI waiting)
	move	a,x:(r0)+
_a:	jclr	#0,y:<CHG,_b
	clr	a	#>$FFFFFD,x0
	move	a1,y:<CHG
	move	#PCH,r0
	rep	#8
	move	a,y:(r0)+
	move	#0,r0
	do	#256,_b
	move	x:(r0),a
	and	x0,a
	move	a1,x:(r0)+
_b:	move	y:<HRP,r0			; back to reading commands
	move	y:<RMSK,m0
	rts


; ---------------------------------------------------------------------------
; OAM (at RING) to records, in drawing order: priority 0 first, in each the last
; entry first; every record into the bucket of its first row
A_S	equ	CNT
A_X	equ	HV
A_Y	equ	HK				; its first row, less than 0 above the picture
A_N	equ	TMP2
OLIST	equ	RING+272			; by priority: the entries, - 2, and 0

sprites:
	clr	a
	move	#BUCKET,r0
	rep	#224
	move	a,y:(r0)+
	; The high bits to bits 16 (x's) and 17 (size) of the first word, the entries to
	; lists by priority
	move	#OLIST,r0
	move	#OLIST+129,r2
	move	#OLIST+258,r3
	move	#OLIST+387,r5
	move	#RING+254,r1
	move	#3,n1
	move	#RING+271,r4
	move	r4,y:<TMP0
	move	#>$30000,y0
	do	#16,_h
	move	y:<TMP0,r4
	nop
	move	y:(r4)-,x1
	move	r4,y:<TMP0
	move	#HB,r4
	nop
	move	y:(r4)+,y1
	do	#8,_i
	mpy	x1,y1,a	y:(r4)+,y1
	move	a0,a
	and	y0,a	y:(r1),x0
	or	x0,a
	move	a1,y:(r1)+
	move	y:(r1)-n1,x0
	jset	#5,x0,_pb
	jset	#4,x0,_pa
	move	r1,y:(r0)+
	jmp	_e
_pa:	move	r1,y:(r2)+
	jmp	_e
_pb:	jset	#4,x0,_pc
	move	r1,y:(r3)+
	jmp	_e
_pc:	move	r1,y:(r5)+
_e:	nop
_i:	nop
_h:	clr	a	#2,n1
	move	a,y:(r0)
	move	a,y:(r2)
	move	a,y:(r3)
	move	a,y:(r5)
	jsr	flow
	move	#>$C00000,x1
	move	x1,y:ENDF
	move	#SPR,r5
	move	#OLIST,r0
	jsr	addspr
	move	#>$A00000,x1
	move	x1,y:ENDF
	move	r5,y:SEP
	move	#OLIST+129,r0
	jsr	addspr
	move	#OLIST+258,r0
	jsr	addspr
	move	r5,y:SEP3
	move	#OLIST+387,r0

; The entries of the list r0 to records from r5 on
addspr:	jsset	#2,r0,flow			; (for every other four)
	move	#CL,r4
	move	y:(r0)+,r1
	nop
	move	r1,a
	tst	a	(r1)+n1
	jeq	_x
	move	y:(r4)+,y0
	move	y:(r1)+,x0			; x and y
	mpy	x0,y0,a	y:(r4)+,y0
	move	a0,x1				; x, with its sign on top
	mpy	x1,y0,a	y:(r4)+,x1
	move	a1,a
	jset	#17,x0,_s
	move	#>8,x1				; x1 = its size
_s:	tfr	x0,b	a1,y:<A_X
	add	x1,a	y:(r4)+,x0
	jle	addspr				; left of the picture
	and	x0,b	y:(r4)+,x0
	cmp	x0,b	y:(r4)+,x0
	jlt	_y
	sub	x0,b				; above it, in part?
	tfr	b,a
	add	x1,a
	jle	addspr
	; its words: character name -> the sheet's line and column
_y:	move	b1,y:<A_Y
	move	y:(r1),y1			; name and attributes
	move	y:(r4)+,x0
	mpy	x0,y1,a	y:(r4)+,x0		; (name & 15) * 2
	mpy	x0,y1,b	y:(r4)+,x0		; (name >> 4) * 256
	and	x0,a	y:(r4)+,x0
	and	x0,b	y:(r4)+,x0
	add	x0,b	a1,x0
	add	x0,b	y:(r4)+,x0
	jclr	#0,y1,_n
	add	x0,b				; the second 256
_n:	move	y:<A_Y,x0
	move	#>-16,y0
	jset	#7,y1,_vf
_v:	mpy	x0,y0,a	r5,r1			; row 0's
	move	a0,x0
	add	x0,b	y:<A_X,a
	move	y:F_OFF,x0
	add	x0,a	b1,y:(r1)+		; S_TP
	move	a1,x0				; (for blocks)
	jset	#6,y1,_hf
_h:	move	a1,y:(r1)+			; S_DP
	move	#>$20000,y0
	mpy	y0,y1,a	#>3,y0
	and	y0,a	#>RTAB,y0
	add	y0,a	y1,y:<A_N
	add	x1,a	#>$0E,y0
	move	a1,r2
	tfr	y1,a
	and	y0,a	y:(r2),y0
	asl	a	y0,y:(r1)+		; S_RT
	asl	a
	asl	a	#>FLAG+$80,y0
	or	y0,a	x1,y:<A_S
	move	a1,y:(r1)+			; S_BI
	jsr	blocks
	move	y:<A_N,x0			; have some of its pens changed?
	move	#>$400000,y0
	mpy	x0,y0,b	#>7,x1
	and	x1,b	#>PCH,x1
	add	x1,b
	move	b1,r3
	nop
	move	y:(r3),x1
	or	x1,a
	move	(r1)+
	move	a1,y:(r1)-			; S_TM
	; its last row, if that is in the picture: one ends there
	move	y:<A_Y,a
	move	y:<A_S,x1
	add	x1,a	#>1,x1
	sub	x1,a	#>BUCKET,r3
	move	#>224,x1
	cmp	x1,a	a1,n3
	move	a1,x0
	jge	_o
	move	y:(r3+n3),b
	move	y:ENDF,x1
	or	x1,b
	move	b1,y:(r3+n3)
	; its first: into the bucket's list
_o:	move	y:<A_Y,b
	tst	b	#>$8000,y0
	jge	_f
	clr	b
_f:	mpy	x0,y0,a	b1,n3
	move	a0,x0
	move	#>$FFFF,y0
	move	y:(r3+n3),a
	and	y0,a	a,b
	or	x0,a	#>$800000,y0
	eor	y0,a	#>$E00000,y0
	and	y0,b	r5,x0
	or	x0,b	a1,y:(r1)+		; S_LL
	move	b1,y:(r3+n3)
	move	(r1)+
	move	r1,r5
	jmp	addspr
_vf:	tfr	x1,a	#>1,y0			; upside down: from the last line up
	sub	y0,a
	rep	#5
	lsl	a
	move	a1,y0
	add	y0,b	#>16,y0
	jmp	_v
_hf:	add	x1,a	#>1,y0			; to the left: from the last pixel
	sub	y0,a
	jmp	_h
_x:	rts

; ---------------------------------------------------------------------------
; A row of the head.  A texel is at line (v + 512) / 256, column (u + 256) / 256 of TEX.
; First what the row adds to u and v, in quarters
head:	move	#F_B,r3
	move	#2,n3
	move	#>$FFFFC0,x1
	move	y:<BYU,a
	move	y:(r3)+n3,x0
	add	x0,a	a,b
	and	x1,b	a1,y:<BYU
	move	y:HCU,x0
	add	x0,b	y:<BYV,a
	move	b1,y:<TMP0
	move	y:(r3),x0
	add	x0,a	a,b
	and	x1,b	a1,y:<BYV
	move	y:HCV,x0
	add	x0,b	#F_UL,r3
	move	b1,y:<TMP1
	; the pixels that the texture is in: from where the later of u and v enters to where
	; the first of them leaves (17.6)
	move	#F_UL,r2
	move	#3,n2
	move	y:(r3)+,a
	move	y:(r3)+,x0
	add	x0,a	a,x1	y:(r3)+,y0
	tfr	x1,a	a1,y:(r2)+n2
	add	y0,a	y:(r3)+,b
	move	y:(r3)+,x0
	add	x0,b	b,x0	y:(r3)+,y0
	tfr	x0,b	b1,y:(r2)
	add	y0,b	#>63,y1
	cmp	a,b
	tgt	a,b
	tfr	x1,a	#>16383,x1
	cmp	x0,a
	tlt	x0,a
	add	y1,a	#>$20000,y1
	jge	_a
	clr	a
_a:	tst	b	a1,x0
	jlt	_x
	cmp	x1,b
	tgt	x1,b
	mpy	x0,y1,a	b1,x1
	mpy	x1,y1,b	a1,x0			; x0 the first
	sub	x0,b	#>1,x1
	jlt	_x
	add	x1,b	#>$C0,x1
	move	b1,y:<CNT
	; DELTA's table: 4 v's quarter + u's
	move	y:<TMP1,b
	and	x1,b	y:<TMP0,a
	and	x1,a
	asl	b
	asl	b
	add	b,a
	asl	a
	asl	a	#>NT*$8000,x1
	move	a1,y0
	mpy	y0,x1,a	y:DXT,x1
	add	x0,a
	add	x1,a	y:F_A,x1
	; the first texel
	mpy	x0,x1,a	a1,r1
	asr	a	y:<TMP0,x1
	move	a0,a
	add	x1,a	#>$8000,y1
	move	a1,y0
	mpy	y0,y1,b	y:F_C,x1
	mpy	x0,x1,a	b1,y0
	asr	a	y:<TMP1,x1
	move	a0,a
	add	x1,a
	move	a1,y:<HV
	move	a1,x1
	mpy	x1,y1,a	#>34,x1
	move	a1,a
	clr	b	#>33,y1
	cmp	x1,a
	jlt	_k
	sub	y1,a	#>1,b
	cmp	x1,a
	jlt	_k
	sub	y1,a	#>2,b
_k:	move	b1,y:<HK
	move	a1,y1
	move	#>TEXW/2,x1
	mpy	x1,y1,a	y:F_OFF,b
	move	a0,a
	add	y0,a
	add	x0,b	a1,r5
	move	b1,x0
	move	b1,r0
	move	y:<CNT,x1
	jsr	blocks
	move	y:<T,x1
	tfr	x1,b	a1,x0
	or	x0,b	#hdb,r4
	and	x1,a	b1,y:<T
	move	#ZERO,r2
	jeq	_g
	move	#hdt,r4				; (over other sprites)
	; on to the next third, or the end
_g:	move	y:F_C,a
	move	y:<HK,n3
	move	#BND,r3
	tst	a	y:<CNT,b
	jeq	_all
	jlt	_up
	move	n3,a
	move	#>2,x0
	cmp	x0,a	y:<HV,x0
	jge	_all
	move	y:(r3+n3),a
	sub	x0,a
	jmp	_n
_up:	move	n3,a
	tst	a	(r3)-
	jeq	_all
	move	y:(r3+n3),x0
	move	y:<HV,a
	sub	x0,a
_n:	move	a1,x0
	move	y:F_VR,x1
	mpy	x0,x1,a	#>1,x1
	add	x1,a
	move	a1,a
	cmp	b,a
	tlt	a,b
_all:	move	b1,y:<TMP2
	move	#TSH,r3
	move	x:(r1)+,n5
	move	#>$FF,x1
	move	x:(r5)+n5,x0
	move	x:(r1)+,n5
	move	y:(r3+n3),y1
	move	b1,n3
	move	#>FLAG,y0
	jsr	(r4)
	move	y:<CNT,a
	move	y:<TMP2,x0
	sub	x0,a	#2,n1
	move	a1,y:<CNT
	jeq	_x
	move	(r1)-n1
	move	y:F_C,x1
	mpy	x0,x1,a	y:<HV,x0
	asr	a	r5,b
	move	a0,a
	add	x0,a	x:(r1),x0
	move	a1,y:<HV
	sub	x0,b	#>THIRD,x0
	move	y:F_C,a
	tst	a	y:<HK,a
	move	#>1,x1
	jlt	_t
	add	x1,a
	sub	x0,b
	jmp	_u
_t:	sub	x1,a
	add	x0,b
_u:	move	a1,y:<HK
	move	b1,r5
	jmp	_g
_x:	rts
	if	@cvi(*)>CDIS+$4000
	fail	'CODE2 is full'
	endif

; ---------------------------------------------------------------------------
; The second layer and the stars.  This lies where DELTA and the head's texture have
; their place when there is a head: the 68030 sends it again (as NCELLS from S2D_LCODE on)
; before it goes back to the layer.  Between the two, the layer's first command (enter) and
; the first TEXEL (leave) set things right.
;
; The row's cells that are not blank are entries in two lists, the ones behind the locked
; background from LENT up, the ones before it from LENTE down.  An entry: its tile's words on
; row 0, if they were 2 more a row (or less, upside down: bit 23); its palette's ink; its
; first pixel in LINE; the step to the next; its column.
; A column: 0 its cell in LCELLS; 1 the next column that changes on the same rows; 2 its
; entry, or 0; 3 its blocks.
; A tile's word: four pens of 6 bits; above 0 all of them are lit, below 0 (bit 23) some.

LCMN	equ	21
	org	p:$0022,p:LCODE+$4000		; (to where the head has hdt, hdb and dsum)
; Four pens (y0), some of them blank: like px4
lmi:	mpy	y0,y1,a				; (y0 is below 0: b1 counts, b would be limited)
	and	x1,a	x:(r0),b
	tne	x0,b
	add	a,b	a0,y0
	dup	3
	mpy	y0,y1,a	b1,x:(r0)+n0
	and	x1,a	x:(r0),b
	tne	x0,b
	add	a,b	a0,y0
	endm
	tfr	b,a
	jmp	<lend
	dup	$22+LCMN-*
	nop
	endm

	org	p:LCODE+$4000+LCMN

lpon:	jmp	>layb
	jmp	>layf
; What the head has and what the layer has change places
swaps:	move	#>LCODE+$4000,r1
	move	#$22,r2
	move	#>LCMN,x0
	jsr	_s
	move	#>rowhb,r2
	jsr	_t
	move	#>rowhf,r2
_t:	move	#>2,x0
_s:	do	x0,_e
	movem	p:(r1),x1
	movem	p:(r2),a
	movem	x1,p:(r2)+
	movem	a1,p:(r1)+
_e:	rts

; The rows are to come by here; nothing is known
enter:	jsr	lout
	bset	#2,y:<TXOK
	bset	#1,y:<TXOK
	jsr	swaps
	move	#>LHEAP,x0
	move	x0,y:HEAPV
	move	x0,y:<HP
	move	x0,y:HPS
	move	#>LOWL,x0
	move	x0,y:LOWV
	move	x0,y:LOWU
	move	#>KROW,r1
	move	#>8,x0
	jsr	lclr
	move	#>LCELLS,r1
	clr	a				; (not a word more than the cells: the head's code is
	rep	#41*S2NC-41*S2NC/32*32		; behind them now)
	move	a,x:(r1)+
	move	#>41*S2NC/32,x0
	jsr	lclr
	move	#$80,r1				; no palette's inks are all marked (lpal)
	move	#16,n1
	do	#8,_m
	bclr	#2,x:(r1)+n1
_m:	move	#>$FF0000,x0
	move	x0,x:LSTAR
	move	#>LNONE,x0
	move	x0,x:LNB
	rts
; x0 times 32 words of X to 0, while the host goes on
lclr:	do	x0,_e
	jsr	flow
	clr	a
	rep	#32
	move	a,x:(r1)+
_e:	rts

; Before the first character of a head
leave:	jsr	lout
	jsset	#2,y:<TXOK,swaps		; (not after the boot)
	move	#>TEX,r1
	move	#>(SCRAP-TEX+31)/32,x0		; (and the start of SCRAP)
	jsr	lclr
	move	#>HEAP,x0
	move	x0,y:HEAPV
	move	#>LOWS,x0
	move	x0,y:LOWV
	move	#>LOWT,x0
	move	x0,y:LOWU
	move	#>$7FFFFF,x0			; (no matrix has this)
	move	x0,y:TABA
	bclr	#1,y:<TXOK
	bclr	#2,y:<TXOK
	bset	#0,y:<TXNEW
	rts

; How far each row's stars have gone: in CDIS's low bytes, which the SSI does not send
l_starx:
	jsclr	#2,y:<TXOK,enter
	want	2
	move	y:(r0)+,a
	move	#>CDIS,x0
	add	x0,a
	move	a1,r1
	move	y:(r0)+,a
	tst	a	a1,x0
	jeq	_l
	do	x0,_l
	want	1
	move	y:(r0)+,x0
	move	#>$8000,x1
	mpy	x0,x1,b	#>$FFFF00,x0
	move	x:(r1),a
	and	x0,a	b1,x1
	or	x1,a
	move	a1,x:(r1)+
_l:	rts
l_cols:	jsclr	#2,y:<TXOK,enter
	move	#>LCOL,r1
	move	#>33,x0
	jmp	lget1
l_layer:
	jsclr	#2,y:<TXOK,enter
	move	y:(r0)+,x0
	move	#>3,x1
	mpy	x0,x1,a	#>LBAND,r1
	move	r1,x:LNB
	move	a0,x0
	jsr	lget1
	move	#>255,x0
	move	x0,x:(r1)
	rts
l_stars:
	jsclr	#2,y:<TXOK,enter
	move	y:(r0)+,x0
	move	#>LSTAR,r1
	jsr	lget1
	move	#>$FF0000,x0
	move	x0,x:(r1)
	rts

; A tile: as a sprite's, then a bit down, and marked
l_tile:	jsclr	#2,y:<TXOK,enter
	move	y:(r0)+,a
	rep	#4
	lsl	a
	move	#>LTILE,x0
	add	x0,a
	move	a1,y:<TMP0
	want	16
	move	#>RL,r1
	move	#0,n1
	jsr	tile16
	move	#>RL,r2
	move	y:<TMP0,r1
	do	#16,_c
	move	y:(r2)+,a
	tst	a
	jeq	_z
	lsr	a
	move	a1,b
	move	a1,x0
	lsr	b
	or	x0,b
	move	b1,x0
	lsr	b
	lsr	b
	or	x0,b	#>$041041,x0
	and	x0,b
	eor	x0,b	#>$800000,x0
	jeq	_z
	or	x0,a
_z:	move	a1,x:(r1)+
_c:	rts

; Before a picture
layfrm:	bclr	#0,y:<TXOK			; (that is for rows that have only the status line)
	move	x:LNB,x0
	move	x0,y:LBP
	move	#>LNONE,x0			; the bands are for this picture only
	move	x0,x:LNB
	move	#>LSTAR,x0
	move	x0,y:LSP
	move	#>255,x0
	move	x0,y:LBE
; No cells
lnone:	clr	a	#>LENT,x0
	move	a1,y:<NB
	move	a1,y:<NF
	move	a1,y:UB
	move	a1,y:UF
	move	a1,y:UBO
	move	a1,y:UFO
	move	x0,y:EB
	move	#>LENTE,x0
	move	x0,y:EF
	rts

; What a row has behind the locked background: stars, sprites, the layer's cells
layb:	jsr	flow
	move	y:LSP,r1
	move	y:<YY,x0
	move	#>$8000,y0
	mpy	x0,y0,a	y:<YY,n3
	move	a0,y:<TMP0
_s:	move	x:(r1),a
	move	#>$FF0000,x0
	and	x0,a	y:<TMP0,x0
	eor	x0,a	#>$8000,y0
	jne	_d
	move	x:(r1)+,x0
	move	#>CDIS,r3
	mpy	x0,y0,a	#>$FF,x1
	move	x:(r3+n3),y0
	sub	y0,a	y:F_OFF,y0
	and	x1,a	x0,b
	move	a1,a
	add	y0,a	#>FLAG,x0
	and	x1,b	a1,r2
	move	b1,r3
	or	x0,b	a1,x0
	bset	#2,x:(r3)			; (a colour to look for when it changes)
	move	y:<ONE,x1
	move	b1,x:(r2)
	jsr	blocks
	move	y:<T,x0
	or	x0,a	y:<YY,n3
	move	a1,y:<T
	jmp	_s
_d:	move	r1,y:LSP
	move	y:<TL0,a
	tst	a	#>ACT0,r3
	jeq	_n
	jsr	sdl
_n:	move	y:LBE,x0
	move	y:<YY,a
	cmp	x0,a	#>255,x0
	jne	_a
	move	x0,y:LBE			; the band is over
	jsr	lnone
	move	y:<YY,a
_a:	move	y:LBP,r2
	move	#>7,x1
	move	x:(r2),x0
	cmp	x0,a	#>LHD,r1
	jeq	bandin
	and	x1,a
	move	a1,n1
	jne	_b
	jclr	#3,y:<TXOK,_b
	move	y:UB,x0				; the blocks of the columns that have changed in
	move	x0,y:UBO			; these eight rows, and of all in the eight before
	move	y:UF,x0
	move	x0,y:UFO
	move	a1,y:UB
	move	a1,y:UF
_b:	move	x:(r1+n1),a			; the columns with a new cell on this row
	tst	a	a1,r5
	jeq	ldr
	move	y:LBE,b
	move	#>255,x0
	cmp	x0,b
	jeq	ldr				; (no band)
	jsclr	#3,y:<TXOK,lnone		; (all of them)
	move	y:<YY,a
	neg	a
	asl	a
	move	a1,y:<LQ
_l:	move	x:(r5),a
	move	#>S2NC,x1
	add	x1,a	y:LLIM,x0
	cmp	x0,a	#>32*S2NC,x0
	jlt	_k
	sub	x0,a
_k:	move	a1,x:(r5)
	move	a1,r2
	jsr	lupd
	move	#1,n5
	nop
	move	x:(r5+n5),a
	tst	a	a1,r5
	jne	_l
	jsr	flow				; (that has taken long)
ldr:	move	y:<NB,a
	tst	a	#>LENT,r5
	jeq	_x
	move	y:UB,x0
	move	y:UBO,b
	jsr	drw
_x:	move	y:<T,a
	tst	a
	jeq	rowh
	jmp	rowm

; The sprites in the list at r3
sdl:	move	#MUL4+1,r4
	move	#3,m4
	move	y:<MUL4,y1
	move	#>15,x1
	move	#4,n0
	move	y:<Y32,n1
	jmp	<dlist

; What it has before it: a the sprites' blocks, x0 = T.  The layer is between priorities
; 2 and 3
layf:	move	y:<NF,b
	tst	b
	jne	_w
	tst	a
	jeq	rowt
	jmp	rowf
_w:	or	x0,a	#>ACT1,r3
	move	a1,y:<T
	move	y:SEP3,x0
	move	#>SPR,x1
_s:	move	x:(r3)+,a
	cmp	x1,a
	jlt	_q
	cmp	x0,a
	jlt	_s
_q:	move	(r3)-				; the list ends here, for now
	move	a1,y:<HK
	move	#>DREC,x0
	move	r3,y:LST
	move	x0,x:(r3)
	move	#>ACT1,r3
	jsr	sdl
	move	y:<NF,a
	move	y:EF,r5
	move	y:UF,x0
	move	y:UFO,b
	jsr	drw
	move	y:LST,r3
	move	y:<HK,x0
	move	x0,x:(r3)
	jsr	sdl
	jmp	rowt

; A band's first row: all columns.  r2 the band
bandin:	jsr	lnone
	move	(r2)+
	move	x:(r2)+,x0
	move	x0,y:LBE
	move	x:(r2)+,a
	move	y:F_OFF,x0
	add	x0,a	#>2*LSLOT,x0
	sub	x0,a	x:(r2)+,x0
	move	a1,y:LDD			; twice a column's address and this is its first pixel
	move	x0,y:<HK			; the column
	move	x:(r2)+,x0
	move	#>S2NC/2,x1
	mpy	x0,x1,a	#>LCELLS,x0
	move	a0,a
	add	x0,a	#>32*S2NC,x0
	move	a1,y:LST			; its first row
	add	x0,a	x:(r2)+,b
	move	a1,y:LLIM
	move	b1,y:LLN
	move	r2,y:LBP
	bclr	#3,y:<TXOK
	jclr	#23,b1,_i
	bset	#3,y:<TXOK			; every column has its own line
_i:	clr	a	#>LHD,r1
	rep	#8
	move	a,x:(r1)+
	move	#$ffff,m4
	move	#>LCOL,r4
	move	#>LSLOT,r5
	do	#33,_e
	clr	b	#2,n5
	move	y:LLN,a
	jclr	#23,a1,_s
	move	x:(r4)+,a
_s:	move	b,x:(r5+n5)
	jset	#23,a1,_n
	move	a1,b
	move	#>7,x0
	and	x0,b	y:<YY,y0
	move	b1,b
	sub	y0,b
	asl	b	b,x1
	clr	b	b1,y:<LQ
	sub	x1,b	#1,n5
	and	x0,b	#>LHD,r1
	move	b1,n1				; the rows it changes on
	rep	#3
	lsr	a
	move	a1,x0
	move	#>S2NC/2,x1
	mpy	x0,x1,a	y:<HK,x0
	move	a0,a
	add	x0,a	y:LST,x0
	add	x0,a	r5,b
	move	a1,x:(r5)
	move	a1,r2
	move	x:(r1+n1),x0
	move	x0,x:(r5+n5)
	move	r5,x:(r1+n1)
	asl	b	y:LDD,x0
	add	x0,b	#>8,x1
	move	b1,x0
	jsr	blocks				; (n3 = 3)
	move	r5,r3
	move	r4,y:<TMP0
	move	a1,x:(r3+n3)
	jsr	lnew
	move	y:<TMP0,r4
_n:	move	y:<HK,a
	move	y:<ONE,x0
	add	x0,a	#>S2NC,x0
	cmp	x0,a	#4,n5
	jlt	_k
	clr	a
_k:	move	a1,y:<HK
	move	(r5)+n5
_e:	jsr	flow
	jmp	ldr

; Column r5's cell is at r2 now.  LQ = 2 (its line - y)
lupd:	move	#2,n5
	jclr	#3,y:<TXOK,lnew			; (all of them change: the lists are empty)
	move	x:(r5+n5),a
	tst	a	a1,r1
	jeq	lnew
	move	y:EF,x0				; the last one of its list comes to its place
	cmp	x0,a	#>5,x1
	jge	_f
	move	y:EB,a
	sub	x1,a	y:<NB,b
	move	a1,y:EB
	move	a1,r4
	move	y:<ONE,x0
	sub	x0,b
	move	b1,y:<NB
	jmp	_m
_f:	tfr	x0,a	x0,r4
	add	x1,a	y:<NF,b
	move	a1,y:EF
	move	y:<ONE,x0
	sub	x0,b
	move	b1,y:<NF
_m:	move	#$ffff,m4
	move	r1,x1
	move	#2,n3
	do	#4,_c
	move	x:(r4)+,x0
	move	x0,x:(r1)+
_c:	move	x:(r4),r3
	nop
	move	r3,x:(r1)
	move	x1,x:(r3+n3)
; ... and it has no entry
lnew:	move	#2,n5
	move	x:(r2),a
	move	#3,n3
	move	r5,r3
	tst	a	a1,x1
	jne	_g
	move	a1,x:(r5+n5)
	rts
_g:	move	x:(r3+n3),y1
	move	#>5,y0
	jset	#10,x1,_f
	move	y:UB,a
	or	y1,a	y:EB,b
	move	a1,y:UB
	move	b1,r1
	add	y0,b	y:<NB,a
	move	b1,y:EB
	move	y:<ONE,x0
	add	x0,a
	move	a1,y:<NB
	jmp	_p
_f:	move	y:UF,a
	or	y1,a	y:EF,b
	move	a1,y:UF
	sub	y0,b	y:<NF,a
	move	b1,y:EF
	move	b1,r1
	move	y:<ONE,x0
	add	x0,a
	move	a1,y:<NF
_p:	move	r1,x:(r5+n5)
	tfr	x1,a	#>$FF,x0
	and	x0,a	#>LTILE,x0
	rep	#4
	lsl	a
	add	x0,a	y:<LQ,x0
	jset	#9,x1,_y
	add	x0,a
	jmp	_q
_y:	sub	x0,a	#>$80000E,x0
	add	x0,a
_q:	move	a1,x:(r1)+
	move	#>$80,y0
	mpy	x1,y0,a	#>$FF,x0
	and	x0,a	#>FLAG,x0
	or	x0,a	a1,r3
	move	a1,x:(r1)+
	move	#$80,n3
	nop
	jclr	#2,x:(r3+n3),lpal		; its colours: to look for when they change
lpald:	move	r5,a
	asl	a	y:LDD,x0
	add	x0,a	y:<ONE,b
	jclr	#8,x1,_x
	neg	b	#>7,x0
	add	x0,a
_x:	move	a1,x:(r1)+
	move	b1,x:(r1)+
	move	r5,x:(r1)+
	rts
; (Single inks of it may be marked: the head's, the status line's, a star's.  That all are is
; to be seen at the sprites' ink 128 further, a blank one)
lpal:	bset	#2,x:(r3+n3)
	move	(r3)+
	do	#15,_e
	bset	#2,x:(r3)+
_e:	nop
	jmp	lpald

; a cells from r5 on into LINE, and their blocks x0 and b into T
drw:	or	x0,b	y:<T,x0
	or	x0,b	a1,x0
	move	b1,y:<T
	move	y:<YY,a
	asl	a	#>$20,y1
	move	a1,n1
	move	#>15,x1
	dc	$06C400,lrts-1			; do x0,lrts (the assembler wants a loop's end behind it)
	move	x:(r5)+,b
	tst	b	b1,r1
	move	x:(r5)+,x0
	move	x:(r5)+,r0
	move	x:(r5)+,n0
	jlt	ldn
	move	(r1)+n1
ldh:	dc	$060280,lnxt-1			; do #2,lnxt
	move	x:(r1)+,a
	tst	a	a1,y0
	jgt	<lop
	jlt	<lmi
	move	(r0)+n0
	move	(r0)+n0
	move	(r0)+n0
	move	x:(r0),a
	jmp	<lend
ldn:	move	(r1)-n1
	jmp	ldh
; n lines of the locked background, from `line` on, become what d lines before them was
c_slide:
	want	3
	move	y:(r0)+,b			; the line
	move	y:(r0)+,x1
	move	y:(r0)+,a
	neg	a	y:<ONE,y0
	jgt	_u
	add	x1,b	#>-1,y0			; down: from the last one on
	add	y0,b
_u:	move	a1,y1
	move	#0,n0
	do	x1,_e
	jsr	need				; (only to look after the host and the last list)
	tfr	b,a	#0,x0
	jsr	mline
	move	a1,r2
	tfr	b,a	y1,x0
	jsr	mline
	move	a1,r1
	do	#16,_c
	move	y:(r1)+,x0
	move	x0,y:(r2)+
_c:	tfr	b,a
	jsr	forgot
	add	y0,b
_e:	rts
; a + x0, a line of the bitmap: its place in MASK
mline:	add	x0,a	#>$FF,x0
	and	x0,a	#>MASK,x0
	rep	#4
	lsl	a
	or	x0,a
	rts
LNONE	equ	*-$4000
	dc	255				; no band
LCEND	equ	*-$4000
	if	@cvi(*)>LCODE+LCMAX+$4000
	fail	'the code of the layer is too long'
	endif

	org	p:CODE1
get8:	move	y:(r0)+,x0			; a0 = the word << 8
	move	#>$80,x1
	mpy	x0,x1,a
	rts

; Sprite tiles: w01 (planes 0 and 1) and w23 of a line to two words of four pens
c_tiles:
	want	2
	move	y:(r0)+,a
	move	a1,y:<TMP0
	move	y:(r0)+,a
	rep	#4
	lsr	a
	move	a1,x0
	do	x0,_c
	want	16
	move	y:<TMP0,a			; TILES + (first & $FF00) + (first >> 3 & $1E)
	move	#>16,x0
	add	x0,a	a,b
	move	a1,y:<TMP0
	move	b1,a
	rep	#3
	lsr	a
	move	#>$1E,x0
	and	x0,a
	move	a1,x1
	move	#>$FF00,x0
	and	x0,b
	move	#>TILES,x0
	or	x1,b
	add	x0,b
	move	b1,r1
	move	#30,n1
	jsr	tile16
	nop
_c:	rts
; 16 words from r0 on to y:(r1): a line's two words, and n1 further
tile16:	move	#BUF,r2
	do	#8,_a
	move	y:(r0)+,x0
	move	x0,y:(r2)+
_a:	move	#BUF,r2
	do	#8,_b
	move	y:(r0)+,x0			; planes 2, 3
	move	#>15,x1
	move	#>T4,y0
	nib	x0,$800,r3			; 2, left half
	nib	x0,$80000,r4			; 3, left
	nib	x0,$8000,r5			; 2, right
	move	x0,a
	and	x1,a
	or	y0,a	y:(r4),b		; 3, right
	move	a1,r4
	asl	b	y:(r3),x0
	add	x0,b	y:(r5),x0		; b = the left half's
	move	b1,y:<TMP1
	move	y:(r4),b
	asl	b
	add	x0,b
	move	b1,y:<TMP2
	move	y:(r2)+,x0			; planes 0, 1
	nib	x0,$800,r3
	nib	x0,$80000,r4
	nib	x0,$8000,r5
	move	x0,a
	and	x1,a
	or	y0,a	y:<TMP1,b
	asl	b	y:(r4),x0
	add	x0,b	y:(r3),x0
	asl	b	a1,r4
	add	x0,b	y:(r5),x1
	move	b1,y:(r1)+
	move	y:<TMP2,b
	asl	b	y:(r4),x0
	add	x0,b
	asl	b
	add	x1,b
	move	b1,y:(r1)+
	move	(r1)+n1
_b:	rts

c_pens:	move	y:(r0)+,x0
	do	x0,_e
	want	2
	move	y:(r0)+,a
	move	a1,r1
	move	a1,y:<TMP0
	move	y:(r0)+,x0
	move	#>$80,x1
	mpy	x0,x1,a	#>3,x0			; << 8; bit 1: changed, bit 0: never 0
	move	a0,a
	or	x0,a	x:(r1),b		; bit 2: the head or the status line has it
	move	#>4,x0
	and	x0,b
	move	b1,x0
	or	x0,a	x0,y:<TMP1
	move	y:<TMP0,b			; ink 0 is no colour
	tst	b
	jeq	_n
	move	a1,x:(r1)
	bset	#0,y:<CHG
	move	y:<TMP0,a
	move	#>128,x0
	cmp	x0,a
	jge	_s
	move	y:<TMP1,b
	tst	b
	jeq	_n
	bset	#1,y:<CHG
	jmp	_n
_s:	rep	#4
	lsr	a
	move	#>7,x0
	and	x0,a
	move	#>PCH,x0
	add	x0,a
	move	a1,r1
	move	y:<ONE,x0
	move	x0,y:(r1)
_n:	nop
_e:	rts

; A cell of the locked background: a bit a pixel, and "fresh"
c_blank:
	jsr	cellat
	clr	a
	move	#BUF,r2
	rep	#8
	move	a,y:(r2)+
	jmp	putcell
c_cell:	jsr	cellat
	want	17
	move	y:(r0)+,a
	move	a1,y:<TMP2			; the flips
	move	#BUF,r2
	move	#>$FF,x1
	do	#8,_a
	move	y:(r0)+,a
	jsr	or8
	move	b1,y:(r2)+
_a:	move	#BUF,r2
	do	#8,_b
	move	y:(r0)+,a
	jsr	or8
	move	y:(r2),x0
	or	x0,b
	move	b1,y:(r2)+
_b:	jclr	#0,y:<TMP2,_nx			; to the right: turn the bits round
	move	#BUF,r2
	do	#8,_c
	move	y:(r2),a
	clr	b
	do	#8,_d
	lsr	a
	rol	b
_d:	nop
	move	b1,y:(r2)+
_c:	nop
_nx:
putcell:					; BUF's 8 lines to MASK, field TMP1 of the word at r1
	move	y:<TMP1,n3
	move	#FLD,r3
	move	#FSH,r4
	move	n3,n4
	move	y:(r3+n3),x1
	move	y:(r4+n4),y1
	move	#BUF,r2
	move	#1,n2
	jclr	#1,y:<TMP2,_u
	move	#BUF+7,r2			; upside down
	move	#-1,n2
_u:	move	#16,n1
	do	#8,_e
	move	y:(r2)+n2,x0
	mpy	x0,y1,a	y:(r1),b
	asr	a
	and	x1,b
	move	a0,x0
	or	x0,b
	move	b1,y:(r1)+n1
_e:	rts
	if	@cvi(*)>CODE1+$100
	fail	'CODE1 is full'
	endif
