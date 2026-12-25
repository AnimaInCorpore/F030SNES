; Axelay's hot routines as 68030 code (included by smkx_rt.s). The
; translation calls rt_native_<name> at the addresses in
; tools/smkx/natives.txt:
;
;	pea	<stub>			; the routine's RTL in this context
;	pea	<bits>.w		; M, X and D of P, as PHP sees them
;	jsr	rt_native_<name>
;
; Handled, a routine leaves every effect the 65816 code leaves - WRAM with
; the bytes below the stack pointer, A, X, Y, C, N, Z and V - and continues
; at the stub; declined, it has changed nothing but d4-d7/a0-a1 (free
; between two translated instructions) and returns to the translation.
; tools/s2_ticks.py compares WRAM and OAM with the SNES's after 60 ticks.
;
; Registers as in the translation: d0.w C, d1.l X, d2.l Y, d3 DBR << 16,
; a2 the direct page's host address, a3 DBR:$8000, a4 DBR:$0000, a5 WRAM,
; a6 S; the carry is X, V is rt_vf. WRAM and ROM words are little-endian.

	section	text,code
	xdef	rt_native_oblist,rt_native_obtab,rt_native_oblist0,rt_native_obone0,rt_native_obone0p
	xdef	rt_native_obone1,rt_native_oblistt,rt_native_obonet1,rt_native_obonet0,rt_native_obmid1
	xdef	rt_native_obmid0,rt_native_obmid0p,rt_native_hits

DECLINE	macro				; in the routine's first instructions only
	movea.l	(sp)+,a0
	addq.l	#8,sp
	jmp	(a0)
	endm

; ---------------------------------------------------------------------------
; The sprite emitters, $02AFC8-$02B301: an object's sprites from a ROM list
; into the OAM shadow. X = the object (position $06/$08, 8.8 fixed point,
; x halved), Y = a record in ROM. A list entry is dy, dx, tile, attributes.
; Direct page: $64 the shadow's write pointer, $66 the high table's, $68 the
; high table's byte in the making: it starts as $7F and takes two bits a
; sprite from the top; the 0 falls out with the fourth, and the byte goes to
; ($66).
;
; x = (dx * 128 + position) * 2, bits 16-8: that is dx + (position >> 7),
; nine bits, since dx * 128 has no low bits to carry from.

; d6 = $68 full: store it and start the next. Scratch d2.
OBFLUSH	macro
	moveq	#0,d2
	move.w	($66,a2),d2
	ror.w	#8,d2
	move.b	d6,(a4,d2.l)
	addq.b	#1,($66,a2)		; an 8-bit INC: the high byte stays
	moveq	#$7f,d6
	endm

; The guard of every routine: M = X = D = 0 and Y in $8000-$FEFF (ROM).
OBGUARD	macro
	tst.b	7(sp)
	bne	ob_decline
	cmpi.w	#$ff00,d2
	bge	ob_decline
	endm

ob_decline:
	DECLINE

; A tick whose sprites nobody will see (falcon/s2_live.s): the pointer $64
; moves on, so that the end of the frame ($02ADFC) clears what it must, and
; A, X, Y and the flags are what they are; the sprites are not made. $66 and
; $68 stay behind: the next tick starts them anew.
OBSKIP	macro
	ifne	S2_LIVE
	tst.b	s2_noob
	bne	\1
	endif
	endm
; the list at a0, d7 + 1 entries: a0 and a1 behind them
OBPAST	macro
	moveq	#0,d0
	move.w	d7,d0
	addq.l	#1,d0
	lsl.l	#2,d0
	adda.l	d0,a0
	adda.l	d0,a1
	endm

; $02B143 (count and list pointer at Y; size bit 1) and $02AFC8 (the same,
; y through the table at $E729).
rt_native_obtab:
	OBGUARD
	moveq	#0,d5
	move.b	($9,a2,d1.l),d5
	move.b	($e729-$8000,a3,d5.l),d5
	moveq	#0,d7
	move.b	d5,d7			; $BE = 0, $BF = the table's byte
	bra.s	ob_list
rt_native_oblist:
	OBGUARD
	move.w	($8,a2,d1.l),d7
	move.b	d7,d5			; $BF
ob_list:
	lea	(-$8000,a3,d2.l),a0
	moveq	#0,d6
	move.b	2(a0),d6
	beq	ob_decline		; 0 would be 65,536
	moveq	#0,d4
	move.w	(a0),d4
	ror.w	#8,d4
	cmpi.w	#$fc00,d4		; 255 entries stay in the bank
	bge	ob_decline
	lea	(-$8000,a3,d4.l),a0
	move.w	d7,($be,a2)
	move.w	d6,d7
	subq.w	#1,d7
	clr.w	($90,a2)
	move.w	($6,a2,d1.l),d4
	move.w	d4,($bc,a2)
	ror.w	#8,d4
	lsr.w	#7,d4
	move.w	d1,d0			; PHX
	ror.w	#8,d0
	move.w	d0,-1(a6)
	moveq	#0,d0
	move.w	($64,a2),d0
	ror.w	#8,d0
	lea	(a2,d0.l),a1
	move.b	($68,a2),d6
	OBSKIP	.skip
