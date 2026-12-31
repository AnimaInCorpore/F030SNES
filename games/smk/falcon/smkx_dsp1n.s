; The DSP-1 commands of SMK's race in 68030 code, for the ordinary cases.
; Included by smkx_upd.s (UPD_NATIVE).
;
; src/dsp1_native.c stays the reference: each routine here gives the same
; results and leaves the same data RAM for the inputs it takes, and says so
; with d0 = 0. For anything else it returns d0 <> 0 and the C routine runs
; the command from the start; nothing a command reads is changed before.
; `make test-dsp1n` compares both on the 68030 (falcon/dsp1ntest.s).
;
; In: dsp1n_in. Out: dsp1n_out. Clobbers d0-d7/a0-a2. The projection's data RAM
; is complete after dsp1n_settle.
;
; What makes them short: the firmware normalizes each value with a count of
; shifts and a multiplication by a power of two from its data ROM ($21-$40).
; Together these are plain shifts, except where the table differs from
; 2^n: its entry $3C is $0001 instead of $0010, its entry $31 is $7FFF, and
; it is 0 outside $22-$40.

MULADD	macro				; \3.w += RAM[\1] * \2 >> 15
	move.w	(2*\1,a0),d7
	muls.w	\2,d7
	add.l	d7,d7
	swap	d7
	add.w	d7,\3
	endm

; \1.w (an aligned mantissa, -$4000..$3FFF) as the firmware's table leaves
; it: shift 0 multiplies by $7FFF, shift 11 is a shift by 15.
ALIGNED	macro
	cmpi.w	#$2000,\1
	bge.s	.dec\@
	move.w	\1,d7
	addq.w	#8,d7
	cmpi.w	#16,d7
	bcc.s	.ok\@
	cmpi.w	#4,\1			; (-8..7: shift 11 or more)
	bge.s	.zero\@
	cmpi.w	#-4,\1
	bge.s	.ok\@
	moveq	#-1,\1
	bra.s	.ok\@
.zero\@:
	moveq	#0,\1
	bra.s	.ok\@
.dec\@:	subq.w	#1,\1
.ok\@:
	endm

; denorm16 ($077): \1.w = \1 * 2^(\2 - 15), clipped. \2 is lost, d7 too.
; To the right the last bits go the firmware's way: where every
; significant bit is shifted out the result is 0, for negative values too.
DENORM	macro
	moveq	#14,d7
	sub.w	\2,d7
	bmi.s	.left\@
	cmpi.w	#33,d7
	bhi	.c
	asr.w	d7,\1
	addq.w	#1,\1
	beq.s	.ok\@
	subq.w	#1,\1
	asr.w	#1,\1
	bra.s	.ok\@
.left\@:
	not.w	d7
	cmpi.w	#15,d7
	bhi	.c
	move.w	\1,\2
	asl.w	d7,\1
	bvc.s	.ok\@
	move.w	#$7fff,\1
	tst.w	\2
	bpl.s	.ok\@
	move.w	#$8001,\1
.ok\@:
	endm

; $06 project: the point X, Y, Z relative to the camera, projected.
dsp1n_project:
	lea	upd_ram,a0
	lea	dsp1n_in,a1
	move.w	(a1)+,d0		; the differences, 32 bits
	ext.l	d0
	move.w	(2*$3b,a0),d7
	swap	d7
	move.w	(2*$bb,a0),d7
	sub.l	d7,d0
	move.w	(a1)+,d1
	ext.l	d1
	move.w	(2*$2b,a0),d7
	swap	d7
	move.w	(2*$ab,a0),d7
	sub.l	d7,d1
	move.w	(a1),d2
	ext.l	d2
	move.w	(2*$1b,a0),d7
	swap	d7
	move.w	(2*$9b,a0),d7
	sub.l	d7,d2
	move.l	d0,d6			; the bits any of them uses
	bpl.s	.x
	not.l	d6
.x:	move.l	d1,d7
	bpl.s	.y
	not.l	d7
.y:	or.l	d7,d6
	move.l	d2,d7
	bpl.s	.z
	not.l	d7
.z:	or.l	d7,d6
	cmpi.l	#$7fff,d6
	bhi	.c			; more than 16 bits
	bfffo	d6{0:32},d5
	subi.w	#17,d5			; the shift all three have in common
	lsl.w	d5,d0
	lsl.w	d5,d1
	lsl.w	d5,d2
	asr.w	#1,d0
	asr.w	#1,d1
	asr.w	#1,d2
	ALIGNED	d0
	ALIGNED	d1
	ALIGNED	d2
	moveq	#16,d6
	sub.w	d5,d6
	movea.w	d6,a2			; a2 = the common exponent, 1..16
	moveq	#0,d3			; the rotation: d3, d4, d6
	moveq	#0,d4
	moveq	#0,d6
	MULADD	$7c,d0,d3
	MULADD	$7b,d0,d4
	MULADD	$7a,d0,d6
	MULADD	$6c,d1,d3
	MULADD	$6b,d1,d4
	MULADD	$6a,d1,d6
	MULADD	$5c,d2,d3
	MULADD	$5b,d2,d4
	MULADD	$5a,d2,d6
	movem.w	d0-d2,dsp1n_late+2	; RAM[$76], [$75], [$74]
	neg.w	d6			; the distance along the view, 32 bits
	ext.l	d6
	moveq	#14,d7
	sub.w	a2,d7
	bmi.s	.near
	asr.l	d7,d6
	addq.l	#1,d6
	beq.s	.dist			; (as in DENORM)
	subq.l	#1,d6
	asr.l	#1,d6
	bra.s	.dist
