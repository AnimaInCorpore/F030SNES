; The race in true colour (SMKX_RACE; included by smkx_rt.s): the hardware
; side of src/smkx_race.c. Runs the code that the DSP (falcon/dsp/racetc.asm)
; and the 68030 write, arms the record window it comes in by, and switches
; the Videl between the four planes of smkx_video.s and true colour.

	section	text,code

	xdef	race_run,race_flush,race_record,race_recorded,race_clock,race_show
	xdef	race_image,race_image_end,race_ext,race_ext_end
	xdef	race_compile,race_objects,race_restore,race_columns
	xref	race_fifth,race_empty,race_special,race_make

; void race_run(const uint16_t *code, const uint32_t *regs): the colours into
; d0-d7/a0-a5, then the code; it sets a6 and ends in rts
race_run:
	movem.l	d2-d7/a2-a6,-(sp)
	move.l	48(sp),a0
	move.l	52(sp),a1
	pea	.back(pc)
	move.l	a0,-(sp)
	movem.l	(a1),d0-d7/a0-a5
	rts				; into the code
.back:	move.l	a6,d0
	movem.l	(sp)+,d2-d7/a2-a6
	move.l	d0,a0
	rts

; void race_flush(void): empties both caches: the DMA writes past the data
; cache, and code has been written
race_flush:
	movec	cacr,d0
	ori.w	#$0808,d0
	movec	d0,cacr
	rts

; void race_record(uint16_t *buf, uint32_t bytes): one-shot record window
race_record:
	move.l	8(sp),-(sp)
	move.l	8(sp),-(sp)
	bsr	rt_m7_record
	addq.l	#8,sp
	rts

; uint8_t *race_recorded(void): stops the record window; how far it came
race_recorded:
	andi.b	#$8f,$ffff8901.w
	ori.b	#$80,$ffff8901.w	; the record registers
	moveq	#0,d0
	move.b	$ffff8909.w,d0
	swap	d0
	move.b	$ffff890b.w,d0
	lsl.w	#8,d0
	move.b	$ffff890d.w,d0
	move.l	d0,a0
	rts

; void race_clock(int fast): the DSP's transmit clock on the crossbar, 32 MHz
; or the 25.175 MHz of the other renderer (bits 6-5; the handshake stays)
race_clock:
	andi.b	#$9f,$ffff8931.w
	tst.l	4(sp)
	beq.s	.x
	ori.b	#$40,$ffff8931.w
.x:	rts

; void race_show(const uint16_t *pixel00): the Videl takes it at its next
; frame, and true colour with the first (the VBL switches: race_vid_mode)
race_show:
	move.l	4(sp),d0
	bsr	vid_set_base
	st	rt_want16
	rts

; The Videl's mode follows rt_want16 (the VBL calls this). True colour with
; the 224 lines of the four-plane mode; the horizontal values are the
; mock-up's (falcon/racemock.s). Preserves every register.
race_vid_mode:
	move.l	d0,-(sp)
	move.b	rt_want16,d0
	cmp.b	vid_true,d0
	beq	.x
	tst.b	vid_active
	beq	.x
	move.b	d0,vid_true
	beq	.four
	move.w	$ffff820e.w,vid_offset4
	clr.l	$ffff9800.w		; the border
	cmpi.w	#2,vid_monitor
	beq.s	.v16
	move.l	#$00c70076,$ffff8282.w	; RGB/TV: HHT, HBB
	move.l	#$003f001e,$ffff8286.w	; HBE, HDB
	move.l	#$007600ab,$ffff828a.w	; HDE, HSS
	move.w	#$0185,$ffff82c0.w
	bra.s	.c16
.v16:	move.l	#$00fc00a9,$ffff8282.w
	move.l	#$002502f3,$ffff8286.w
	move.l	#$00a800c0,$ffff828a.w
