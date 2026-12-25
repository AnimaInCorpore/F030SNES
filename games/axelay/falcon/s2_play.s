; s2_play.s: the game from its start, with stage S2_STAGE for the first one, and
; stage 2 by its own pictures (Makefile AXLX_S2_PLAY=1), included by s2_rt.s.
;
; The main loop ($008CF2) calls rt_mark_s2 at every pass.  Everything but stage 2 is
; the normal program's: its V-blank (rt_vbl) runs the NMI, its renderer draws.
; When the game is in stage 2 the normal renderer is left to finish, then the
; pipe has the screen and the DSP: each pass of the main loop is followed by a
; tick, and s2_live.s decides when a picture is due.  When the stage is over
; everything goes back.

	ifnd	S2_STAGE
S2_STAGE	equ	2		; the first stage; 0: as the game has it
	endif
	ifnd	S2_SAFE
S2_SAFE		equ	0
	endif
	ifnd	S2_FROM
S2_FROM		equ	0
	endif
S2_MODE		equ	$32		; the game's: 6 while a stage is played
S2_TITLE	equ	1		; the title screen
S2_NEW		equ	3		; on to the first stage
S2_SUB		equ	$34
S2_STAGENO	equ	$1E62		; from 0

rt_mark_s2:
	move.w	sr,-(sp)
	tst.b	s2_on
	bne	.in
	ifne	S2_TICKS
	bsr	s2_tell
	endif
	ifne	S2_STAGE
	tst.b	s2_begun
	beq	.first
	cmpi.b	#S2_TITLE,smkx_wram+S2_MODE	; the next new game, too
	bne	.same
	sf	s2_begun
.same:
	endif
	cmpi.w	#$0600,smkx_wram+S2_MODE
	bne	.no
	tst.w	smkx_wram+S2_SUB
	bne	.no
	cmpi.w	#$0100,smkx_wram+S2_STAGENO
	bne	.no
	st	s2_want			; the normal renderer starts no more pictures
	tst.b	rt_rstate
	bne	.no2
	tst.l	smkx_inflight
	bne	.no2
	movem.l	d0-d7/a0-a6,-(sp)
	ifne	SMKX_LC
	jsr	smkx_lc_busy
	tst.l	d0
	bne	.wait
	endif
	bsr	s2_take
	bra	.tick
.wait:	movem.l	(sp)+,d0-d7/a0-a6
	move.w	(sp)+,sr
	rts
.no:	sf	s2_want
.no2:	move.w	(sp)+,sr
	rts
.first:	cmpi.b	#S2_NEW,smkx_wram+S2_MODE	; a new game has just cleared it
	bne	.no2
	st	s2_begun
	move.w	#(S2_STAGE-1)<<8,smkx_wram+S2_STAGENO
	move.w	(sp)+,sr
	rts

.in:	movem.l	d0-d7/a0-a6,-(sp)
	addq.l	#1,s2_n
	ifne	S2_TICKS
	cmpi.l	#S2_TICKS,s2_n		; a test's end
	bcs.s	.on
	bsr	s2_pipe_last
	bsr	s2_save
	bsr	s2_save_picture
	bsr	s2l_report
	ifne	S2_PROF
	clr.b	$fffffa19.w
	bsr	s2_prof_save
	endif
	moveq	#0,d7
	bra	rt_exit
.on:
	endif
	tst.b	rt_quit
	beq.s	.run
	bsr	s2_pipe_off
	moveq	#0,d7
	bra	rt_exit
.run:	cmpi.w	#$0600,smkx_wram+S2_MODE
	bne.s	.over
	cmpi.w	#$0100,smkx_wram+S2_STAGENO
	beq.s	.tick
.over:	bsr	s2_give
	movem.l	(sp)+,d0-d7/a0-a6
	move.w	(sp)+,sr
	rts

.tick:	addq.l	#1,rt_nmis
	movea.l	rt_script_at,a0		; scripted input, as rt_frame has it
	move.l	(a0),d7
	bmi.s	.pad
	cmp.l	rt_nmis,d7
	bhi.s	.pad
	move.w	6(a0),rt_script_pad
	addq.l	#8,rt_script_at
.pad:	move.w	rt_pad,d7
	or.w	rt_script_pad,d7
	move.b	d7,rt_io+$2218
	lsr.w	#8,d7
	move.b	d7,rt_io+$2219
	ifne	S2_SAFE			; a test: never dying, as in the captures
	move.b	#$3,smkx_wram+$5E
	move.b	#$80,smkx_wram+$376
	endif
	st	rt_rdnmi
	bsr	s2l_flags
	ifne	S2_PROF
	bsr	s2_prof_on
	endif
	clr.w	s2_age
	sf	rt_idled
	st	s2_ticking
	bsr	s2_hdma_keep
	movem.l	(sp),d0-d7/a0-a6
	bsr	rt_entry_regs
	subq.l	#4,a6
	move.b	rt_vf,-(sp)
	jsr	smkx_nmi
	move.b	(sp)+,rt_vf
	sf	s2_ticking
	st	rt_rdnmi
	bsr	s2_picture
	movem.l	(sp)+,d0-d7/a0-a6
	move.w	(sp)+,sr
	rts

	ifne	S2_TICKS
