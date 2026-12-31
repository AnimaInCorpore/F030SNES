; The race's track in true colour, as 68030 code (analysis/race-true-
; colour.md): for the game (src/smkx_race.c, SMKX_RACE) and for the mock-up
; (src/racemock.c). The sampling is race.asm's (INSIDE and TILE0 loops,
; coordinate tables, the VRAM format); instead of the c2p every row's CGRAM
; indices become the instructions that draw them, as F030TREX's torus does:
;
;   move.w Rn,(a6)+                 a pixel
;   move.l Rn,(a6)+                 two of one colour
;   move.w #colour,(a6)+ and nop    a pixel of a colour that has no register
;   move.l #colours,(a6)+           two such, side by side
;
; and rts behind the last row. The registers are the 68030's business, and a6
; if no address comes first. The first unit is padding; FLUSH nops push the
; rts out of the DMA's FIFO.
;
; Memory
;   X:$0000-$3FFF  Mode 7 VRAM word i as (tile ^ $80) << 16 | texel
;   Y:$0000-$00FF  UNIT: CGRAM index -> move.w Rn,(a6)+ << 8, or
;                  $D00000 | colour if the colour has no register
;   Y:$0200-$03FF  = P: the program beyond the boot image
;   Y:$0400-$283F  TUB, TVB, T0U, T0V, T0W as in race.asm
;   Y:$2840-$2941  LB: the row's 256 CGRAM indices (the loop reads one ahead)
;   Y:$2950-       scalars
;   Y:$2A00-$37FF  ROWS: the picture's segments
;   Y:$3800-$3FFF  RING: units on their way out; r6 (m6) is the transmit
;                  interrupt's. A fast interrupt cannot test for the end, so
;                  it is off while fewer than MARGIN units wait
;
; Host commands
;   4 PING     answers $524D4B ("RMK")
;   5 VRAM7    first VRAM word, count, then the words, low byte = the map's
;   6 LOAD     space (0 P, 1 X, 2 Y), address, count, words
;  13 TABLES   builds the coordinate tables
;  14 PICTURE  count, then as many words (at most $E00), the rows: the number
;              of segments and per segment kind, pixels and, but for FILL, u,
;              v, du, dv (src/m7_plan.c's M7Seg). A row of 0 segments is an
;              address instead, its high and low word in bits 23-8: movea.l
;              #address,a6. $100 is no row either: 256 units of a pattern, to
;              test the link (PATTERN more each, bits 23-8). $101 is a block
;              of rows as the SNES's registers have them, see bl_row. A
;              negative number ends the picture. The code goes out over the SSI; then
;              answers its units, padding and rts counted, FLUSH not

	opt	mex
	include	'ioequ.inc'

UNIT	equ	$0000
TUB	equ	$0400
TVB	equ	$0C00
T0U	equ	$1800
T0V	equ	$2000
T0W	equ	$2800
LB	equ	$2840
T0OK	equ	$2951
NSEG	equ	$2952
SCNT	equ	$2953
SU	equ	$2954
SV	equ	$2955
SDU	equ	$2956
SDV	equ	$2957
OUTW	equ	$2958		; the ring's writer
TOTAL	equ	$2959
SEGP	equ	$295A		; the next segment in ROWS
PAT	equ	$295B		; the link test's last unit
SKIP	equ	$295C		; bytes << 8 from a row's end to the next one's
				; start (LOAD sets it): lea n(a6),a6; 0: none
BN	equ	$295D		; a block's rows to come
BP	equ	$295E		;   its next row in ROWS
BH	equ	$295F		;   h, v, y + 1: << 13
BV	equ	$2960
BY	equ	$2961
BX0	equ	$2962		;   the centre: << 6
BY0	equ	$2963
BM	equ	$2964		; a row's A, B, C, D: << 8
BU	equ	$2968		; an axis: the first pixel's coordinate, its step,
				; the pixels from-to that are inside; both axes
BE	equ	$2970		; 56 bits; or where ROWS goes on
BR	equ	$2973		; the row's inside, from and to
SEGS	equ	$2975		; the row's segments, as in ROWS
ROWS	equ	$2A00
RING	equ	$3800
RSIZE	equ	2048
PATTERN	equ	$35A7C9
TIE	equ	14		; SSI CRB: transmit interrupt enable
MARGIN	equ	288		; more than goes out between two looks: a row takes
				; up to 6,500 cycles, a unit 32
ROOM	equ	800		; more than a row's units at worst: 128 * 4
FLUSH	equ	33
NONE	equ	$300000		; no unit: equals none, and see em_px
PAIR	equ	$100000		; move.w Rn,(a6)+ - move.l Rn,(a6)+

	org	p:$0000
	jmp	start

	org	p:$0010			; SSI transmit data, and with exception
	movep	y:(r6)+,x:m_tx
	nop
	movep	y:(r6)+,x:m_tx
	nop

	org	p:$0040
start:
	movep	#1,x:m_pbc		; host port on
	movep	#0,x:m_bcr		; no wait states
	movep	#0,x:m_crb		; SSI transmitter off while set up
	movep	#$4000,x:m_cra		; 16-bit words
	movep	#$01C0,x:m_pcc		; PC6/SCK, PC7/SRD, PC8/STD to the SSI
	movep	#$0030,x:m_pcddr	; PC5 GPIO: the frame line (SC2), PC4
	movep	#$1a00,x:m_crb		; TE, network, synchronous, clock in
	movep	#$0020,x:m_pcd		; SC2 high: record may take words
	movep	#$3000,x:m_ipr		; SSI interrupts at level 2
	clr	a
	move	a1,y:T0OK
	move	a1,y:SKIP
	move	a1,y:BN
	move	#>RSIZE-1,x0
	move	x0,m6
	andi	#$fc,mr			; interrupts on (the transmit one is off)

main:	jsr	get
	move	#CMDT,r0
	move	a1,n0
	move	#>CMDN,x0
	cmp	x0,a
	jhs	main			; unknown command
	movem	p:(r0+n0),r1
	nop
	jmp	(r1)

CMDT:	dc	main,main,main,main,cmd_ping,cmd_vram,cmd_load,main
	dc	main,main,main,main,main,cmd_tables,cmd_pict
CMDN	equ	*-CMDT

get:	jclr	#m_hrdf,x:m_hsr,get
	movep	x:m_hrx,a
	rts

put:	jclr	#m_htde,x:m_hsr,put
	movep	a1,x:m_htx
	rts

cmd_ping:
	move	#>$524D4B,a
	jsr	put
	jmp	main

; LOAD: space, address, count, then the words
cmd_load:
	jsr	get
	move	a1,x1			; space
	jsr	get
	move	a1,r0
	jsr	get
	move	a1,x0			; count
	move	x1,a
	tst	a
	jeq	ld_p
	move	#>1,y1
	cmp	y1,a
	jeq	ld_x
	do	x0,ld_ye
	jsr	get
	move	a1,y:(r0)+
ld_ye:	jmp	main
ld_x:	do	x0,ld_xe
	jsr	get
	move	a1,x:(r0)+
ld_xe:	jmp	main
ld_p:	do	x0,ld_pe
	jsr	get
	movem	a1,p:(r0)+
ld_pe:	jmp	main

; look: the transmitter on if at least MARGIN units wait, else off; comes back
; once ROOM units are free
look:	move	y:OUTW,a
	move	r6,x0
	sub	x0,a
	move	#>RSIZE-1,x0
	and	x0,a
	move	a1,x0			; (and leaves a2 as it was)
	tfr	x0,a
	move	#>MARGIN,x0
	cmp	x0,a
	jlt	lk_low
	bset	#TIE,x:m_crb
	move	#>RSIZE-1-ROOM,x0
	cmp	x0,a
	jgt	look
	rts
lk_low:	bclr	#TIE,x:m_crb
	rts

; ---------------------------------------------------------------------------
; A row: its segments into LB
row:	move	y:SEGP,r1
	move	#LB,r7
	move	y:(r1)+,x0
	move	x0,y:NSEG
	move	r1,y:SEGP
rw_seg:	move	y:SEGP,r1
	move	#>1,x0
	move	y:(r1)+,a		; kind
	move	y:(r1)+,x1		; count
	move	x1,y:SCNT
	cmp	x0,a
	jeq	seg_in
	move	#>2,x0
	cmp	x0,a
	jeq	seg_t0
	; FILL: CGRAM index 0
	move	r1,y:SEGP
	clr	b
	rep	x1
	move	b1,y:(r7)+
rw_nx:	move	y:NSEG,a		; the next segment
	move	#>1,x0
	sub	x0,a
	move	a1,y:NSEG
	jgt	rw_seg
	rts

; INSIDE, as race.asm's seg_in (see there): u, v in 0..$3FFFF
seg_in:	move	y:(r1)+,a		; u
	asl	a
	asl	a
	move	#>1024*TUB,x0
	add	x0,a
	move	a1,y:SU
	move	y:(r1)+,a		; v
	asl	a
	asl	a
	move	#>1024*TVB,x0
	add	x0,a
	move	a1,y:SV
	move	y:(r1)+,a		; du
	asl	a
	asl	a
	move	a1,y:SDU
	move	a,b			; (its sign)
	move	y:(r1)+,a		; dv
	move	r1,y:SEGP
	asl	a
	asl	a
	tst	b
	jge	si_p
	move	#>1,x0
	sub	x0,a
si_p:	move	a1,y:SDV
	move	y:SCNT,b
	move	#>1,y0
	sub	y0,b
	move	b1,r5			; count - 1
	move	y:SV,a
	move	y:SU,a0
	move	y:SDU,x0
	move	y:SDV,x1
	move	#>$2000,y1
	move	#>$400,n1
	move	#>$400,n0
	jeq	si_one			; (the sub's Z: moves keep the CCR)
	jsr	si_head
	do	r5,si_e
	move	b1,r3
	move	a1,y0
	move	x:(r3+n3),n5
	mpy	y0,y1,b		a0,y0
	mpy	y0,y1,b		b1,r1
	add	x,a		b1,r0
	move	y:(r1)+n1,r2
	move	y:(r0)+n0,n2
	move	y:(r1),b
	move	x:(r2+n2),y0
	mac	y0,y1,b		y:(r0),n3
	move	n5,y:(r7)+
si_e:	jmp	si_tl
si_one:	jsr	si_head
si_tl:	move	b1,r3			; the last pixel's tail
	nop
	move	x:(r3+n3),n5
	move	n5,y:(r7)+
	jmp	rw_nx

si_head:
	move	a1,y0
	mpy	y0,y1,b		a0,y0
	mpy	y0,y1,b		b1,r1
	add	x,a		b1,r0
	move	y:(r1)+n1,r2
	move	y:(r0)+n0,n2
	move	y:(r1),b
	move	x:(r2+n2),y0
	mac	y0,y1,b		y:(r0),n3
	rts

; TILE0, as race.asm's seg_t0: u, v, du, dv modulo 2048
seg_t0:	move	y:T0OK,a
	tst	a
	jeq	st_new
st_ok:	move	y:(r1)+,a		; u
	move	#>T0U,x0
	add	x0,a
	move	a1,r0
	move	y:(r1)+,a		; v
	move	#>T0V,x0
	add	x0,a
	move	a1,r4
	move	y:(r1)+,n0
	move	y:(r1)+,n4
	move	r1,y:SEGP
	move	#>2047,x0
	move	x0,m0
	move	x0,m4
	move	y:SCNT,r5
	move	y:(r0)+n0,n2		; the first pixel's column
	move	y:(r4)+n4,r2		;   and row
	do	r5,st_e
	move	y:(r2+n2),x0		; the texel
	move	y:(r0)+n0,n2		; the next pixel's
	move	y:(r4)+n4,r2
	move	x0,y:(r7)+
st_e:	move	#>$FFFF,x0
	move	x0,m0
	move	x0,m4
	jmp	rw_nx

; ---------------------------------------------------------------------------
; The row's instructions. A holds the last unit, X1 this pixel's. One jump
; finds both special cases: jnr is taken if A - X1 is zero (the same colour
; again) or normalized, and that it is only for a colour without a register:
; units and NONE lie within 0.14 of each other, so their differences stay
; below a half, but $D0xxxx is -0.37, 0.7 to 1.0 away from all of them.
emit:	move	#>RSIZE-1,x0
	move	x0,m3
	move	y:OUTW,r3
	move	#LB,r5
	move	#>PAIR,y1
	move	#>$80,y0		; times this is << 8, in a product's low word
	move	#-3,n3
	move	#>NONE,a
	move	y:(r5)+,r2
	do	#256,em_e
em_px:	move	y:(r2),x1
	cmp	x1,a	y:(r5)+,r2	; (the next pixel's index)
	jnr	em_sp
em_put:	tfr	x1,a	x1,y:(r3)+
em_e:	move	y:OUTW,x0
	move	r3,y:OUTW
	move	r3,a
	sub	x0,a
	move	#>RSIZE-1,x0
	and	x0,a
	move	a1,x0
	move	y:TOTAL,a
	add	x0,a
	move	a1,y:TOTAL
	move	#>$FFFF,x0
	move	x0,m3
	rts
em_sp:	jne	em_im
	sub	y1,a	(r3)-		; the last move.w becomes a move.l, which
	move	a1,x1			; equals no unit: a third pixel starts anew
	jmp	em_put
em_im:	mpy	x1,y0,b	#>$4E7100,x0
	cmp	x0,a	#>$3CFC00,x1	; move.w #colour,(a6)+
	jeq	em_two
	move	x1,y:(r3)+
	move	b0,y:(r3)+
	move	x0,x1			; and a nop: what em_put stores has to be an
	jmp	em_put			; instruction, and to compare as NONE does
; Behind such a pixel, whose nop is the last unit: the three become move.l
; #colours,(a6)+. Its last word is any colour, so A must not hold it, and
; em_put is passed by: the loop is counted here
em_two:	move	(r3)-
	move	#>$2CFC00,x1
	move	b0,y:(r3)+
	move	x1,y:(r3+n3)
	move	#>NONE,a
	movec	lc,b
	move	#>1,x0
	sub	x0,b
	jeq	em_tw1
	movec	b1,lc
	jmp	em_px
em_tw1:	enddo
	jmp	em_e

	if	@cvi(*)>$200
	fail	'the program is larger than the internal program RAM'
	endif

; ---------------------------------------------------------------------------
; Beyond the boot image (LOAD, as the extension's blocks)
	org	p:$0200
cmd_pict:
	jsr	get
	move	a1,x0
	move	#ROWS,r0
	move	r0,y:SEGP
	do	x0,pi_in
	jclr	#m_hrdf,x:m_hsr,*
	movep	x:m_hrx,y:(r0)+
pi_in:	move	#RING,r6
	move	r6,y:OUTW
	move	#>1,x0
	move	x0,y:TOTAL
	jclr	#m_tde,x:m_sr,*		; the padding goes out polled: Hatari raises
	movep	#0,x:m_tx		; the interrupt only once record took a word
	clr	a
	move	a1,y:PAT
pi_row:	jsr	look
	move	y:BN,a
	tst	a
	jgt	bl_row
	move	y:SEGP,r1
	move	#>$100,x0
	move	y:(r1),a
	tst	a
	jlt	pi_e
	jeq	pi_to
	cmp	x0,a
	jeq	pi_ts
	jgt	pi_bl
	jsr	row
	jsr	look
	jsr	emit
pi_sk:	move	y:SKIP,x1
	move	x1,a
	tst	a
	jeq	pi_row
	move	#>RSIZE-1,x0
	move	x0,m3
	move	y:OUTW,r3
	move	#>$4DEE00,x0
	move	x0,y:(r3)+
	move	x1,y:(r3)+
	jsr	em_e
	jmp	pi_row
pi_to:	move	#>RSIZE-1,x0		; movea.l #address,a6
	move	x0,m3
	move	y:OUTW,r3
	move	(r1)+
	move	#>$2C7C00,x0
	move	x0,y:(r3)+
	move	y:(r1)+,x0
	move	x0,y:(r3)+
	move	y:(r1)+,x0
	move	x0,y:(r3)+
	move	r1,y:SEGP
	jsr	em_e
	jmp	pi_row
pi_ts:	move	#>RSIZE-1,x0		; the test pattern
	move	x0,m3
	move	y:OUTW,r3
	move	(r1)+
	move	r1,y:SEGP
	move	y:PAT,a
	move	#>PATTERN,x0
	do	#256,pi_te
	add	x0,a
	move	a1,y:(r3)+
pi_te:	move	a1,y:PAT
	jsr	em_e
	jmp	pi_row
; ---------------------------------------------------------------------------
; A block of rows: $101, rows, then h, v and the first row + 1 (<< 13), the
; centre x, y (<< 6), and per row the matrix A, B, C, D in bits 15-0. In 1/256
; texels, a product rounded down to 64 as the SNES does:
;   u = A * h + B * v + B * y + 256 * x,  A more each pixel;  v: C, D, y
; Outside 0..$3FFFF the course is its tile 0. u and v are linear, so what is
; inside is one piece of the row; bl_se finds its ends.
pi_bl:	move	(r1)+
	move	#BN,r2
	move	y:(r1)+,x0
	move	x0,y:(r2)+
	move	(r2)+
	do	#5,bl_he
	move	y:(r1)+,x0
	move	x0,y:(r2)+
bl_he:	move	r1,y:BP
	move	y:BN,a			; ROWS goes on behind the block
	lsl	a
	lsl	a
	move	a1,n1
	nop
	move	(r1)+n1
	move	r1,y:SEGP
	jmp	pi_row

bl_row:	move	#>1,x0
	sub	x0,a
	move	a1,y:BN
	move	y:BP,r1
	move	#BM,r2
	move	#>$80,y1
	do	#4,bl_ab
	move	y:(r1)+,x0
	mpy	x0,y1,a
	move	a0,y:(r2)+
bl_ab:	move	r1,y:BP
	move	#BM,r2
	move	#BU,r3
	move	y:BX0,b
	jsr	bl_ax
	move	y:BY0,b
	jsr	bl_ax
	move	y:BY,a			; y + 1
	move	#>$2000,x0
	add	x0,a
	move	a1,y:BY
	move	#BU+2,r3		; both axes inside
	move	#BU+6,r2
	move	y:(r3)+,a
	move	y:(r2)+,x0
	cmp	x0,a
	tlt	x0,a
	move	a1,y:BR
	move	y:(r3)+,b
	move	y:(r2)+,x0
	cmp	x0,b
	tgt	x0,b
	move	b1,y:BR+1
	; the segments: r5 counts them, r7 writes
	move	#SEGS+1,r7
	move	#0,r5
	cmp	a,b
	jgt	bl_in
	move	#>256,b			; nothing is inside
	clr	a
	jsr	bl_t0
	jmp	bl_dr
bl_in:	move	a1,b			; in front of it
	clr	a
	jsr	bl_t0
	move	y:BR,a			; inside
	move	y:BR+1,b
	move	#>1,x1
	move	#>$FFFFFF,y1
	jsr	bl_sg
	move	y:BR+1,a		; behind it
	move	#>256,b
	jsr	bl_t0
bl_dr:	move	r5,y:SEGS
	move	y:SEGP,x0
	move	x0,y:BE			; (row leaves BE alone)
	move	#SEGS,r1
	move	r1,y:SEGP
	jsr	row
	move	y:BE,x0
	move	x0,y:SEGP
	jsr	look
	jsr	emit
	jmp	pi_sk

; a segment of pixels a..b - 1, if there are any: of tile 0, its coordinates
; modulo 2048; or (bl_sg) of kind x1, its coordinates masked with y1
bl_t0:	move	#>2,x1
	move	#>2047,y1
bl_sg:	move	a1,x0			; the first pixel
	sub	x0,b
	jle	bl_no
	move	x1,y:(r7)+
	move	b1,y:(r7)+
	move	(r5)+
	move	#BU,r2
	move	#BU+4,r4
	jsr	bl_co
	move	#BU+4,r2
	jsr	bl_co
	move	y:BU+1,a
	and	y1,a
	move	a1,y:(r7)+
	move	y:BU+5,a
	and	y1,a
	move	a1,y:(r7)+
bl_no:	rts
bl_co:	move	y:(r2)+,b		; start + pixel * step, modulo 2^24
	move	y:(r2)+,y0
	mpy	x0,y0,a
	asr	a
	move	a0,a
	add	b,a
	and	y1,a
	move	a1,y:(r7)+
	rts

; an axis: b = its centre, r2 its two coefficients, r3 where the four results
; go. A coordinate is kept in units of 2^-22: a product rounded down to 64
; is then its bits from A1's 4 on
bl_ax:	move	y:(r2)+,x0
	move	y:(r2)+,x1
	move	#>$FFFFF0,y1
	move	y:BH,y0
	mpy	x0,y0,a
	and	y1,a
	move	#0,a0
	add	a,b
	move	y:BV,y0
	mpy	x1,y0,a
	and	y1,a
	move	#0,a0
	add	a,b
	move	y:BY,y0
	mpy	x1,y0,a
	and	y1,a
	move	#0,a0
	add	a,b
	tfr	b,a			; the first pixel's, modulo 2^24
	asl	a
	asl	a
	move	a1,y:(r3)+
	move	#>$8000,y0
	mpy	x0,y0,a
	move	a1,y:(r3)+
	; a step to the left is one to the right from the other side
	tst	a
	jge	bl_ri
	move	#>$FFFF,a		; 2^18 - 1
	move	#>$C00000,a0
	sub	b,a
	tfr	a,b
bl_ri:	move	b2,y:BE
	move	b1,y:BE+1
	move	b0,y:BE+2
	jsr	bl_se
	move	a1,y:(r3)+
	move	y:BE,b2
	move	y:BE+1,b1
	move	y:BE+2,b0
	move	#>$10000,a		; 2^18
	sub	a,b
	jsr	bl_se
	move	a1,y:(r3)+
	rts

; a = the first pixel at which b + pixel * |step| is not negative, 0 to 256:
; halves the way left eight times; the pixels gone are counted in b's lowest
; bits, 22 of which are free
bl_se:	tst	b	#>$100000,y0
	jge	bl_s0
	mpy	x0,y0,a
	abs	a
	move	#>128,a0
	do	#8,bl_se1
	add	a,b
	jlt	bl_s1
	sub	a,b
bl_s1:	asr	a
	nop
bl_se1:	move	b0,b
	move	#>$FF,y0
	and	y0,b
	move	#>1,a
	add	b,a
	rts
bl_s0:	clr	a
	rts

pi_e:	move	#>RSIZE-1,x0
	move	x0,m3
	move	y:OUTW,r3
	move	#>$4E7500,x0		; rts
	move	#>$4E7100,x1		; nop
	move	x0,y:(r3)+
	rep	#FLUSH
	move	x1,y:(r3)+
	bset	#TIE,x:m_crb
pi_dr:	move	r6,a
	move	r3,x0
	cmp	x0,a
	jne	pi_dr
	bclr	#TIE,x:m_crb
	jclr	#m_tde,x:m_sr,*
	move	#>$FFFF,x0
	move	x0,m3
	move	y:TOTAL,a
	move	#>1,x0
	add	x0,a
	jsr	put
	jmp	main

; tile 0's texels: X:0..63, bits 7-0
st_new:	move	#>1,a
	move	a1,y:T0OK
	move	#0,r0
	move	#T0W,r2
	move	#>$FF,y0
	do	#64,st_b
	move	x:(r0)+,a
	and	y0,a
	move	a1,y:(r2)+
st_b:	jmp	st_ok

; VRAM7: words as (tile ^ $80) << 16 | texel
cmd_vram:
	clr	a
	move	a1,y:T0OK		; tile 0 may change
	jsr	get
	move	a1,r0
	jsr	get
	move	a1,x0
	do	x0,vr_e
	jsr	get			; a1 = texel << 8 | tile
	move	a1,x0
	move	#>$8000,y0		; texel = w >> 8: a product's high word
	mpy	x0,y0,b
	move	#>$FF,y1
	and	y1,a			; tile
	move	#>$80,y1
	eor	y1,a
	move	a1,x0
	mpy	x0,y0,a			; (tile ^ $80) << 16 in a0
	move	a0,a
	move	b1,y1
	or	y1,a
	move	a1,x:(r0)+
vr_e:	jmp	main

cmd_tables:
	move	#TUB,r0			; TUM, TUF
	move	#TUB+$400,r1
	move	#TVB,r2			; TVM, TVF
	move	#TVB+$400,r3
	clr	a
	move	#>1,x0
	move	#>7,x1
	move	#>8192,y1
	do	#1024,tb_e
	move	a1,b
	lsr	b
	lsr	b
	lsr	b
	move	b1,y:(r0)+		; tu >> 3
	rep	#7
	lsl	b
	move	b1,y:(r2)+		; (tv >> 3) * 128
	move	a1,b
	and	x1,b
	move	b1,y:(r1)+		; tu & 7
	lsl	b
	lsl	b
	lsl	b
	add	y1,b
	move	b1,y:(r3)+		; (tv & 7) * 8 + 8192
	add	x0,a
tb_e:
	move	#T0U,r0			; T0U, T0V
	move	#T0V,r1
	move	#>T0W,y1
	clr	a
	do	#2048,t0_e
	move	a1,b
	rep	#8
	lsr	b
	and	x1,b
	move	b1,y:(r0)+		; (j >> 8) & 7
	lsl	b
	lsl	b
	lsl	b
	add	y1,b
	move	b1,y:(r1)+		; T0W + ((j >> 8) & 7) * 8
	add	x0,a
t0_e:	jmp	main

	if	@cvi(*)>$400
	fail	'the program runs into the coordinate tables'
	endif

	end
