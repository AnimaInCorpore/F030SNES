; s2_walk.s: stage 2's pictures, the 68030's end of the DSP program
; (falcon/dsp/s2obj.asm; the words are described in src/s2_dsp.h).
;
; The pictures' commands go over the host port, the list comes back over the
; SSI and DMA record into one of two buffers while the game runs on.  When all
; of it is out the DSP says how many words it was, over the host port.
;
; The next picture's commands are sent while the DSP still works on the last one: it
; takes them by interrupt and keeps them (some 700 words; what is more
; waits in s2_queue).  Only the last word is held back: with it the DSP starts, and
; its list needs a buffer that DMA records into.  Whichever comes last, the end of the
; commands (s2_pipe_go) or the DSP's word that it is done (s2_dsp_int, the host
; port's interrupt), starts the next picture.

S2_LISTMAX	equ	131072		; bytes of a list buffer: a picture of single pixels (60,657 words were seen)
S2_ROOM		equ	700		; words of commands the DSP can keep
S2_ROWBYTES	equ	23*12*2		; a row of the window's blocks: S2D_ROW
S2_QUEUE	equ	80000		; and the most that wait here (every cell twice, all tiles; 49,332 were seen)
DSP_VECTOR	equ	$3fc

	section	text,code
	xdef	s2_dsp_put,s2_dsp_words,s2_dsp_cell,s2_dsp_last,s2_codes,s2_rows,s2_fill,s2_line,s2_fill_line,s2_move

; void s2_dsp_put(u32 w): one 24-bit word
s2_dsp_put:
	subq.l	#1,s2_room
	bmi.s	.q
	lea	$ffffa202.w,a0
.w:	btst	#1,(a0)
	beq.s	.w
	move.l	4(sp),2(a0)
	rts
.q:	movea.l	s2_qend,a0
	move.l	4(sp),(a0)+
	move.l	a0,s2_qend
	rts

; void s2_dsp_words(const void *p, u32 n): n words of 16 bits
s2_dsp_words:
	movea.l	4(sp),a0
	move.l	8(sp),d0
	sub.l	d0,s2_room
	bmi.s	.q
	lea	$ffffa202.w,a1
.w:	btst	#1,(a1)
	beq.s	.w
	clr.b	3(a1)			; the high byte stays
	lsr.w	#1,d0
	bcc.s	.n
	move.w	(a0)+,4(a1)
	bra.s	.n
.l:	btst	#2,(a1)			; TRDY: room for two
	beq.s	.l
	move.w	(a0)+,4(a1)
	move.w	(a0)+,4(a1)
.n:	dbra	d0,.l
	rts
.q:	movea.l	s2_qend,a1
	moveq	#0,d1
	bra.s	.qn
.ql:	move.w	(a0)+,d1
	move.l	d1,(a1)+
.qn:	dbra	d0,.ql
	move.l	a1,s2_qend
	rts

; void s2_dsp_last(const void *p): the word that starts the DSP, after everything else
s2_dsp_last:
	movea.l	4(sp),a0
	moveq	#0,d0
	move.w	(a0),d0
	move.l	d0,s2_lastw
	rts

; void s2_dsp_cell(u32 col, u32 row, u32 flips, const u8 *tile): the command CELL
; (3), two words at a time
s2_dsp_cell:
	lea	4(sp),a0
	moveq	#3,d0
	subi.l	#20,s2_room
	bmi.s	.q
	lea	$ffffa202.w,a1
.a:	btst	#2,(a1)
	beq.s	.a
	move.l	d0,2(a1)
	move.l	(a0)+,2(a1)
.b:	btst	#2,(a1)
	beq.s	.b
	move.l	(a0)+,2(a1)
	move.l	(a0)+,2(a1)		; (the high byte stays 0)
	movea.l	(a0),a0
	moveq	#8-1,d0
.l:	btst	#2,(a1)
	beq.s	.l
	move.w	(a0)+,4(a1)
	move.w	(a0)+,4(a1)
	dbra	d0,.l
	rts
.q:	movea.l	s2_qend,a1
	move.l	d0,(a1)+
	move.l	(a0)+,(a1)+
	move.l	(a0)+,(a1)+
	move.l	(a0)+,(a1)+
	movea.l	(a0),a0
	moveq	#0,d1
	moveq	#16-1,d0