.l:	move.l	(a0)+,d0		; dy dx t0 t1
	swap	d0
	move.b	d0,d2
	ext.w	d2
	add.w	d4,d2			; x
	rol.w	#8,d0
	add.b	d5,d0			; y
	lsl.w	#8,d2			; X = x bit 8
	move.b	d0,d2
	move.w	d2,d0
	swap	d0			; x y t0 t1
	move.l	d0,(a1)+
	roxr.b	#1,d6
	roxr.b	#1,d6
	bcc.s	.full
.n:	dbra	d7,.l
.end:	move.b	d6,($68,a2)
	move.l	a1,d7
	sub.l	a2,d7
	ror.w	#8,d7
	move.w	d7,($64,a2)
	ror.w	#8,d0			; A = the last tile word
	move.l	a0,d2			; Y = behind the list
	sub.l	a3,d2
	addi.l	#$8000,d2
	move.b	-4(a0),d7		; C and V of the last y
	add.b	d5,d7
	svs	rt_vf
	tst.w	d1			; PLX
	addq.l	#8,sp
	rts
.full:	OBFLUSH
	bra.s	.n
	ifne	S2_LIVE
.skip:	OBPAST
	move.w	-2(a0),d0
	bra.s	.end
	endif

; $02B2B2: a list with size bit 0, each entry through JSL $02B2CF.
rt_native_oblist0:
	OBGUARD
	lea	(-$8000,a3,d2.l),a0
	moveq	#0,d6
	move.b	2(a0),d6
	beq	ob_decline
	moveq	#0,d4
	move.w	(a0),d4
	ror.w	#8,d4
	cmpi.w	#$fc00,d4
	bge	ob_decline
	lea	(-$8000,a3,d4.l),a0
	move.w	d6,d7
	subq.w	#1,d7
	clr.w	($90,a2)
	move.w	($6,a2,d1.l),d4
	ror.w	#8,d4
	lsr.w	#7,d4
	move.b	($9,a2,d1.l),d5
	move.b	#$02,(a6)		; JSL's return address, then PHX
	move.w	#$c1b2,-2(a6)
	move.w	d1,d0
	ror.w	#8,d0
	move.w	d0,-4(a6)
	moveq	#0,d0
	move.w	($64,a2),d0
	ror.w	#8,d0
	lea	(a2,d0.l),a1
	move.b	($68,a2),d6
	OBSKIP	.skip
.l:	move.l	(a0)+,d0
	swap	d0
	move.b	d0,d2
	ext.w	d2
	add.w	d4,d2
	rol.w	#8,d0
	add.b	d5,d0
	lsl.w	#8,d2
	move.b	d0,d2
	move.w	d2,d0
	swap	d0
	move.l	d0,(a1)+
	roxr.b	#1,d6
	lsr.b	#1,d6			; CLC, ROR
	bcc.s	.full
.n:	dbra	d7,.l
.end:	move.b	d6,($68,a2)
	move.l	a1,d7
	sub.l	a2,d7
	ror.w	#8,d7
	move.w	d7,($64,a2)
	ror.w	#8,d0
	move.l	a0,d2
	sub.l	a3,d2
	addi.l	#$8000,d2
	move.b	-4(a0),d7
	add.b	d5,d7
	svs	rt_vf
	move.w	($90,a2),d7		; DEC $90 to 0: Z
	addq.l	#8,sp
	rts
.full:	OBFLUSH
	bra.s	.n
	ifne	S2_LIVE
.skip:	OBPAST
	move.w	-2(a0),d0
	bra.s	.end
	endif

; $02B034: a list with $92 added to the tile word; position from the object.
rt_native_oblistt:
	OBGUARD
	lea	(-$8000,a3,d2.l),a0
	moveq	#0,d6
	move.b	2(a0),d6
	beq	ob_decline
	moveq	#0,d4
	move.w	(a0),d4
	ror.w	#8,d4
	cmpi.w	#$fc00,d4
	bge	ob_decline
	lea	(-$8000,a3,d4.l),a0
	move.w	d6,d7
	subq.w	#1,d7
	clr.w	($90,a2)
	move.w	($6,a2,d1.l),d4
	ror.w	#8,d4
	lsr.w	#7,d4
	move.b	($9,a2,d1.l),d5
	move.w	d1,d0
	ror.w	#8,d0
	move.w	d0,-1(a6)
	moveq	#0,d0
	move.w	($64,a2),d0
	ror.w	#8,d0
	lea	(a2,d0.l),a1
	move.b	($68,a2),d6
	swap	d5			; $92 in d5's upper word
	move.w	($92,a2),d5
	ror.w	#8,d5
	swap	d5
	OBSKIP	.skip
.l:	move.b	(a0)+,d0
	add.b	d5,d0			; y
	move.b	(a0)+,d2
	ext.w	d2
	add.w	d4,d2
	lsl.w	#8,d2
	move.b	d0,d2
	move.w	d2,(a1)+
	roxr.b	#1,d6
	roxr.b	#1,d6
	bcc.s	.full
.t:	swap	d5
	move.w	(a0)+,d0
	ror.w	#8,d0
	add.w	d5,d0
	ror.w	#8,d0
	move.w	d0,(a1)+
	swap	d5
	dbra	d7,.l
.end:	move.b	d6,($68,a2)
	move.l	a1,d7
	sub.l	a2,d7
	ror.w	#8,d7
	move.w	d7,($64,a2)
	move.l	a0,d2
	sub.l	a3,d2
	addi.l	#$8000,d2
	swap	d5			; C and V of the last tile's ADC
	move.w	-2(a0),d0
	ror.w	#8,d0
	add.w	d5,d0
	svs	rt_vf
	move.w	($90,a2),d7
	addq.l	#8,sp
	rts
