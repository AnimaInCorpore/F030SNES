; Pieces of the game written for what they do, instead of instruction by
; instruction (included by smkx_rt.s; tools/smkx/natives.txt lists the
; places). The translation comes here with
;
;	lea	.orig(pc),a0
;	jmp	rt_nat_<name>
;	dc.l	<the exit's address, or 0>
; .orig:
;
; A routine that takes the case leaves every effect the 65816 code has:
; WRAM, A, X, Y, C, V, and N and Z where the exit is an RTS. It goes on at
; the exit (NATEXIT) or by the script jump (NATSCRIPT). One that declines
; (NATNO) has changed nothing but d4-d7/a0-a1, which are free between two
; translated instructions; the translated code then runs.
;
; Registers as in the translation: d0.w = A, d1.l = X, d2.l = Y, d3 the data
; bank << 16, a3 = bank:$8000, a4 = bank:$0000, a5 = WRAM (and the direct
; page), a6 = S; the carry is X, V is rt_vf. Words in WRAM and ROM are
; little-endian.

NATEXIT	macro				; a0 = .orig; leaves the CCR alone
	movea.l	-4(a0),a0
	jmp	(a0)
	endm

; X = Y + 2, JMP ($0000,X). Leaves the carry alone.
NATSCRIPT	macro
	movea.l	d2,a1
	addq.w	#2,a1
	move.w	a1,d1
	jmp	([rt_script80,d1.l*4])
	endm

LOADW	macro				; \2.w = the word at \1
	move.w	\1,\2
	ror.w	#8,\2
	endm

	ifd	DSP1N_WORDS
	xdef	rt_nat_projground,rt_nat_projobject,rt_nat_viewobject,rt_nat_viewobject2
	xdef	rt_nat_viewground,rt_nat_viewground2

; An object's position to the DSP-1's command $06, and the command's work.
; X = the script's place, $B4 = the object: $16-$19 and $1A-$1D its place on
; the track (16.16, sent as the upper word of it * 4), $1F its height * 64.
; $00 keeps the second value's lower word.
PROJECT	macro				; \1: 1 = with the height
	cmpi.w	#$0300,dsp1n_mode	; the DSP waits for a command?
	bne	nat_no
	move.l	d1,d2
	moveq	#0,d1
	LOADW	($B4,a5),d1
	lea	(a5,d1.l),a1
	LOADW	$18(a1),d0
	swap	d0
	LOADW	$16(a1),d0
	lsl.l	#2,d0
	swap	d0
	move.w	d0,dsp1n_in
	LOADW	$1c(a1),d6
	swap	d6
	LOADW	$1a(a1),d6
	lsl.l	#2,d6			; (X = the last bit out, as the last ROL)
	ror.w	#8,d6
	move.w	d6,($0,a5)
	swap	d6
	move.w	d6,dsp1n_in+2
	ifne	\1
	LOADW	$1f(a1),d0
	lsr.w	#6,d0
	addi.w	#$fe00,d0
	eori.w	#$fe00,d0
	else
	move.w	#0,d0
	endif
	move.w	d0,dsp1n_in+4
	move.w	#0,($1a,a5)
	bra	nat_project
	endm

rt_nat_projobject:
	PROJECT	1
rt_nat_projground:
	PROJECT	0

; No VBL meanwhile: it runs the translated NMI and IRQs on the interrupted
; registers (as in dsp1n_run).
nat_project:
	move.w	sr,-(sp)		; X = the carry
	move.w	#$2400,sr
	movem.l	d0/d2-d3/a2,-(sp)
	bsr	dsp1n_project
	tst.w	d0
	bne.s	.c
	addq.l	#7,rt_dspwrites		; the command and three words
	addq.l	#1,dsp1n_runs
	lea	dsp1n_out,a1
	move.l	a1,dsp1n_st
	addq.l	#6,a1
	move.l	a1,dsp1n_st+4
	move.w	#6,dsp1n_cmd
	move.w	#$0200,dsp1n_mode	; the first result is ready
.go:	movem.l	(sp)+,d0/d2-d3/a2
	moveq	#0,d1
	move.w	(sp)+,sr
	NATSCRIPT