.ql:	move.w	(a0)+,d1
	move.l	d1,(a1)+
	dbra	d0,.ql
	move.l	a1,s2_qend
	rts

; void s2_move(u8 *to, const u8 *from, u32 longs, u32 rows, s32 pitch)
s2_move:
	movem.l	d2-d3/a2-a3,-(sp)
	movea.l	20(sp),a2
	movea.l	24(sp),a3
	move.l	32(sp),d2
	bra.s	.nr
.row:	movea.l	a2,a0
	movea.l	a3,a1
	move.l	28(sp),d0
	moveq	#7,d1
	and.w	d0,d1
	lsr.w	#3,d0
	bra.s	.n8
.l8:	rept	8
	move.l	(a1)+,(a0)+
	endr
.n8:	dbra	d0,.l8
	bra.s	.n1
.l1:	move.l	(a1)+,(a0)+
.n1:	dbra	d1,.l1
	adda.l	36(sp),a2
	adda.l	36(sp),a3
.nr:	dbra	d2,.row
	movem.l	(sp)+,d2-d3/a2-a3
	rts

; Before a picture's list is walked: has the window's place moved?  Copies what is there.
s2_shift:
	move.l	s2_moves,d1
	beq.s	.x
	clr.l	s2_moves
	movea.l	s2_moves+4,a1
	move.l	#1024,d2
	tst.l	d1
	bmi.s	.up
	adda.l	#223*1024,a1		; (they may overlap)
	neg.l	d2
.up:	lea	(a1,d1.l),a0
	move.l	d2,-(sp)
	move.l	#224,-(sp)
	move.l	#S2_ROWBYTES/4,-(sp)
	move.l	a1,-(sp)
	move.l	a0,-(sp)
	bsr	s2_move
	lea	20(sp),sp
.x:	rts

; void s2_line(u16 *o, const u32 *row, u32 c, u32 n, const u8 *vr, u32 y, const u16 *tab,
;              const u32 *planes, u32 base): line y (0-7) of n cells from column c on
; row: the 64 cells; tab: the line's 128 colours; planes: s2_pic.c's tables, plain and mirrored
s2_line:
	movem.l	d2-d7/a2-a6,-(sp)
	movea.l	48(sp),a0
	movea.l	52(sp),a4
	move.l	56(sp),d7
	move.l	60(sp),d5
	movea.l	72(sp),a2
	move.w	(a2),d3			; twice the backdrop
	swap	d3
	move.w	(a2),d3
	moveq	#15,d6
	bra	.next
.cell:	moveq	#63,d0
	and.w	d7,d0
	addq.w	#1,d7
	move.l	(a4,d0.w*4),d4
	btst	#16,d4			; EMPTY
	bne	.back
	movea.l	76(sp),a3
	btst	#14,d4
	beq.s	.nx
	lea	4096(a3),a3
.nx:	move.l	68(sp),d1
	tst.w	d4
	bpl.s	.ny
	eori.w	#7,d1			; from the bottom
.ny:	move.w	d4,d0
	andi.l	#$3ff,d0
	add.l	80(sp),d0
	andi.w	#$7ff,d0
	lsl.l	#4,d0
	add.w	d1,d0
	add.l	d0,d0
	movea.l	64(sp),a1
	adda.l	d0,a1
	moveq	#0,d2
	move.b	(a1),d2
	move.l	(a3,d2.l*4),d0
	move.b	1(a1),d2
	or.l	1024(a3,d2.l*4),d0
	move.b	16(a1),d2
	or.l	2048(a3,d2.l*4),d0
	move.b	17(a1),d2
	or.l	3072(a3,d2.l*4),d0
	beq.s	.back
	lsr.w	#6,d4
	andi.w	#$70,d4
	lea	(a2,d4.w*2),a5
	rept	8
	rol.l	#4,d0
	move.w	d0,d1
	and.w	d6,d1
	move.w	(a5,d1.w*2),(a0)+
	endr
.next:	subq.l	#1,d5
	bpl	.cell
	movem.l	(sp)+,d2-d7/a2-a6
	rts
.back:	move.l	d3,(a0)+
	move.l	d3,(a0)+
	move.l	d3,(a0)+
	move.l	d3,(a0)+
	bra.s	.next