.full:	OBFLUSH
	bra.s	.t
	ifne	S2_LIVE
.skip:	OBPAST
	bra.s	.end
	endif

; One sprite. d4 = the entry's address in the bank, d2 = Y at the end.
; OBONE size (1: the bit stays 1, 0: CLC), tile offset $92 (1) or none (0).
OBONE	macro
	lea	(-$8000,a3,d4.l),a0
	OBSKIP	.skip\@
	move.w	($6,a2,d1.l),d4
	ror.w	#8,d4
	lsr.w	#7,d4
	move.b	1(a0),d5
	ext.w	d5
	add.w	d5,d4			; x
	move.b	($68,a2),d6
	lsl.w	#8,d4
	roxr.b	#1,d6
	ifne	\1
	roxr.b	#1,d6
	else
	lsr.b	#1,d6
	endif
	bcs.s	.k\@
	move.l	d2,d7
	OBFLUSH
	move.l	d7,d2
.k\@:	move.b	d6,($68,a2)
	move.w	d1,d0			; PHX
	ror.w	#8,d0
	move.w	d0,-1(a6)
	moveq	#0,d0
	move.w	($64,a2),d0
	ror.w	#8,d0
	lea	(a2,d0.l),a1
	addq.w	#4,d0
	ror.w	#8,d0
	move.w	d0,($64,a2)
	move.b	(a0),d4
	add.b	($9,a2,d1.l),d4		; y
	ifne	\2
	move.w	d4,(a1)+
	move.w	2(a0),d0
	ror.w	#8,d0
	move.w	($92,a2),d5
	ror.w	#8,d5
	add.w	d5,d0
	svs	rt_vf
	move.w	d0,d5
	ror.w	#8,d5
	move.w	d5,(a1)
	else
	svs	rt_vf
	move.w	d4,(a1)+
	move.w	2(a0),d0
	move.w	d0,(a1)
	ror.w	#8,d0
	endif
	tst.w	d1
	addq.l	#8,sp
	rts
	ifne	S2_LIVE
.skip\@:
	move.w	($64,a2),d0
	ror.w	#8,d0
	addq.w	#4,d0
	ror.w	#8,d0
	move.w	d0,($64,a2)
	move.b	(a0),d4
	add.b	($9,a2,d1.l),d4
	svs	rt_vf
	move.w	2(a0),d0
	ror.w	#8,d0
	ifne	\2
	move.w	($92,a2),d5
	ror.w	#8,d5
	add.w	d5,d0
	svs	rt_vf
	endif
	tst.w	d1
	addq.l	#8,sp
	rts
	endif
	endm

; Y = the word at Y first (LDA $0000,Y : TAY).
OBDEREF	macro
	OBGUARD
	moveq	#0,d4
	move.w	(-$8000,a3,d2.l),d4
	ror.w	#8,d4
	cmpi.w	#$ff00,d4
	bge	ob_decline
	move.l	d4,d2
	endm
OBPLAIN	macro
	OBGUARD
	move.l	d2,d4
	endm

rt_native_obone0:			; $02B2CB
	OBDEREF
	OBONE	0,0
rt_native_obone0p:			; $02B2CF
	OBPLAIN
	OBONE	0,0
rt_native_obone1:			; $02B19B
	OBDEREF
	OBONE	1,0
rt_native_obonet1:			; $02B08B
	OBPLAIN
	OBONE	1,1
rt_native_obonet0:			; $02B232
	OBPLAIN
	OBONE	0,1

; $02B0CA (16x16, centre - 8) and $02B272/$02B276 (8x8, centre - 4): one
; sprite centred on the object. The SBCs take the carry as they find it: the
; caller's for x, and for y the bit that fell out of $68 - clear when the
; byte was just flushed, which puts that sprite a line higher.
rt_native_obmid1:
	OBGUARD
	moveq	#0,d4
	move.w	(-$8000,a3,d2.l),d4
	ror.w	#8,d4
	cmpi.w	#$ff00,d4
	bge	ob_decline
	move.l	d4,d2
	lea	(-$8000,a3,d2.l),a0
	move.w	($6,a2,d1.l),d4
	ror.w	#8,d4
	roxr.b	#1,d5			; the borrow is the inverted carry
	not.b	d5
	roxl.b	#1,d5
	move.w	#$400,d5
	subx.w	d5,d4
	add.w	d4,d4			; X = x bit 8, x in the high byte
	move.b	($68,a2),d6
	roxr.b	#1,d6
	roxr.b	#1,d6
	scs	d5
	bcs.s	.k
	move.l	d2,d7
	OBFLUSH
	move.l	d7,d2
.k:	move.b	d6,($68,a2)
	move.b	($9,a2,d1.l),d4
	moveq	#8,d6
	not.b	d5			; $FF when the carry was clear
	add.b	d5,d5			; X = borrow
	subx.b	d6,d4			; y
	move.w	d1,d0
	ror.w	#8,d0
	move.w	d0,-1(a6)
	moveq	#0,d0
	move.w	($64,a2),d0
	ror.w	#8,d0
	lea	(a2,d0.l),a1
	addq.w	#4,d0
	ror.w	#8,d0
	move.w	d0,($64,a2)
	move.w	d4,(a1)+
	move.w	2(a0),d0
	ror.w	#8,d0
	move.w	($92,a2),d5
	ror.w	#8,d5
	add.w	d5,d0
	svs	rt_vf
	move.w	d0,d5
	ror.w	#8,d5
	move.w	d5,(a1)
	tst.w	d1
	addq.l	#8,sp
	rts