.c:	sf	dsp1n_late		; (C writes all of it)
	move.w	#6,dsp1n_cmd		; not for the 68030 code: C, by the usual way
	move.l	#dsp1n_in+6,dsp1n_st+4
	bsr	dsp1n_run
	bra.s	.go

nat_no:	jmp	(a0)

; The results of command $06 are due, all of them?
RESULTS	macro
	cmpi.w	#$0200,dsp1n_mode
	bne	nat_no
	cmpi.w	#6,dsp1n_cmd
	bne	nat_no
	cmpi.l	#dsp1n_out,dsp1n_st
	bne	nat_no
	move.w	#$0300,dsp1n_mode
	endm

STOREW	macro				; \1.w to the places \2, \3 (and \4); \1 is lost
	ror.w	#8,\1
	move.w	\1,\2
	move.w	\1,\3
	ifnc	'\4',''
	move.w	\1,\4
	endif
	endm

; An object's place in the view from the command's results: across ($1C),
; mirrored where the view is ($C8, $CA bit 15); down ($1E) with the view's
; line ($98, $9A); the size ($18). d0 = across, d6 = down (with its V and
; carry), d7 = the size, X = the object, a1 = its host address.
PLACE	macro				; \1 = mirror flag, \2 = line, \3 = across, \4, \5 = down, \6 = size
	move.w	dsp1n_out,d0
	tst.b	(\1+1,a5)
	bpl.s	.n\@
	not.w	d0
	subi.w	#$7f,d0
	bra.s	.m\@
.n\@:	subi.w	#$80,d0
.m\@:	move.w	d0,d7
	STOREW	d7,($1c,a5),\3(a1)
	LOADW	(\2,a5),d6
	addi.w	#$ff00,d6		; both additions' carries count
	move.w	dsp1n_out+2,d7
	addx.w	d7,d6
	svs	rt_vf
	move.w	d6,d7			; (MOVE leaves X)
	STOREW	d7,($1e,a5),\4(a1),\5(a1)
	move.w	dsp1n_out+4,d7
	move.w	d7,d4
	STOREW	d4,($18,a5),\6(a1)
	endm

rt_nat_viewobject:
	RESULTS
	move.l	d1,d2
	moveq	#0,d1
	LOADW	($B4,a5),d1
	lea	(a5,d1.l),a1
	PLACE	$C8,$98,$2c,$38,$2e,$06
	cmpi.w	#$300,d7		; too near
	bcc.s	.hide
	move.w	d6,d4			; outside the view
	addi.w	#$120,d4
	cmpi.w	#$c0,d4
	bcc.s	.down
	addi.w	#$110,d0
	svs	rt_vf
	cmpi.w	#$120,d0
	bcc.s	.across
	LOADW	($1ef8,a4),d0		; room for one more object?
	LOADW	($1efc,a4),d7
	cmp.w	d7,d0
	bcc.s	.hide
	addq.w	#1,d0			; (no carry: C = 0)
	move.w	d0,d7
	ror.w	#8,d7
	move.w	d7,($1ef8,a4)
	NATSCRIPT
.hide:	move.w	#$4001,$30(a1)
	ori	#$10,ccr
	move.w	#$140,d0
	NATEXIT
.down:	move.w	d4,d0
	addi.w	#$120,d6		; its V once more
	svs	rt_vf
	cmpi.w	#$c0,d0
	ori	#$10,ccr
	NATEXIT
.across:
	cmpi.w	#$120,d0
	ori	#$10,ccr
	NATEXIT

rt_nat_viewobject2:
	RESULTS
	move.l	d1,d2
	moveq	#0,d1
	LOADW	($B4,a5),d1
	lea	(a5,d1.l),a1
	move.w	$3a(a1),$3c(a1)
	move.w	$32(a1),$3e(a1)
	PLACE	$CA,$9a,$32,$3a,$34,$0e
	move.w	d7,d0
	cmpi.w	#$300,d0
	bcc.s	.hide
	andi	#$ef,ccr
	NATSCRIPT