; void s2_fill_line(u16 *o, u32 colour, u32 n): n x 8 pixels, from the last on
s2_fill_line:
	movem.l	d2-d7,-(sp)
	movea.l	28(sp),a0
	move.w	34(sp),d0
	swap	d0
	move.w	34(sp),d0
	move.l	36(sp),d1
	move.l	d1,d2
	lsl.l	#4,d2
	adda.l	d2,a0
	move.l	d0,d2
	move.l	d0,d3
	move.l	d0,d4
	move.l	d0,d5
	move.l	d0,d6
	move.l	d0,d7
	movea.l	d0,a1
	lsr.w	#1,d1
	bcc.s	.n
	movem.l	d4-d7,-(a0)
	bra.s	.n
.l:	movem.l	d0/d2-d7/a1,-(a0)
.n:	dbra	d1,.l
	movem.l	(sp)+,d2-d7
	rts

; void s2_fill(u16 *o, u32 colour): eight rows of eight pixels
s2_fill:
	movea.l	4(sp),a0
	move.w	10(sp),d0
	swap	d0
	move.w	10(sp),d0
	moveq	#8-1,d1
.r:	move.l	d0,(a0)+
	move.l	d0,(a0)+
	move.l	d0,(a0)+
	move.l	d0,(a0)+
	lea	S2_PITCH-16(a0),a0
	dbra	d1,.r
	rts

; void s2_rows(u16 *o, const u8 *t, const u16 *col, const u32 *plane, s32 step, s32 n):
; n rows of eight pixels of a 4-plane tile (src/s2_pic.c)
s2_rows:
	movem.l	d2-d6/a2-a6,-(sp)
	movem.l	44(sp),a0-a3
	move.l	60(sp),d4
	move.l	64(sp),d5
	lea	1024(a3),a4
	lea	1024(a4),a5
	lea	1024(a5),a6
	move.w	(a2),d3			; twice pen 0
	swap	d3
	move.w	(a2),d3
	moveq	#0,d2
	moveq	#15,d6
	subq.w	#1,d5
.r:	move.b	(a1),d2
	move.l	(a3,d2.l*4),d0
	move.b	1(a1),d2
	or.l	(a4,d2.l*4),d0
	move.b	16(a1),d2
	or.l	(a5,d2.l*4),d0
	move.b	17(a1),d2
	or.l	(a6,d2.l*4),d0
	beq.s	.e
	rept	8
	rol.l	#4,d0
	move.w	d0,d1
	and.w	d6,d1
	move.w	(a2,d1.w*2),(a0)+
	endr
.n:	lea	S2_PITCH-16(a0),a0
	adda.l	d4,a1
	dbra	d5,.r
	movem.l	(sp)+,d2-d6/a2-a6
	rts
.e:	move.l	d3,(a0)+
	move.l	d3,(a0)+
	move.l	d3,(a0)+
	move.l	d3,(a0)+
	bra.s	.n

; What the DSP is to put in front of a run, from s2w on
s2_codes:
	dc.w	s2w_le-s2w,s2w_lo-s2w,s2w_ce-s2w,s2w_co-s2w,s2w_end-s2w

; The list a0, into the page from a1 on; a3 = the list again, d7 = the clean
; bitmap - the page.  d0 = the words walked, or -1.  Changes d0/a0-a2.
; A run is the place to jump to, the bytes to skip and, if it is LIT, its
; pixels: LIT runs of n pixels copy n from the list, the others from the clean
; bitmap.  Even runs go two pixels at a time, odd ones have one more at the end.
s2_walk:
	lea	s2w(pc),a2
go	macro
	move.w	(a0)+,d0
	adda.w	(a0)+,a1
	jmp	(a2,d0.w)
	endm
	go
	rept	138
	move.l	(a0)+,(a1)+
	endr
s2w:
s2w_le:	go
	rept	138
	move.l	(a0)+,(a1)+
	endr
s2w_lo:	move.w	(a0)+,(a1)+
	go
	rept	138
	move.l	(a1,d7.l),(a1)+
	endr
s2w_ce:	go
	rept	138
	move.l	(a1,d7.l),(a1)+
	endr
