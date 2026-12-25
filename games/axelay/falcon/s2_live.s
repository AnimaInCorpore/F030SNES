; s2_live.s: stage 2 as it is played (Makefile AXLX_S2_LIVE=1), included by
; s2_rt.s: a picture every second V-blank and as many game ticks as fit.
;
; The page is shown while it is changed.  A picture's window starts to count at
; the V-blank after its address is written, and its list may be walked from
; the moment the beam has passed the rows it changes until the beam comes back
; to them.  So a picture has some 15 ms to be late or early in, and only the
; average has to fit.
;
;   picture:  this picture's commands to the DSP -> the last picture's list from
;             it -> its address -> (the beam) -> walk the list
;   then:     ticks, at least one, until the next picture's work has to start
;
; The game runs S2_PACE ticks per 100 V-blanks at the most: 100 is the PAL
; machine's speed on a 50 Hz screen, 120 the NTSC machine's.

	ifnd	S2_PACE
S2_PACE		equ	100
	endif
S2L_FIELDS	equ	2		; V-blanks a picture
S2L_TOP		equ	115		; from the V-blank to the first row's beam (3.0 ms), 1/38400 s
S2L_ROWS	equ	553		; 224 rows of beam (14.4 ms)
S2L_MOST	equ	3		; ticks a picture
S2L_LATE	equ	-20		; a walk may start this long after the V-blank (1.5 ms)
	ifnd	S2L_DEV
S2L_DEV		equ	4		; quarters of the commands' average deviation that are kept free
	endif
	ifnd	S2L_SURE
S2L_SURE	equ	100		; what must be left over for the promise of two ticks a picture ahead
	endif
S2L_LOG		equ	3000		; pictures

; Called after a tick and its interrupts; the picture when the last one of
; its ticks is done.
s2l_ticked:
	bsr	rt_now
	move.l	d0,d1
	sub.l	s2l_t,d1
	move.l	d0,s2l_t
	; the time of a tick, main loop included: quickly up, slowly down
	move.w	s2l_tick,d2
	cmp.w	d2,d1
	bls.s	.down
	add.w	d1,d2
	addq.w	#1,d2
	lsr.w	#1,d2
	bra.s	.set
.down:	mulu.w	#7,d2
	add.w	d1,d2
	addq.w	#7,d2
	lsr.w	#3,d2
.set:	move.w	d2,s2l_tick
	subi.w	#100,s2l_owed
	subq.w	#1,s2l_left
	bgt	.x
	bsr	s2l_picture
	bsr	s2l_plan
.x:	rts

; d0 = when V-blank number d1 is or was
s2l_when:
	move.w	sr,-(sp)
	move.w	#$2700,sr
	sub.l	rt_vblcount,d1
	move.l	s2l_vbl_at,d0
	move.w	(sp)+,sr
	muls.w	s2l_field,d1
	add.l	d1,d0
	rts

s2l_picture:
	bsr	rt_now
	move.l	d0,s2l_t0
	move.l	s2p_origin,s2_from	; the last picture's place
	move.l	s2p_shift,s2_moves
	move.l	s2p_shift_from,s2_moves+4
	move.l	s2_next,s2_shows
	bsr	s2_pipe_room
	jsr	s2_frame		; this one's commands
	move.l	d0,s2_next
	bsr	s2_pipe_go
	bsr	rt_now
	move.l	d0,s2l_t1
	moveq	#2,d1
	bsr	s2_pipe_wait		; the last one's list
	move.l	a0,s2_have
	move.l	d0,s2_words
	bsr	rt_now
	move.l	d0,s2l_t2
	bsr	s2_shift
	; which V-blank it is for: the next one, but not too soon after the last
	move.l	rt_vblcount,d1
	addq.l	#1,d1
	move.l	s2l_target,d2
	addq.l	#S2L_FIELDS,d2
	cmp.l	d2,d1
	bge.s	.late
	move.l	d2,d1
.late:	move.l	d1,s2l_target
	subq.l	#1,d1
.w:	cmp.l	rt_vblcount,d1
	bhi.s	.w
	move.l	s2_shows,d0
	beq.s	.none			; (the first time)
	tst.b	vid_active
	beq.s	.none
	bsr	s2_show
.none:	bsr	rt_now
	move.l	d0,s2l_t3
	; not before the beam is through: it must be on row 48, where the walker's
	; changes start, and off the last row when the walk ends
	move.l	s2l_target,d1
	subq.l	#1,d1
	bsr	s2l_when
	move.l	d0,d3
	addi.l	#S2L_TOP+48*S2L_ROWS/224,d3
	addi.l	#S2L_TOP+S2L_ROWS,d0
	move.l	s2_words,d2
	lsr.l	#5,d2			; (0.8 us a word, less than any)
	sub.l	d2,d0
	cmp.l	d3,d0
	bge.s	.b
	move.l	d3,d0