.hide:	move.w	#$4001,$36(a1)
	ori	#$10,ccr
	move.w	#$140,d0
	NATEXIT

; The same for a point on the ground, without the checks.
GROUND	macro				; \1 = the view's line, \2 = across, \3 = down, \4 = size
	RESULTS
	moveq	#0,d1
	LOADW	($B4,a5),d1
	lea	(a5,d1.l),a1
	move.w	dsp1n_out,d7
	subi.w	#$70,d7
	ror.w	#8,d7
	move.w	d7,\2(a1)
	LOADW	(\1,a5),d6
	addi.w	#$fee7,d6
	move.w	dsp1n_out+2,d7
	addx.w	d7,d6
	svs	rt_vf
	ror.w	#8,d6
	move.w	d6,\3(a1)
	move.w	dsp1n_out+4,d0
	move.w	d0,d7
	ror.w	#8,d7
	move.w	d7,\4(a1)
	tst.w	d0
	NATEXIT
	endm

rt_nat_viewground:
	GROUND	$98,$2c,$2e,$06
rt_nat_viewground2:
	GROUND	$9a,$32,$34,$0e

	else				; without the native DSP-1 commands
	xdef	rt_nat_projground,rt_nat_projobject,rt_nat_viewobject,rt_nat_viewobject2
	xdef	rt_nat_viewground,rt_nat_viewground2
rt_nat_projground:
rt_nat_projobject:
rt_nat_viewobject:
rt_nat_viewobject2:
rt_nat_viewground:
rt_nat_viewground2:
nat_no:	jmp	(a0)
	endif

	xdef	rt_nat_sizestep,rt_nat_sprites4,rt_nat_sprite1,rt_nat_surface

; X = a record in ROM: +2 the pictures' list ($02), +4 the list of sizes
; ($04), falling. Y = the first entry not above $18, which stays in A.
rt_nat_sizestep:
	cmpi.w	#$ff00,d1
	bge	nat_no
	move.w	(4-$8000,a3,d1.l),d4
	moveq	#0,d7
	move.w	d4,d7
	ror.w	#8,d7
	cmpi.w	#$fe00,d7
	bge	nat_no
	lea	(-$8000,a3,d7.l),a1
	LOADW	($18,a5),d5
	moveq	#-2,d6
.next:	addq.w	#2,d6
	bmi	nat_no			; (no end in sight: as the 65816 does it)
	LOADW	(a1)+,d7
	cmp.w	d7,d5
	bcs.s	.next
	move.w	d4,($4,a5)
	move.w	(2-$8000,a3,d1.l),($2,a5)
	moveq	#0,d2
	move.w	d6,d2
	move.w	d5,d0
	cmp.w	d7,d5
	ori	#$10,ccr
	NATEXIT

; An object's four sprites. Y = four pairs down, across to add to $1E and
; $1C; $04 = the list of the four tile words, $1A flips them; $3C = the
; place in the OAM shadow; $CC + place / 16 the high table's byte, whose
; size bits are in $0B. $00 = the four ninth bits of the places across,
; which choose the byte from a table in ROM.
rt_nat_sprites4:
	cmpi.w	#$ff00,d2
	bge	nat_no
	moveq	#0,d7
	LOADW	($4,a5),d7
	cmpi.w	#$ff00,d7
	bge	nat_no
	move.l	a0,-(sp)
	lea	(-$8000,a3,d2.l),a1
	moveq	#0,d1
	LOADW	($3c,a5),d1
	lea	(a5,d1.l),a0
	move.b	($1e,a5),d6		; down: the lower byte is enough
	LOADW	($1c,a5),d0
	moveq	#0,d5