s2w_co:	move.w	(a1,d7.l),(a1)+
	go
s2w_end:
	move.l	a0,d0
	sub.l	a3,d0
	asr.l	#1,d0
	cmp.w	-2(a0),d0
	beq.s	.x
	moveq	#-1,d0
.x:	rts

; The DSP boots, its record route is rt_m7_boot's (user mode, at the start)
; but at 32 MHz: a word every 2 us.
s2_pipe_boot:
	tst.b	rt_m7_route
	beq	.x
	move.w	$ffff8930.w,d0		; the DSP's transmit clock, handshake kept
	andi.w	#$ff9f,d0
	ori.w	#$0040,d0
	move.w	d0,$ffff8930.w
	move.l	#s2_image_end-s2_image,-(sp)
	pea	s2_image
	bsr	rt_dsp_boot
	addq.l	#8,sp
	clr.w	s2_list
	clr.w	s2_taken
	clr.w	s2_outs
	clr.w	s2_done			; (both)
	sf	s2_pend
	st	s2_idle
	move.l	#s2_queue,s2_qend
	move.l	#$7fffffff,s2_room
	move.l	DSP_VECTOR.w,s2_oldvec
	move.l	#s2_dsp_int,DSP_VECTOR.w
	move.b	#DSP_VECTOR/4,$ffffa203.w
	move.b	#1,$ffffa200.w		; RREQ: a word from the DSP interrupts
.x:	rts
s2_pipe_off:
	tst.b	rt_m7_route
	beq.s	.x
	clr.b	$ffffa200.w
	move.l	s2_oldvec,DSP_VECTOR.w
.x:	rts

; Before a picture's commands: a DSP that has nothing to do takes any number of words.
s2_pipe_room:
	tst.b	s2_idle
	beq.s	.x
	move.l	#$7fffffff,s2_room
.x:	rts

; The commands are complete but for the last word (after s2_frame).
s2_pipe_go:
	movem.l	d0-d2/a0-a1,-(sp)
	move.w	sr,-(sp)
	move.l	s2_qend,d0		; a great many: not in the interrupt
	subi.l	#s2_queue+4*1500,d0
	bmi.s	.few
.w:	tst.b	s2_idle
	beq.s	.w
.few:	tst.b	s2_idle
	beq.s	.busy
	bsr	s2_pipe_flush
.busy:	move.w	#$2700,sr
	addq.w	#1,s2_outs
	st	s2_pend
	tst.b	s2_idle
	beq.s	.x
	bsr	s2_pipe_start
.x:	move.w	(sp)+,sr
	movem.l	(sp)+,d0-d2/a0-a1
	rts

; What waits in the queue.  Changes d0/a0/a1.
s2_pipe_flush:
	lea	s2_queue,a0
	move.l	s2_qend,d0
	sub.l	a0,d0
	lsr.l	#2,d0
	beq.s	.x
	lea	$ffffa202.w,a1
	bra.s	.n
.l:	btst	#2,(a1)
	beq.s	.l
	move.l	(a0)+,2(a1)
	move.l	(a0)+,2(a1)
.n:	subq.l	#2,d0
	bpl.s	.l
	btst	#0,d0
	beq.s	.e
.o:	btst	#1,(a1)
	beq.s	.o
	move.l	(a0)+,2(a1)
.e:	move.l	#s2_queue,s2_qend
.x:	rts

; The DSP is done with the last picture and has the next one's commands (interrupts
; off).  Changes d0-d1/a0-a1.
s2_pipe_start:
	sf	s2_pend
	sf	s2_idle
	eori.w	#1,s2_list		; the other buffer: its list has been walked
	lea	s2_lists,a0
	tst.w	s2_list
	beq.s	.a
	adda.l	#S2_LISTMAX,a0
.a:	move.l	#S2_LISTMAX,-(sp)
	move.l	a0,-(sp)
	bsr	rt_m7_record
	addq.l	#8,sp
	bsr	s2_pipe_flush
	lea	$ffffa202.w,a1
.w:	btst	#1,(a1)
	beq.s	.w
	move.l	s2_lastw,2(a1)
	move.l	#S2_ROOM,s2_room
	rts