.near:	addq.w	#1,d7			; exponent 15: as it is; 16: doubled
	beq.s	.dist
	add.l	d6,d6
.dist:	move.w	(2*$4e,a0),d7		; + Les
	swap	d7
	move.w	(2*$ce,a0),d7
	add.l	d7,d6
	bvs	.c6
	beq	.c6
	move.l	d6,d7			; normalized: mantissa d6.w
	bpl.s	.pos
	not.l	d7
.pos:	bfffo	d7{0:32},d5
	cmpi.w	#5,d5
	beq	.c6			; (the table's odd entry)
	subq.w	#1,d5
	lsl.l	d5,d6
	swap	d6
	subi.w	#30,d5			; the exponent of the inverse
	lea	dsp1n_inv+$8000,a1	; the mantissa's inverse
	tst.w	d6
	bmi.s	.neg
	add.w	d6,d6
	move.w	(a1,d6.w),d6
	beq	.c6			; not used so far: C computes it
	bra.s	.inv
.neg:	neg.w	d6
	bvc.s	.n1
	subq.w	#1,d6
.n1:	add.w	d6,d6
	move.w	(a1,d6.w),d6
	beq	.c6
	neg.w	d6
.inv:	move.w	(2*$ce,a0),d0		; Les normalized: d0, exponent d1
	beq	.c6
	ext.l	d0
	move.l	d0,d7
	bpl.s	.lp
	not.l	d7
.lp:	bfffo	d7{0:32},d1
	subi.w	#17,d1
	lsl.w	d1,d0
	neg.w	d1
	addi.w	#15,d1
	add.w	d5,d1
	muls.w	d0,d6			; the scale d6, exponent d1
	add.l	d6,d6
	swap	d6
	muls.w	d6,d4			; V
	add.l	d4,d4
	swap	d4
	move.w	d1,d0
	add.w	a2,d0
	move.w	d0,d2
	DENORM	d4,d0
	move.w	d3,d0			; H
	muls.w	d6,d0
	add.l	d0,d0
	swap	d0
	DENORM	d0,d2
	addq.w	#8,d1			; M
	DENORM	d6,d1
	lea	dsp1n_out,a1
	move.w	d0,(a1)+
	move.w	d4,(a1)+
	move.w	d6,(a1)
	movem.w	d3-d6/a2,dsp1n_late+8	; for dsp1n_settle
	st	dsp1n_late
	moveq	#0,d0
	rts
.c6:
.c:	moveq	#1,d0
	rts

; The data RAM as the firmware's command $06 leaves it: the places and
; vectors it worked with. Only the next command could read them, and most are
; $06 again, which writes them all: so this is put off until another command
; begins (dsp1n_start), while the parameters are still in dsp1n_in.
; Preserves every register but the CCR.
dsp1n_settle:
	sf	dsp1n_late
	movem.l	d0-d6/a0-a2,-(sp)
	lea	upd_ram,a0
	movem.w	dsp1n_late+2,d0-d6/a2	; the mantissas, then d3-d6/a2 as above
	move.w	d0,(2*$76,a0)
	move.w	d1,(2*$75,a0)
	move.w	d2,(2*$74,a0)
	move.w	d3,(2*$73,a0)
	move.w	d4,(2*$72,a0)
	move.w	d6,(2*$71,a0)
	move.w	d5,(2*$f1,a0)
	move.w	a2,d0
	lea	(2*$f2,a0),a1
	moveq	#4,d1
.e:	move.w	d0,(a1)+		; the exponent, $f2-$f6
	dbra	d1,.e
	lea	dsp1n_in,a1
	lea	(2*$3c,a0),a0
	moveq	#2,d1
.p:	move.w	(a1)+,d0
	move.w	d0,$100(a0)		; X at $bc and $3c, Y at $ac and $2c, Z
	ext.l	d0
	swap	d0
	move.w	d0,(a0)
	lea	-$20(a0),a0
	dbra	d1,.p
	movem.l	(sp)+,d0-d6/a0-a2
	rts

; $04 triangle: radius * sine and cosine of the angle. The firmware's sine
; is a table of 256 steps a turn and a linear step between them.
dsp1n_triangle:
	lea	upd_rom,a0
	lea	dsp1n_in,a1
	move.w	(a1)+,d0
	move.w	d0,d6			; d6 = the angle's sign
	bpl.s	.abs
	neg.w	d0
	bvs.s	.c
.abs:	move.w	d0,d1
	lsr.w	#8,d1
	add.w	(2*$21b,a0),d1
	lea	(a0,d1.w*2),a2		; the sine's entry
	lsl.w	#2,d0
	and.w	(2*$21a,a0),d0
	muls.w	(2*$218,a0),d0
	add.l	d0,d0
	swap	d0			; d0 = the rest of the angle
	move.w	(a2),d1			; sine
	move.w	d1,d2
	muls.w	d0,d2
	add.l	d2,d2
	swap	d2
	move.w	(2*$219,a0),d3
	move.w	(a2,d3.w*2),d3		; cosine
	muls.w	d3,d0
	add.l	d0,d0
	swap	d0
	sub.w	d2,d3
	bvc.s	.cos
	move.w	#$8001,d3
.cos:	add.w	d0,d1
	bvc.s	.sin
	move.w	#$7fff,d1
.sin:	tst.w	d6
	bpl.s	.r
	neg.w	d1
.r:	move.w	(a1),d0			; the radius
	muls.w	d0,d1
	add.l	d1,d1
	swap	d1
	muls.w	d0,d3
	add.l	d3,d3
	swap	d3
	lea	dsp1n_out,a1
	move.w	d1,(a1)+
	move.w	d3,(a1)
	moveq	#0,d0
	rts
.c:	moveq	#1,d0
	rts