SPR4	macro				; \1 = the sprite's place
	move.b	(a1),d4
	add.b	d6,d4
	move.b	d4,\1+1(a0)
	addq.l	#2,a1
	LOADW	(a1)+,d4
	add.w	d0,d4
	move.b	d4,\1(a0)
	lsr.w	#8,d4
	lsr.w	#1,d4
	addx.w	d5,d5
	endm
	SPR4	0
	SPR4	4
	SPR4	8
	SPR4	12
	move.w	d5,d2			; Y = $00
	ror.w	#8,d5
	move.w	d5,($0,a5)
	lea	(-$8000,a3,d7.l),a1
	move.w	($1a,a5),d6
	move.w	(a1)+,d4
	eor.w	d6,d4
	move.w	d4,2(a0)
	move.w	(a1)+,d4
	eor.w	d6,d4
	move.w	d4,6(a0)
	move.w	(a1)+,d4
	eor.w	d6,d4
	move.w	d4,10(a0)
	move.w	(a1),d4
	eor.w	d6,d4
	move.w	d4,14(a0)
	move.w	d1,d4
	addi.w	#$10,d4
	ror.w	#8,d4
	move.w	d4,($3c,a5)
	LOADW	($cc,a5),d7
	move.w	d1,d0
	lsr.w	#4,d0			; (the last bit out is added)
	addx.w	d7,d0
	svs	rt_vf
	move.w	d0,d1
	movea.l	(sp)+,a0
	move.b	($bbff-$8000,a3,d2.l),d0
	or.b	($b,a5),d0
	move.b	d0,(a5,d1.l)
	NATEXIT

; An object of one sprite. X = its record (+2 the tile), Y = what to add to
; the place, A = the high table's bits; the other three sprites go away.
rt_nat_sprite1:
	cmpi.w	#$ff00,d1
	bge	nat_no
	cmpi.w	#$ff00,d2
	bge	nat_no
	move.w	(2-$8000,a3,d1.l),d7
	move.w	($1a,a5),d6
	eor.w	d6,d7
	moveq	#0,d1
	LOADW	($3c,a5),d1
	lea	(a5,d1.l),a1
	move.w	d7,2(a1)
	LOADW	(-$8000,a3,d2.l),d7
	LOADW	($1c,a5),d6
	add.w	d6,d7
	move.b	d7,(a1)
	lsr.w	#8,d7
	andi.b	#1,d7
	eor.b	d7,d0
	ror.w	#8,d0
	move.w	d0,($b,a5)
	move.b	(2-$8000,a3,d2.l),d7
	add.b	($1e,a5),d7
	move.b	d7,1(a1)
	move.b	#$e0,d7
	move.b	d7,5(a1)
	move.b	d7,9(a1)
	move.b	d7,13(a1)
	move.w	d1,d6
	addi.w	#$10,d6
	move.w	d6,d7
	ror.w	#8,d7
	move.w	d7,($3c,a5)
	LOADW	($cc,a5),d7
	lsr.w	#4,d6
	addx.w	d7,d6
	svs	rt_vf
	moveq	#0,d2
	move.w	d6,d2
	move.w	d0,(-1,a5,d2.l)
	ror.w	#8,d0
	NATEXIT

; The surface under a kart: X = the kart, its place in tiles of eight from
; $18 and $1C, the track's map at $7F0000 (128 tiles a row), the tiles'
; surfaces at $0B00. $68 = the surface, $58 = the tile's place; bit 0 of $10
; goes. In the air, outside the map and on surfaces above $7F the
; translated code decides.
rt_nat_surface:
	lea	(a5,d1.l),a1
	LOADW	$20(a1),d7
	cmpi.w	#4,d7
	bcc	nat_no
	LOADW	$1c(a1),d6
	subq.w	#1,d6
	cmpi.w	#$400,d6
	bcc	nat_no
	moveq	#0,d7
	LOADW	$18(a1),d7
	cmpi.w	#$400,d7
	bcc	nat_no
	lsl.w	#4,d6
	andi.w	#$3f80,d6
	lsr.w	#3,d7
	or.w	d6,d7
	moveq	#0,d5
	move.b	($10000,a5,d7.l),d5
	move.b	($b00,a4,d5.l),d5
	bmi	nat_no
	move.b	d5,$68(a1)
	andi.b	#$fe,$10(a1)
	ror.w	#8,d6
	move.w	d6,($0,a5)
	move.w	d7,d0
	ror.w	#8,d7
	move.w	d7,($2,a5)
	move.w	d7,$58(a1)
	move.l	d1,d2
	andi	#$ef,ccr
	tst.w	d0
	NATEXIT