rt_native_obmid0:
	tst.b	7(sp)
	bne	ob_decline
	cmpi.w	#$ff00,d2
	bge	ob_decline
	moveq	#0,d4
	move.w	(-$8000,a3,d2.l),d4
	ror.w	#8,d4
	cmpi.w	#$ff00,d4
	bge	ob_decline
	move.l	d4,d2
	bra.s	ob_mid0
rt_native_obmid0p:
	OBGUARD
ob_mid0:
	lea	(-$8000,a3,d2.l),a0
	move.w	($6,a2,d1.l),d4
	ror.w	#8,d4
	roxr.b	#1,d5
	not.b	d5
	roxl.b	#1,d5
	move.w	#$200,d5
	subx.w	d5,d4
	add.w	d4,d4
	move.b	($68,a2),d6
	roxr.b	#1,d6
	lsr.b	#1,d6
	scs	d5
	bcs.s	.k
	move.l	d2,d7
	OBFLUSH
	move.l	d7,d2
.k:	move.b	d6,($68,a2)
	move.b	($9,a2,d1.l),d4
	moveq	#4,d6
	not.b	d5
	add.b	d5,d5
	subx.b	d6,d4
	svs	rt_vf			; the SBC's V and, inverted, its carry
	roxr.b	#1,d5
	not.b	d5
	move.w	d1,d0
	ror.w	#8,d0
	move.w	d0,-1(a6)
	moveq	#0,d0
	move.w	($64,a2),d0
	ror.w	#8,d0
	lea	(a2,d0.l),a1
	addq.w	#4,d0
	ror.w	#8,d0
	move.w	d0,($64,a2)
	move.w	d4,(a1)+
	move.w	2(a0),d0
	move.w	d0,(a1)
	ror.w	#8,d0
	roxl.b	#1,d5
	tst.w	d1
	addq.l	#8,sp
	rts

; ---------------------------------------------------------------------------
; $00E426: the player's shots against the enemies. Three passes:
; 1. every live shot ($1018-$12B7, 28 records of $18) as x, y at $0400 and
;    its record at $0480;
; 2. half of the enemies ($15B8-$1857, every other one, $D6 picks) against
;    all shots: a hit gives each the other's strength;
; 3. half of the enemy shots of kind 2 ($12B8-$15B7) likewise, 8 x 16.
; A hit in pass 3 starts an explosion through two more routines: then this
; declines, and the translation does the whole routine again (passes 1 and
; 2 write the same values a second time).
;
; The borrow of each comparison is the 65816's: a shot's x test starts with
; the carry the previous test left, clear after a hit; the y test always
; starts with it clear. The first test of an enemy has the carry of the SBC
; that made its top edge.
;
; Registers: d1 the shot's index, d2 its x, d3 the enemy record, d4 left
; edge, d5 top edge, d6 width (upper word: height), d7 the shots left.
rt_native_hits:
	tst.b	7(sp)
	bne	ob_decline
	btst	#22,d3			; a system bank: $0000,Y is WRAM
	bne	ob_decline
	movem.l	d0-d3/a2-a4,-(sp)
	move.w	ccr,-(sp)
	lea	($1018,a2),a0
	lea	($400,a2),a1
	moveq	#28-1,d7
	move.w	#$1018,d1
.p1:	tst.w	2(a0)
	beq.s	.p1n
	move.b	9(a0),d0
	lsl.w	#8,d0
	move.b	7(a0),d0
	ror.w	#8,d0			; x, y
	move.w	d1,d2
	ror.w	#8,d2
	move.w	d2,$80(a1)
	move.w	d0,(a1)+
.p1n:	lea	$18(a0),a0
	addi.w	#$18,d1
	dbra	d7,.p1
	move.l	a1,d0
	sub.l	a2,d0
	move.w	d0,d2			; Y behind the list
	subi.w	#$400,d0
	lsr.w	#1,d0			; shots
	bne.s	.some
	; none: A = 0, X = $12B8, Y = $0400, C clear, Z set
	move.w	(sp)+,d7
	movem.l	(sp)+,d0-d3/a2-a4
	clr.w	d0
	move.l	#$12b8,d1
	move.l	#$400,d2
	sf	rt_vf
	move.w	#4,ccr
	addq.l	#8,sp
	rts
.some:	move.w	d2,-(sp)		; Y so far (d2 of the exit)
	move.w	d0,d7
	ror.w	#8,d7
	move.w	d7,($90,a2)
	move.w	d0,-(sp)		; the count at (sp), Y at 2(sp)
	move.w	#$15b8,d3
	btst	#0,($d6,a2)
	bne.s	.p2
	move.w	#$15d0,d3