; A test: the NMI, mode, sub-mode and stage, each time one of these changes
s2_tell:
	movem.l	d0-d7/a0-a6,-(sp)
	moveq	#0,d7
	move.b	smkx_wram+S2_MODE,d7
	lsl.w	#8,d7
	move.b	smkx_wram+S2_SUB,d7
	swap	d7
	move.b	smkx_wram+S2_STAGENO,d7
	cmp.l	s2_told,d7
	beq.s	.x
	move.l	d7,s2_told
	move.l	d7,-(sp)
	lea	s2_m_mode,a0
	bsr	rt_print
	move.l	rt_nmis,d7
	bsr	rt_print_hex8
	lea	msg_sp,a0
	bsr	rt_print
	move.l	(sp)+,d7
	bsr	rt_print_hex8
	lea	msg_nl,a0
	bsr	rt_print
.x:	movem.l	(sp)+,d0-d7/a0-a6
	rts
	section	bss,bss
	cnop	0,4
s2_told:	ds.l	1
	section	data,data
s2_m_mode:	dc.b	"S2 mode ",0
	even
	section	text,code
	endif

; The pipe has the machine
s2_take:
	move.w	#$2700,sr
	move.l	#s2_vbl,VBL_VECTOR.w
	move.w	$ffff8266.w,s2_vid+0
	move.w	$ffff820a.w,s2_vid+2
	move.l	$ffff820e.w,s2_vid+4
	move.l	$ffff8264.w,s2_vid+8
	move.l	$ffff82c0.w,s2_vid+12
	movem.l	$ffff8282.w,d0-d3
	movem.l	d0-d3,s2_vid+16
	movem.l	$ffff82a2.w,d0-d3
	movem.l	d0-d3,s2_vid+32
	move.w	$ffff8930.w,s2_vid+48
	move.w	#$2300,sr
	move.l	#s2_black,d0		; nothing until there is a picture
	addi.l	#255,d0
	clr.b	d0
	tst.b	vid_active
	beq.s	.nv
	bsr	vid_set_base
.nv:	bsr	s2_video
	bsr	s2_pipe_boot
	clr.l	s2_n
	st	s2_fresh
	st	s2_on
	ifne	S2_FROM			; a test: the stage from S2ST00.BIN on, if it is there
	bsr	s2_load
	endif
	bra	s2l_start

; and the normal program has it again
	xref	smkx_ppu_lost
	ifne	SMKX_LC
	xref	smkx_lc_busy
	endif
s2_give:
.all:	moveq	#1,d1			; what the DSP still has
	bsr	s2_pipe_wait
	move.l	a0,d0
	bne.s	.all
	bsr	s2_pipe_off
	move.w	#$2700,sr
	bsr	rt_m7_stop
	move.w	s2_vid+48,$ffff8930.w
	tst.b	vid_active
	beq.s	.nv
	movem.l	s2_vid+16,d0-d3
	movem.l	d0-d3,$ffff8282.w
	movem.l	s2_vid+32,d0-d3
	movem.l	d0-d3,$ffff82a2.w
	move.l	s2_vid+12,$ffff82c0.w
	move.l	s2_vid+8,$ffff8264.w
	move.l	s2_vid+4,$ffff820e.w
	clr.w	$ffff8266.w
	move.w	s2_vid+0,$ffff8266.w
	move.w	s2_vid+2,$ffff820a.w
	move.l	rt_screen,d0
	bsr	vid_set_base
.nv:	jsr	smkx_ppu_lost
	lea	rt_vr_dirty,a0
	moveq	#-1,d0
	move.l	d0,(a0)+
	move.l	d0,(a0)+
	move.l	d0,(a0)+
	move.l	d0,(a0)+
	sf	s2_on
	sf	s2_want
	sf	rt_in_frame
	move.l	#rt_vbl,VBL_VECTOR.w
	move.w	#$2300,sr
	rts

	section	bss,bss
	cnop	0,4
s2_vid:		ds.b	50
s2_age:		ds.w	1		; V-blanks of a tick that waits for one
s2_want:	ds.b	1		; stage 2 has begun: the normal renderer ends
s2_begun:	ds.b	1
s2_ticking:	ds.b	1
	cnop	0,4
s2_black:	ds.b	256+4096
	section	text,code