; The DSP's word: the list is out, and its length.
s2_dsp_int:
	movem.l	d0-d2/a0-a1,-(sp)
	btst	#0,$ffffa202.w
	beq.s	.x
	move.w	s2_list,d1
	lea	s2_len,a0
	move.w	$ffffa206.w,(a0,d1.w*2)
	lea	s2_done,a0
	st	(a0,d1.w)
	st	s2_idle
	tst.b	s2_pend
	beq.s	.x
	bsr	s2_pipe_start
.x:	movem.l	(sp)+,d0-d2/a0-a1
	rte

; The list to walk next: the last picture's while this one's commands have just gone out
; (d1 = 2), or the last one there is (d1 = 1).  Waits until it is there.  a0 = it, d0
; = its words; a0 = 0: there is none.
s2_pipe_wait:
	suba.l	a0,a0
	moveq	#0,d0
	cmp.w	s2_outs,d1
	bhi.s	.x
	move.w	s2_taken,d1
	eori.w	#1,d1			; (the first one goes to buffer 1)
	move.w	d1,s2_taken
	lea	s2_done,a0
.w:	tst.b	(a0,d1.w)
	beq.s	.w
	sf	(a0,d1.w)
	lea	s2_len,a0
	move.w	(a0,d1.w*2),d0
	subq.w	#1,s2_outs
	lea	s2_lists,a0
	tst.w	d1
	beq.s	.x
	adda.l	#S2_LISTMAX,a0
.x:	rts

	ifne	S2_LAYER
; s2_dsp_layer(): the block of the boot image for P:S2D_LCODEP as a command (src/s2_dsp.h). The
; image: 512 words for P:0, then blocks: space, address, how many, the words; space 3 ends it.
S2D_NCELLS	equ	10
S2D_LCODE	equ	41*34		; S2D_NROWS x S2D_NCOLS
S2D_LCODEP	equ	$4681+S2D_LCODE
	xdef	s2_dsp_layer
s2_dsp_layer:
	movem.l	d2-d3/a2,-(sp)
	lea	s2_image+512*3,a2
.b:	bsr.s	.word
	move.l	d0,d2			; 0: P
	cmpi.l	#3,d2
	bcc.s	.none
	bsr.s	.word
	move.l	d0,d3
	bsr.s	.word
	tst.l	d2
	bne.s	.skip
	cmpi.l	#S2D_LCODEP,d3
	beq.s	.it
.skip:	lea	(a2,d0.l*2),a2
	adda.l	d0,a2
	bra.s	.b
.it:	move.l	d0,d3
	pea	S2D_NCELLS.w
	bsr	s2_dsp_put
	pea	S2D_LCODE.w
	bsr	s2_dsp_put
	pea	1.w
	bsr	s2_dsp_put
	move.l	d3,-(sp)
	bsr	s2_dsp_put
	lea	16(sp),sp
	bra.s	.n
.w:	bsr.s	.word
	move.l	d0,-(sp)
	bsr	s2_dsp_put
	addq.l	#4,sp
.n:	dbra	d3,.w
.none:	movem.l	(sp)+,d2-d3/a2
	rts
.word:	moveq	#0,d0
	move.b	(a2)+,d0
	swap	d0
	move.b	(a2)+,d0
	lsl.w	#8,d0
	move.b	(a2)+,d0
	rts
	endif

	section	data,data
	even
s2_image:
	incbin	"s2obj.bin"
s2_image_end:
	section	bss,bss
	cnop	0,16
s2_lists:	ds.b	2*S2_LISTMAX
s2_queue:	ds.l	S2_QUEUE
s2_qend:	ds.l	1
s2_moves:	ds.l	2		; s2p_shift and s2p_shift_from of the picture to be walked next
s2_room:	ds.l	1		; words the DSP still has room for, negative: the queue is in use
s2_lastw:	ds.l	1
s2_oldvec:	ds.l	1
s2_len:		ds.w	2		; the lists' words
s2_list:	ds.w	1		; the buffer the DSP's list goes to
s2_taken:	ds.w	1		; the one that was walked last
s2_outs:		ds.w	1		; pictures given to the DSP and not walked
s2_done:	ds.b	2		; the lists are there
s2_pend:	ds.b	1		; a picture's commands are complete
s2_idle:	ds.b	1		; the DSP has nothing to do
	even
	section	text,code