.p2:	lea	(a2,d3.w),a4
	tst.w	2(a4)
	beq	.p2n
	move.w	d3,2(sp)
	moveq	#0,d6
	move.b	3(a4),d6		; height / 2
	move.b	7(a4),d4
	move.b	2(a4),d0		; width / 2: ASL's carry is its top bit
	move.b	d0,d2
	not.b	d2
	add.b	d2,d2			; X = the borrow
	move.b	d0,d2
	subx.b	d2,d4
	add.b	d0,d0
	move.b	d4,($94,a2)
	move.b	d0,($95,a2)
	move.b	9(a4),d5
	move.b	d6,d2
	not.b	d2
	add.b	d2,d2
	move.b	d6,d2
	subx.b	d2,d5
	scs	d2			; the first test's borrow
	add.b	d6,d6
	move.b	d5,($96,a2)
	move.b	d6,($97,a2)
	swap	d6			; height above, width below
	move.b	d0,d6
	lea	($400,a2),a0
	move.w	(sp),d7
	subq.w	#1,d7
	add.b	d2,d2			; X = that borrow
	move.b	(a0),d1
	subx.b	d4,d1
	bra.s	.t2
.l2:	move.b	(a0),d1
	sub.b	d4,d1
.t2:	cmp.b	d6,d1
	bcc.s	.n2
	move.b	1(a0),d1
	sub.b	d5,d1
	subq.b	#1,d1
	swap	d6
	cmp.b	d6,d1
	bcs.s	.hit2
	swap	d6
.n2:	addq.l	#2,a0
	dbra	d7,.l2
.e2:	clr.b	($92,a2)
.p2n:	addi.w	#$30,d3
	cmpi.w	#$1858,d3
	bcs	.p2
	bra.s	.p3s
.hit2:	swap	d6
	moveq	#0,d1
	move.w	$80(a0),d1
	ror.w	#8,d1
	lea	(a2,d1.l),a1		; the shot
	move.b	4(a4),5(a1)
	move.b	4(a1),5(a4)
	move.l	a0,d1			; PHX
	sub.l	a2,d1
	ror.w	#8,d1
	move.w	d1,-1(a6)
	addq.l	#2,a0
	dbra	d7,.b2
	bra.s	.e2
.b2:	move.b	(a0),d1			; after a hit the carry is clear
	sub.b	d4,d1
	subq.b	#1,d1
	bra.s	.t2

.p3s:	move.w	#$12b8,d3
	moveq	#0,d2			; the first record's borrow: $D6's bit 0, inverted
	btst	#0,($d6,a2)
	bne.s	.p3
	move.w	#$12d0,d3
	moveq	#-1,d2
.p3:	lea	(a2,d3.w),a4
	cmpi.w	#$0200,2(a4)
	bne.s	.p3n
	move.w	d3,2(sp)
	move.b	7(a4),d4
	moveq	#4,d1
	add.b	d2,d2
	subx.b	d1,d4
	move.b	9(a4),d5
	moveq	#8,d1
	subx.b	d1,d5
	scs	d2
	move.b	d4,($94,a2)
	move.b	#$08,($95,a2)
	move.b	d5,($96,a2)
	move.b	#$10,($97,a2)
	lea	($400,a2),a0
	move.w	(sp),d7
	subq.w	#1,d7
	add.b	d2,d2
	move.b	(a0),d1
	subx.b	d4,d1
	bra.s	.t3
.l3:	move.b	(a0),d1
	sub.b	d4,d1
.t3:	cmpi.b	#$08,d1
	bcc.s	.n3
	move.b	1(a0),d1
	sub.b	d5,d1
	subq.b	#1,d1
	cmpi.b	#$10,d1
	bcs.s	.hit3
.n3:	addq.l	#2,a0
	dbra	d7,.l3
	clr.b	($98,a2)
.p3n:	moveq	#-1,d2			; CMP #$15B8 was below: carry clear
	addi.w	#$30,d3
	cmpi.w	#$15b8,d3
	bcs.s	.p3
	addq.l	#2,sp			; the count
	moveq	#0,d5
	move.w	(sp)+,d5		; Y
	moveq	#0,d4
	move.w	d3,d4
	move.w	(sp)+,d7
	movem.l	(sp)+,d0-d3/a2-a4
	move.w	d4,d0
	move.l	d4,d1
	move.l	d5,d2
	sf	rt_vf
	move.w	#$10,d7			; C set; Z when X = $15B8
	cmpi.w	#$15b8,d4
	bne.s	.z
	moveq	#$14,d7
.z:	move.w	d7,ccr
	addq.l	#8,sp
	rts
.hit3:	addq.l	#4,sp			; the translation starts over
	move.w	(sp)+,d7
	movem.l	(sp)+,d0-d3/a2-a4
	move.w	d7,ccr
	DECLINE

; ---------------------------------------------------------------------------
; Natives in the middle of a routine (natives.txt: "$BBAAAA > EXITS name"):
; reached with M = X = D = 0 by
;
;	lea	<exits>,a0		; dc.l: the translation at each exit
;	jmp	rt_mid_<name>
;
; and left through one of the exits with the registers the code there reads.

	xdef	rt_native_upload
; $009695, every V-blank: the OAM shadow ($1A00, $1D80) and the palette ($2200)
; to the picture unit, by DMA channel 0.  s2_hidden: nobody will see this tick, the
; next one brings them again.  rt_cg_new is set when a colour is another.
rt_native_upload:
	tst.b	7(sp)
	bne	ob_decline
	btst	#22,d3			; a system bank: the registers
	bne	ob_decline
	ifne	S2_LIVE
	tst.b	s2_hidden
	bne	.regs
	endif
	lea	$1a00(a5),a0
	lea	rt_oam,a1
	moveq	#128/8-1,d7