.c16:	clr.w	$ffff8266.w
	move.w	#$0100,$ffff8266.w
	move.w	#256,$ffff8210.w
	move.w	#2*8,$ffff820e.w	; RACE_PAD on both sides (src/smkx_race.h)
	bra.s	.x
.four:	clr.w	$ffff8266.w
	move.w	#64,$ffff8210.w
	move.w	vid_offset4,$ffff820e.w
	cmpi.w	#2,vid_monitor
	beq.s	.v4
	move.l	#$00fe00ab,$ffff8282.w
	move.l	#$0047002c,$ffff8286.w
	move.l	#$004d00d8,$ffff828a.w
	move.w	#$0181,$ffff82c0.w
	bra.s	.x
.v4:	move.l	#$00c6006d,$ffff8282.w
	move.l	#$003502aa,$ffff8286.w
	move.l	#$004b0096,$ffff828a.w
.x:	move.l	(sp)+,d0
	rts

RACE_PITCH	equ	272		; src/smkx_race.h, in pixels

; uint16_t *race_compile(const uint8_t *px, uint16_t *o, int wide, int rows,
;   const uint16_t (*op)[2], Compiled *k): the instructions for rows of wide
; pixels; its twin in C, for the check, is in src/smkx_race.c
race_compile:
	movem.l	d2-d6/a2-a4,-(sp)
	movem.l	36(sp),a0-a1		; the pixels, the code
	move.l	44(sp),d5
	move.l	48(sp),d4		; rows
	move.l	52(sp),a2		; per colour: the instruction for one pixel, for two
	move.l	56(sp),a4
	move.w	#RACE_PITCH,a3
	suba.w	d5,a3
	move.l	4(a4),d6		; pixels to skip
	moveq	#0,d0
.row:	move.w	d5,d3			; pixels left
.px:	move.b	(a0)+,d0
	move.l	(a2,d0.w*4),d1
	bne.s	.some
	addq.w	#1,d6
	subq.w	#1,d3
	bne.s	.px
	bra.s	.end
.some:	tst.w	d6
	beq.s	.go
	add.w	d6,d6
	cmpi.w	#8,d6
	bhi.s	.far
	andi.w	#7,d6
	moveq	#9,d2
	lsl.w	d2,d6
	ori.w	#$508e,d6		; addq.l #,a6
	move.w	d6,(a1)+
	bra.s	.near
.far:	move.w	#$4dee,(a1)+		; lea n(a6),a6
	move.w	d6,(a1)+
.near:	moveq	#0,d6
.go:	subq.w	#1,d3
	beq.s	.one
	cmp.b	(a0),d0
	bne.s	.one
	addq.l	#1,a0
	move.w	d1,(a1)+
	cmpi.b	#5,d0
	beq.s	.five2
.two:	subq.w	#1,d3
	bne.s	.px
	bra.s	.end
.one:	swap	d1
	move.w	d1,(a1)+
	cmpi.b	#5,d0
	beq.s	.five1
.left:	tst.w	d3
	bne.s	.px
.end:	add.w	a3,d6
	subq.w	#1,d4
	bne.s	.row
	move.l	d6,4(a4)
	move.l	a1,d0
	move.l	d0,a0
	movem.l	(sp)+,d2-d6/a2-a4
	rts
.five2:	move.l	#race_fifth,(a1)+
	bset	#7,2(a4)
	bra.s	.two
.five1:	move.l	#race_fifth,(a1)+
	bset	#7,2(a4)
	bra.s	.left

; void race_restore(const Spot *s, int n, int32_t from): runs the second code
; of each sprite: the map from (a6 + from) back to a6, where the sprite was
race_restore:
	movem.l	d2-d3/a2/a5-a6,-(sp)
	move.l	24(sp),a2
	move.l	28(sp),d2
	move.l	32(sp),d3
	bra.s	.n
