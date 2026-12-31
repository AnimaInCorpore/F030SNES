; RACEMOCK: the race's track in true colour, as 68030 code (a mock-up;
; analysis/race-true-colour.md). The sampling is race.asm's (INSIDE and
; TILE0 loops, coordinate tables, the VRAM format); instead of the c2p every
; row's CGRAM indices become the instructions that draw them, as F030TREX's
; torus does:
;
;   move.w Rn,(a6)+                 a pixel
;   move.l Rn,(a6)+                 two of one colour
;   move.w #colour,(a6)+ and nop    a pixel of a colour that has no register
;
; and rts behind the last row. The registers and a6 are the 68030's business
; (falcon/racemock.s). The first unit is padding; FLUSH nops push the rts
; out of the DMA's FIFO.
;
; Memory
;   X:$0000-$3FFF  Mode 7 VRAM word i as (tile ^ $80) << 16 | texel
;   Y:$0000-$00FF  UNIT: CGRAM index -> move.w Rn,(a6)+ << 8, or
;                  $D00000 | colour if the colour has no register
;   Y:$0200-$03FF  = P: the program beyond the boot image
;   Y:$0400-$283F  TUB, TVB, T0U, T0V, T0W as in race.asm
;   Y:$2840-$2941  LB: the row's 256 CGRAM indices (the loop reads one ahead)
;   Y:$2950-       scalars
;   Y:$3000-$37FF  RING: units on their way out; r6 (m6) is the transmit
;                  interrupt's. A fast interrupt cannot test for the end, so
;                  it is off while fewer than MARGIN units wait
;   Y:$3800-$3FFF  ROWS: the picture's segments
;
; Host commands
;   4 PING     answers $524D4B ("RMK")
;   5 VRAM7    first VRAM word, count, then the words, low byte = the map's
;   6 LOAD     space (0 P, 1 X, 2 Y), address, count, words
;  13 TABLES   builds the coordinate tables
;  14 PICTURE  count, then as many words: for each of HEIGHT rows the number
;              of segments and per segment kind, pixels and, but for FILL, u,
;              v, du, dv (src/m7_plan.c's M7Seg). The code goes out over the
;              SSI; then answers its units, padding and rts counted, FLUSH not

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
RING	equ	$3000
RSIZE	equ	2048
ROWS	equ	$3800
HEIGHT	equ	84
TIE	equ	14		; SSI CRB: transmit interrupt enable
MARGIN	equ	288		; more than goes out between two looks: a row takes
				; up to 6,500 cycles, a unit 32
ROOM	equ	800		; a row's units at worst: 256 * 3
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
em_im:	move	#>$3CFC00,x0		; move.w #colour,(a6)+
	move	x0,y:(r3)+
	move	x1,a
	rep	#8
	lsl	a
	move	a1,y:(r3)+
	move	#>$4E7100,x1		; and a nop: what em_put stores has to be an
	jmp	em_put			; instruction, and to compare as NONE does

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
	do	#HEIGHT,pi_e
	jsr	look
	jsr	row
	jsr	look
	jsr	emit
	nop
pi_e:	jsr	look
	move	#>RSIZE-1,x0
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