.o:	rept	8
	move.l	(a0)+,(a1)+
	endr
	dbra	d7,.o
	lea	$1d80(a5),a0
	rept	8
	move.l	(a0)+,(a1)+
	endr
	lea	$2200(a5),a0
	lea	rt_cgram,a1
	move.l	#$ff7fff7f,d6
	moveq	#128-1,d7
.c:	move.l	(a0)+,d5
	and.l	d6,d5
	cmp.l	(a1)+,d5
	bne.s	.new
.n:	dbra	d7,.c
.regs:	move.w	#$220,rt_oamadd
	move.w	#$200,rt_cgadd
	sf	rt_cgflip
	clr.w	rt_io+$102
	clr.b	rt_io+$121
	lea	rt_io+$2300,a0
	move.l	#$00220024,(a0)+
	move.b	#$7e,(a0)+
	clr.b	(a0)+
	clr.b	(a0)+
	move.w	#$0201,d0		; A, N and Z; the carry (X) is as it was
	addq.l	#8,sp
	rts
.new:	move.l	d5,-4(a1)
	st	rt_cg_new
	bra.s	.n

	xdef	rt_mid_objs,rt_mid_shots,rt_mid_parts,rt_mid_vqueue,rt_native_gather

EXIT	macro				; number: go on in the translation
	movea.l	(\1*4,a0),a0
	jmp	(a0)
	endm

; The ends of the object loops, $02BE81 (24-byte objects up to $1858, number
; less $10, handlers from $04B050) and $02C4F1 (up to $15B8, $04B2C9): the
; next object in use, and its handler with the pointer at $00-$02, A its upper
; word, Y = X and the carry clear. Exits: the loop's RTL, the loop's head
; (for a number past the table kept here).
OBJLOOP	macro				; name, end, first number, ROM offset of the pointers
rt_mid_\1:
	moveq	#24,d6
	move.w	#\2,d7
.n\@:	add.w	d6,d1
	cmp.w	d7,d1
	beq.s	.end\@
	move.w	(0,a2,d1.l),d0
	beq.s	.n\@
	ror.w	#8,d0
	subi.w	#\3,d0
	bcs.s	.n\@
	cmpi.w	#$100,d0
	bcc.s	.gen\@
	lea	(\1_at,d0.w*4),a1
	move.w	d0,d7
	add.w	d0,d0
	add.w	d7,d0			; clears the carry
	lea	(smkx_rom+\4,d0.w),a0
	move.w	(a0)+,(a2)
	move.b	(a0),2(a2)
	move.w	-1(a0),d0
	ror.w	#8,d0
	move.l	(a1),d6
	beq.s	.new\@
	movea.l	d6,a0
	move.w	d1,d2			; N and Z of X
	jmp	(a0)
.new\@:	moveq	#0,d6			; the first time: ask, and remember
	move.b	2(a2),d6
	swap	d6
	move.w	(a2),d6
	ror.w	#8,d6
	movea.l	d6,a0
	move.w	#0,d6
	move.l	a1,-(sp)
	jsr	rt_dispatch
	movea.l	(sp)+,a1
	move.l	a0,(a1)
	move.w	d1,d2
	jmp	(a0)
.end\@:	move.w	d1,d0
	ori	#$10,ccr		; CMP: equal
	EXIT	0
.gen\@:	EXIT	1
	endm

	OBJLOOP	objs,$1858,$10,$23050
	OBJLOOP	shots,$15b8,0,$232c9

; $029B3C, the end of the enemies' loop (48 bytes each, up to $12B8), with the
; look at the map cell an enemy stands on ($029954-$029B13): $B8/$B9 the
; scroll, the map at $7E4000, the cells' kinds at $7EFC00. Kind 0 goes on to
; the handler: ($00) = $029B16[number - 4]. Exits: the loop is over, the
; loop's head (every case not done here).
rt_mid_parts:
	moveq	#48,d6
	move.w	#$12b8,d7
.n:	add.w	d6,d1
	cmp.w	d7,d1
	bcc	.end
	move.w	(0,a2,d1.l),d0
	beq.s	.n
	ror.w	#8,d0
	subq.w	#4,d0
	cmpi.w	#32,d0
	bcc	.gen
	tst.w	(2,a2,d1.l)
	beq.s	.go
	cmpi.w	#$9500,($600,a4)
	beq	.gen
	moveq	#0,d7
	move.b	(9,a2,d1.l),d7
	lsr.b	#1,d7
	add.b	($b9,a2),d7
	lsr.b	#2,d7
	lsl.w	#8,d7
	move.b	(7,a2,d1.l),d7
	bmi.s	.go			; left of the screen
	add.b	($b8,a2),d7
	andi.b	#$fc,d7
	lsr.w	#1,d7
	move.w	d7,d6
	ror.w	#8,d6
	move.w	(smkx_wram+$4000,d7.l),d7
	ror.w	#8,d7
	andi.w	#$3ff,d7
	tst.b	(smkx_wram+$fc00,d7.l)
	bne.s	.gen
	move.w	d6,($90,a2)
.go:	move.w	(smkx_rom+$11b16,d0.w*2),(a2)
	move.l	(parts_at,d0.w*4),d6
	beq.s	.new
	movea.l	d6,a0
	move.w	(a2),d0
	ror.w	#8,d0
	tst.w	d1
	andi	#$ef,ccr
	jmp	(a0)