.b:	move.l	d0,d3
.beam:	bsr	rt_now
	cmp.l	d3,d0
	bcs.s	.beam
	move.l	d0,s2l_t4
	move.l	d0,d2
	bsr	s2_pipe_walk
	bsr	rt_now
	move.l	d0,s2l_t5
	move.l	d0,s2l_t
	; the log
	move.l	s2l_pics,d1
	addq.l	#1,s2l_pics
	cmpi.l	#S2L_LOG,d1
	bcc.s	.full
	lsl.l	#4,d1
	lea	s2l_log,a0
	adda.l	d1,a0
	move.w	s2l_target+2,(a0)+	; its V-blank
	move.w	s2_n+2,(a0)+		; the last tick of the picture that goes to the DSP
	move.l	s2l_target,d1
	bsr	s2l_when
	move.l	s2l_t4,d1
	sub.l	d0,d1
	move.w	d1,(a0)+		; where the walk starts, from its V-blank on
	move.w	s2l_t2+2,d0		; waited for the DSP
	sub.w	s2l_t1+2,d0
	move.w	d0,(a0)+
	move.w	s2l_t3+2,d0		; and for the V-blank before it
	sub.w	s2l_t2+2,d0
	move.w	d0,(a0)+
	move.w	s2l_t1+2,d0		; the commands
	sub.w	s2l_t0+2,d0
	move.w	d0,(a0)+
	move.w	s2l_t5+2,d0		; the walk
	sub.w	s2l_t4+2,d0
	move.w	d0,(a0)+
	move.w	s2_words+2,(a0)+
.full:	; the commands' time, for the plan
	move.l	s2l_t1,d1
	sub.l	s2l_t0,d1
	move.w	s2l_cmdavg,d2
	move.w	d1,d0
	sub.w	d2,d0			; how far off the average was,
	bpl.s	.pos
	neg.w	d0
.pos:	mulu.w	#3,d2
	add.w	d1,d2
	lsr.w	#2,d2
	move.w	d2,s2l_cmdavg
	move.w	s2l_cmddev,d1
	mulu.w	#7,d1
	add.w	d0,d1
	lsr.w	#3,d1
	move.w	d1,s2l_cmddev		; and on the average
	mulu.w	#S2L_DEV,d1
	lsr.w	#2,d1
	add.w	d1,d2
	move.w	d2,s2l_cmds		; what the next ones may take
	move.l	s2l_t5,d1		; and the picture's, without the wait for the V-blank
	sub.l	s2l_t0,d1
	sub.l	s2l_t3,d1
	add.l	s2l_t2,d1
	move.w	s2l_pict,d2
	mulu.w	#3,d2
	add.w	d1,d2
	lsr.w	#2,d2
	move.w	d2,s2l_pict
	rts

; Before a tick: what of it will be seen.  Its picture (the sprites the tick
; before it made, the palette) if it is the last one of its picture; the sprites it
; makes if the next one is.
s2l_flags:
	move.w	s2l_left,d0
	subq.w	#1,d0
	sne	s2_hidden
	sf	s2_noob
	subq.w	#1,d0
	bgt.s	.no
	beq.s	.x
	cmpi.w	#2,s2l_next		; the last one: the next picture's first tick follows
	blt.s	.x
.no:	st	s2_noob
.x:	rts

; The ticks until the next picture, and the least number for the one after it:
; the last tick before a picture must know whether the next one will be shown
s2l_plan:
	move.w	#S2_PACE*S2L_FIELDS,d0	; what the time since the last one owes
	move.l	s2l_target,d1
	move.l	d1,d2
	sub.l	s2l_was,d2
	move.l	d2,s2l_took
	move.l	d1,s2l_was
	cmpi.l	#S2L_FIELDS,d2
	bls.s	.p
	mulu.w	#S2_PACE,d2
	move.w	d2,d0
.p:	add.w	s2l_owed,d0
	cmpi.w	#S2_PACE*S2L_FIELDS+100,d0	; (what is lost is lost)
	ble.s	.o
	move.w	#S2_PACE*S2L_FIELDS+100,d0
.o:	move.w	d0,s2l_owed
	addq.l	#S2L_FIELDS,d1
	bsr	s2l_when		; the walk must start at that V-blank
	moveq	#0,d1
	move.w	s2l_cmds,d1
	sub.l	d1,d0
	addi.l	#S2L_LATE,d0
	sub.l	s2l_t5,d0		; what there is for ticks
	moveq	#1,d1
	move.w	s2l_owed,d2
	moveq	#0,d3
	move.w	s2l_tick,d3
	move.l	d3,d4
.more:	subi.w	#100,d2			; another one: is it due, is there time?
	cmpi.w	#100,d2
	blt.s	.set
	add.l	d3,d4
	cmp.l	d0,d4
	bgt.s	.set
	addq.w	#1,d1
	cmpi.w	#S2L_MOST,d1
	bcs.s	.more
.set:	cmp.w	s2l_next,d1		; (promised)
	bge.s	.p2
	move.w	s2l_next,d1