.l:	move.l	(a2)+,a6
	move.l	(a2)+,a0
	lea	(a6,d3.l),a5
	move.w	-2(a0),d0
	andi.w	#$7fff,d0
	jsr	(a0,d0.w*2)
.n:	subq.l	#1,d2
	bpl.s	.l
	movem.l	(sp)+,d2-d3/a2/a5-a6
	rts

; int race_columns(const uint16_t **codes, uint16_t *at, int tx, int n,
;   int mask, uint32_t backdrop): runs the code of n columns of cells of the
; sky, tx, tx + 1, ... (& mask), side by side from at on. Stops before one
; that has none; returns how many are left. The code keeps all registers but
; d0-d2 and a6; the backdrop is in d3
race_columns:
	movem.l	d2-d7/a2-a6,-(sp)
	movem.l	48(sp),a2-a3		; the codes, the page
	movem.l	56(sp),d4-d6
	move.l	68(sp),d3
	lea	race_empty,a4
	add.w	d4,d4
	add.w	d4,d4
	add.w	d6,d6
	add.w	d6,d6
	bra.s	.n
.l:	and.w	d6,d4
	move.l	(a2,d4.w),d7
	beq.s	.x
	move.l	d7,a0
	cmpa.l	a4,a0
	beq.s	.e
	move.l	a3,a6
	jsr	(a0)
.e:	addq.w	#4,d4
	lea	16(a3),a3
	subq.w	#1,d5
.n:	tst.w	d5
	bne.s	.l
.x:	moveq	#0,d0
	move.w	d5,d0
	movem.l	(sp)+,d2-d7/a2-a6
	rts

; void race_objects(Objects *o): the sprites of a half into the list, the last
; first; its twin in C, for the check, is in src/smkx_race.c
; a1 the list, a2 the OAM's high table, a3 the sprite, a4 Rows, a5 o,
; a6 the codes, d7 its number, d4/d6 the first row and the span
o_codes		equ	4		; Objects
o_rows		equ	8
o_out		equ	12
o_spots		equ	16
o_base		equ	20
o_first		equ	24
o_span		equ	25
o_least		equ	26
o_range		equ	27
o_pal		equ	28
o_fifth		equ	30
o_pals		equ	32
o_five		equ	64
o_stop		equ	96
o_singles	equ	100
o_small		equ	104
r_load		equ	1024		; Rows
race_objects:
	movem.l	d2-d7/a2-a6,-(sp)
	move.l	48(sp),a5
	move.l	(a5),a3
	lea	512(a3),a3
	move.l	a3,a2
	move.l	o_codes(a5),a6
	move.l	o_rows(a5),a4
	move.l	o_out(a5),a1
	move.b	o_first(a5),d4
	move.b	o_span(a5),d6
	moveq	#127,d7
	bra.s	.loop
; From here to the last bra .next is what most sprites take, 228 bytes: it has
; to stay below the instruction cache's 256, so what is rare is behind it
.next:	dbra	d7,.loop
	bra	.out
.loop:	subq.l	#4,a3
	move.b	1(a3),d0
	sub.b	d4,d0
	cmp.b	d6,d0
	bcc.s	.next
	moveq	#0,d2
	move.b	1(a3),d2		; its row
	moveq	#3,d1
	eor.w	d7,d1
	add.w	d1,d1
	bfextu	(a2){d1:2},d1
	moveq	#0,d3
	move.b	(a3),d3			; its column
	move.l	o_small(a5),a0
	lsr.w	#1,d1			; C: left of the picture; 1: 16 x 16, else 8 x 8
	bcs	.left
	tst.w	d1
	beq.s	.x
	cmpi.w	#248,d3
	bhi	.special
	move.l	a6,a0