.new:	lea	(parts_at,d0.w*4),a1
	move.w	(a2),d0
	ror.w	#8,d0
	moveq	#2,d6
	swap	d6
	move.w	d0,d6
	movea.l	d6,a0
	move.w	#0,d6
	move.l	a1,-(sp)
	jsr	rt_dispatch
	movea.l	(sp)+,a1
	move.l	a0,(a1)
	tst.w	d1
	andi	#$ef,ccr
	jmp	(a0)
.end:	move.w	d1,d0
	ori	#$10,ccr		; CMP: not below
	EXIT	0
.gen:	EXIT	1

; $00C549: a column of 32 map words, $80 apart from $7E4000 + Y, to ($3C) in
; bank $7E; ($3C) and X = A behind it, the data bank 1.
rt_native_gather:
	tst.b	7(sp)
	bne	.no
	moveq	#0,d1
	move.w	($3c,a2),d1
	ror.w	#8,d1
	lea	(smkx_wram+$4000,d2.l),a0
	lea	(smkx_wram,d1.l),a1
	move.w	#$80,d5
	moveq	#7,d6
.l:	move.w	(a0),(a1)+
	adda.w	d5,a0
	move.w	(a0),(a1)+
	adda.w	d5,a0
	move.w	(a0),(a1)+
	adda.w	d5,a0
	move.w	(a0),(a1)+
	adda.w	d5,a0
	dbra	d6,.l
	moveq	#1,d7
	move.b	d7,rt_dbr
	move.l	d7,d3
	swap	d3
	movea.l	(rt_lotab,d7.w*4),a4
	movea.l	(rt_hitab,d7.w*4),a3
	moveq	#$40,d0
	add.w	d1,d0
	ror.w	#8,d0
	move.w	d0,($3c,a2)
	ror.w	#8,d0
	move.w	d0,d1
	addq.l	#8,sp
	rts
.no:	DECLINE

; $00ABE0, the V-blank's uploads: eleven bytes an entry from X to ($3A) in bank
; $7E: VMAIN, a kind, $43x0 and $43x1, the VRAM word, the source, the bytes.
; Words in a row and columns of a 32-wide map are copied here (compared and
; marked as rt_dma does it); the rest is the translation's. Exits: the queue
; is empty, one entry by the translated loop.
	ifeq	SMKX_S2
rt_mid_vqueue:
	move.w	($3a,a2),d6
	ror.w	#8,d6
	cmp.w	d6,d1
	bcs.s	.gen
	EXIT	0
.gen:	EXIT	1
	else
rt_mid_vqueue:
	movem.l	d2-d3/a0/a2-a4,-(sp)
	moveq	#0,d3			; the last entry done here
.e:	move.w	($3a,a2),d0
	ror.w	#8,d0
	cmp.w	d0,d1
	bcc	.end
	lea	(smkx_wram,d1.l),a4
	cmpi.b	#$80,(a4)
	bcs	.gen
	cmpi.b	#$81,(a4)
	bhi	.gen
	tst.b	1(a4)
	bne	.gen
	cmpi.w	#$0118,2(a4)
	bne	.gen
	moveq	#0,d5
	move.w	9(a4),d5
	ror.w	#8,d5
	beq	.gen
	btst	#0,d5
	bne	.gen
	moveq	#0,d6
	move.b	8(a4),d6
	swap	d6
	move.w	6(a4),d6
	ror.w	#8,d6
	move.w	d6,d4
	add.w	d5,d4
	bcs	.gen			; over the end of its bank
	movea.l	d6,a0
	bsr	rt_resolve
	move.l	a1,d7
	beq	.gen			; no memory
	movea.l	a1,a3
	moveq	#0,d4
	move.w	4(a4),d4
	ror.w	#8,d4
	andi.w	#$7fff,d4
	move.l	a4,-(sp)
	lsr.l	#1,d5			; words
	cmpi.b	#$81,(a4)
	beq.s	.col
	move.w	d4,d6
	or.w	d5,d6
	andi.w	#15,d6
	bne.s	.word
	move.w	d4,d6
	add.w	d5,d6
	bmi.s	.word			; to the very end or over it: word by word
	bsr	rt_vt_tiles
	bra.s	.done
.word:	moveq	#1,d2
	bra.s	.step
.col:	moveq	#32,d2
.step:	move.l	d5,d7
	subq.l	#1,d7
	lea	rt_vram,a4
	bsr	rt_vt_step
.done:	move.l	(sp)+,d3
	move.w	d4,rt_vmadd
	addi.w	#11,d1
	bra	.e
.end:	bsr.s	.shadow
	movem.l	(sp)+,d2-d3/a0/a2-a4
	EXIT	0
.gen:	bsr.s	.shadow
	movem.l	(sp)+,d2-d3/a0/a2-a4
	EXIT	1
; The registers as the last entry done here leaves them.
.shadow:
	tst.l	d3
	beq.s	.none
	movea.l	d3,a4
	moveq	#1,d2
	move.b	(a4),rt_io+$115
	lea	rt_io+$2300,a1
	cmpi.b	#$81,(a4)
	bne.s	.s1
	moveq	#32,d2
.s1:	move.w	d2,rt_vminc
	st	rt_vminc_high
	move.w	2(a4),(a1)
	move.w	6(a4),d0
	ror.w	#8,d0
	move.w	9(a4),d2
	ror.w	#8,d2
	add.w	d2,d0
	ror.w	#8,d0
	move.w	d0,2(a1)
	move.b	8(a4),4(a1)
	clr.w	5(a1)