.p2:	moveq	#100,d5
	tst.l	#S2_TICKS
	beq.s	.r			; (no end)
	move.l	#S2_TICKS-1,d5		; the run's last tick has a picture
	sub.l	s2_n,d5
	bne.s	.r
	moveq	#1,d5
.r:	cmp.w	d5,d1
	bls.s	.n
	move.w	d5,d1
.n:	move.w	d1,s2l_left
	sub.w	d1,d5			; ticks left after them
	move.w	#1,s2l_next
	cmpi.w	#2,d5
	blt.s	.x
	; when the picture after them will be done: it starts behind their ticks, or
	; with the V-blank before its own
	move.w	s2l_owed,d2
	move.w	d1,d4
	mulu.w	#100,d4
	sub.w	d4,d2
	addi.w	#S2_PACE*S2L_FIELDS,d2	; owed by then
	cmpi.w	#200,d2
	blt.s	.x
	mulu.w	d3,d1
	add.l	s2l_t5,d1
	move.l	d1,d4
	move.l	s2l_target,d1
	addq.l	#S2L_FIELDS-1,d1
	bsr	s2l_when
	cmp.l	d0,d4
	bcc.s	.late
	move.l	d0,d4
.late:	moveq	#0,d1
	move.w	s2l_pict,d1
	add.l	d1,d4			; the start of the ticks after it
	add.l	d3,d4
	add.l	d3,d4			; two of them
	move.l	s2l_target,d1
	addq.l	#2*S2L_FIELDS,d1
	bsr	s2l_when
	moveq	#0,d1
	move.w	s2l_cmds,d1
	sub.l	d1,d0
	addi.l	#S2L_LATE-S2L_SURE,d0
	cmp.l	d0,d4
	bgt.s	.x
	move.w	#2,s2l_next
.x:	rts

s2l_start:
	move.w	#650,s2l_tick
	move.w	#400,s2l_cmds
	move.w	#400,s2l_cmdavg
	clr.w	s2l_cmddev
	move.w	#900,s2l_pict
	move.w	#1,s2l_left
	move.w	#1,s2l_next
	move.w	#S2_PACE*S2L_FIELDS,s2l_owed
	clr.l	s2l_pics
	clr.l	s2_next
	move.l	rt_vblcount,d0		; the length of a field
	addq.l	#2,d0
.a:	cmp.l	rt_vblcount,d0
	bhi.s	.a
	move.l	s2l_vbl_at,d1
	addq.l	#8,d0
.b:	cmp.l	rt_vblcount,d0
	bhi.s	.b
	move.l	s2l_vbl_at,d2
	sub.l	d1,d2
	addq.l	#4,d2
	lsr.l	#3,d2
	move.w	d2,s2l_field
	move.l	d0,s2l_target
	move.l	d0,s2l_was
	bsr	rt_now
	move.l	d0,s2l_t
	rts

s2l_report:
	lea	s2l_m,a0
	bsr	rt_print
	move.l	s2l_pics,d7
	bsr	rt_print_hex8
	lea	msg_sp,a0
	bsr	rt_print
	moveq	#0,d7
	move.w	s2l_field,d7
	bsr	rt_print_hex8
	lea	msg_sp,a0
	bsr	rt_print
	move.l	s2p_left_out,d7		; what some picture had to do without
	or.l	s2p_stat+8*4,d7
	bsr	rt_print_hex8
	lea	msg_nl,a0
	bsr	rt_print
	pea	(S2L_LOG*16).l
	pea	s2l_log
	pea	s2l_file
	jsr	rt_dump
	lea	12(sp),sp
	rts

	section	data,data
s2l_file:	dc.b	"S2LIVE.BIN",0
s2l_m:		dc.b	"S2 live ",0
	even
	section	bss,bss
	cnop	0,4
s2l_vbl_at:	ds.l	1	; when the last V-blank was
s2l_target:	ds.l	1	; the V-blank a picture is for
s2l_was:	ds.l	1
s2l_took:	ds.l	1
s2l_t:		ds.l	1
s2l_t0:		ds.l	1
s2l_t1:		ds.l	1
s2l_t2:		ds.l	1
s2l_t3:		ds.l	1
s2l_t4:		ds.l	1
s2l_t5:		ds.l	1
s2l_pics:	ds.l	1
s2l_field:	ds.w	1	; a field's time
s2l_tick:	ds.w	1	; a tick's
s2l_cmds:	ds.w	1	; the commands'
s2l_cmdavg:	ds.w	1
s2l_cmddev:	ds.w	1
s2l_pict:	ds.w	1	; all of a picture's
s2l_left:	ds.w	1	; ticks until the picture
s2l_next:	ds.w	1	; and at least as many until the one after it
s2l_owed:	ds.w	1	; hundredths of ticks
	cnop	0,4
s2l_log:	ds.b	S2L_LOG*16
	section	text,code