.x:	move.b	d2,d0
	sub.b	o_least(a5),d0
	cmp.b	o_range(a5),d0
	bhi	.special
	move.b	3(a3),d1
	moveq	#$30,d0
	and.b	d1,d0
	beq	.special		; priority 0: behind the track
	moveq	#0,d0
	move.b	2(a3),d0
	moveq	#1,d5
	and.w	d1,d5
	add.w	o_base(a5,d5.w*2),d0
	andi.w	#$07ff,d0
	move.w	#$c0,d5
	and.w	d1,d5
	lsl.w	#5,d5
	or.w	d5,d0
	move.l	(a0,d0.w*4),d5
	beq	.make
.have:	cmpa.l	a6,a0			; (one without a pixel counts, too)
	lea	(r_load,a4,d2.w),a0	; (leaves the CCR)
	bne	.count1
	addq.b	#2,(a0)
	subq.b	#2,16(a0)
.counted:
	cmpi.l	#race_empty,d5
	beq	.next
	move.l	d5,a0
	moveq	#14,d0
	and.w	d1,d0			; the palette * 2
	cmp.w	o_pal(a5),d0
	beq.s	.pal
	move.w	d0,o_pal(a5)
	move.l	#$4cf93fff,(a1)+	; movem.l the palette,d0-d7/a0-a5
	move.l	o_pals(a5,d0.w*2),(a1)+
.pal:	tst.w	-2(a0)
	bmi	.fifth
.call:	ext.l	d3
	add.l	d3,d3
	add.l	(a4,d2.w*4),d3
	move.w	#$2c7c,(a1)+		; movea.l #,a6
	move.l	d3,(a1)+
	move.w	#$4eb9,(a1)+		; jsr
	move.l	d5,(a1)+
	move.l	o_spots(a5),d0
	beq	.next
	move.l	d0,a0
	move.l	d3,(a0)+
	move.l	d5,(a0)+
	move.l	a0,o_spots(a5)
	bra	.next

.out:	move.l	a1,o_out(a5)
	movem.l	(sp)+,d2-d7/a2-a6
	rts
.left:	subi.w	#256,d3
	tst.w	d1
	bne.s	.left16
	cmpi.w	#-8,d3
	ble	.next			; not in the picture
	bra	.x
.left16:
	cmpi.w	#-16,d3
	ble	.next
	cmpi.w	#-8,d3
	blt	.special
	move.l	a6,a0
	bra	.x
.count1:
	addq.b	#1,(a0)
	subq.b	#1,8(a0)
	addq.l	#1,o_singles(a5)
	bra	.counted
.fifth:	cmp.w	o_fifth(a5),d0
	beq	.call
	move.w	d0,o_fifth(a5)
	move.w	#$23fc,(a1)+		; move.l #,race_fifth
	move.l	o_five(a5,d0.w*2),(a1)+
	move.l	#race_fifth,(a1)+
	bra	.call
.make:	movem.l	d1/a0-a1,-(sp)
	moveq	#0,d5
	cmpa.l	a6,a0
	seq	d5
	move.l	d5,-(sp)
	move.l	d0,-(sp)
	jsr	race_make
	addq.l	#8,sp
	movem.l	(sp)+,d1/a0-a1
	tst.l	o_stop(a5)
	bne	.out
	move.l	d0,d5
	bra	.have
.special:
	move.l	d7,-(sp)
	move.l	a1,-(sp)
	jsr	race_special
	addq.l	#8,sp
	move.l	d0,a1
	tst.l	o_stop(a5)
	bne	.out
	bra	.next

	section	data,data
	even
; the DSP's program: the 512 words its bootstrap takes, the rest as blocks
; for LOAD (tools/smkx/dsp_asm.py)
race_image:
	incbin	"racetc.bin"
	dcb.b	512*3-(*-race_image),0
race_image_end:
	even
race_ext:
	incbin	"racetc.ext"
race_ext_end:
	even

	section	bss,bss
rt_want16:	ds.b	1		; the Videl should show true colour
vid_true:	ds.b	1		; it does
vid_offset4:	ds.w	1		; the four-plane mode's line offset

	section	text,code