.none:	rts
	endif

; Loading a piece of music, in the main loop: these three with an 8-bit accumulator
; ("name:m8").  What they leave in A, X and Y nobody reads.
	xdef	rt_mid_munpack,rt_mid_msend,rt_mid_mraw
	xref	axl_music_unpack,smkx_apu_upload

; a1 = the bytes at ($00) in the bank $02, if they do not leave it before byte d7.w, else 0.
; Changes d6-d7.
mus_src:
	moveq	#0,d6
	move.w	(a2),d6
	ror.w	#8,d6
	add.w	d6,d7
	bcs.s	.no
	swap	d6
	move.b	2(a2),d6
	swap	d6
	move.l	a0,-(sp)
	movea.l	d6,a0
	bsr	rt_resolve
	movea.l	(sp)+,a0
	rts
.no:	suba.l	a1,a1
	rts

; $0086D7: exits: the end of the data ($10 is cleared), the end of the piece, not done here (after LDA $14)
rt_mid_munpack:
	cmpi.b	#$7e,5(a2)
	bne.s	.gen
	move.w	8(a2),d7
	ror.w	#8,d7
	bsr	mus_src
	move.l	a1,d7
	beq.s	.gen
	moveq	#0,d7
	move.w	3(a2),d7
	ror.w	#8,d7
	add.l	a5,d7
	movem.l	d0-d2/a0,-(sp)
	move.l	d7,-(sp)
	move.l	a1,-(sp)
	move.l	a2,-(sp)
	jsr	axl_music_unpack
	lea	12(sp),sp
	move.l	d0,d7
	movem.l	(sp)+,d0-d2/a0
	tst.l	d7
	bne.s	.stop
	EXIT	0
.stop:	EXIT	1
.gen:	move.b	$14(a2),d0
	EXIT	2

; $008616: the bytes Y to $0C of the ring at ($03).  Exits: all gone, not done here (after LDA [$03],Y)
rt_mid_msend:
	cmpi.b	#$7e,5(a2)
	bne.s	.gen
	moveq	#0,d6
	move.w	3(a2),d6
	ror.w	#8,d6
	movea.l	d6,a1
	adda.l	a5,a1
	move.w	$0c(a2),d7
	ror.w	#8,d7
	bsr	mus_send
	bne.s	.gen
	EXIT	0
.gen:	move.l	d3,-(sp)
	moveq	#0,d6
	move.b	5(a2),d6
	bsr	mus_byte
	move.l	(sp)+,d3
	EXIT	1

; $00857D: the bytes Y to $06 at ($00).  Exits as above
rt_mid_mraw:
	move.w	6(a2),d7
	ror.w	#8,d7
	bsr	mus_src
	move.l	a1,d7
	beq.s	.gen
	move.w	6(a2),d7
	ror.w	#8,d7
	bsr	mus_send
	bne.s	.gen
	EXIT	0
.gen:	move.l	d3,-(sp)
	moveq	#0,d6
	move.b	2(a2),d6
	bsr	mus_byte0
	move.l	(sp)+,d3
	EXIT	1

; Sends a1[Y] to a1[d7.w - 1]; $20 counts them.  Not equal: not all of them went.
mus_send:
	moveq	#0,d6
	move.w	d2,d6
	sub.w	d6,d7
	beq.s	.none
	andi.l	#$ffff,d7
	adda.l	d6,a1
	move.w	$20(a2),d6
	ror.w	#8,d6
	movem.l	d0-d2/a0,-(sp)
	move.l	d7,-(sp)
	move.l	d6,-(sp)
	move.l	d7,-(sp)
	move.l	a1,-(sp)
	jsr	smkx_apu_upload
	lea	12(sp),sp
	move.l	d0,d6
	move.l	(sp)+,d7
	movem.l	(sp)+,d0-d2/a0
	add.w	d6,d2
	move.w	$20(a2),d5
	ror.w	#8,d5
	add.w	d6,d5
	ror.w	#8,d5
	move.w	d5,$20(a2)
	cmp.l	d6,d7
	rts
.none:	moveq	#1,d7
	rts

; A = the byte at Y of the pointer at $03 (mus_byte0: $00) in bank d6
mus_byte:
	move.w	3(a2),d7
	bra.s	mus_b
mus_byte0:
	move.w	(a2),d7
mus_b:	ror.w	#8,d7
	andi.l	#$ffff,d7
	swap	d6
	clr.w	d6
	add.l	d7,d6
	moveq	#0,d7
	move.w	d2,d7
	add.l	d7,d6
	move.l	a0,-(sp)
	movea.l	d6,a0
	bsr	rt_resolve
	move.l	a1,d7
	beq.s	.io
	move.b	(a1),d0
.io:	movea.l	(sp)+,a0
	rts

	section	bss,bss
	even
objs_at:	ds.l	256		; handlers met so far, by object number
shots_at:	ds.l	256
parts_at:	ds.l	32
	section	text,code
	section	bss,bss
	xdef	rt_cg_new
rt_cg_new:	ds.b	1		; CGRAM has changed (src/s2_glue.c clears it)
s2_noob:	ds.b	1		; this tick's sprites will not be seen
s2_hidden:	ds.b	1		; nor will its picture
	even
	section	text,code
