; s2_rt.s: stage 2 on its own (Makefile AXLX_S2=1), included by smkx_rt.s.
;
; The game's main loop ($008CF2) calls rt_mark_s2 once per pass
; (tools/smkx/marks.txt).  The harness (AXLX_S2=1) takes it over there: it
; loads captured states of the stage (S2ST00.BIN, S2ST01.BIN, ... next to the
; program; tools/s9x_play.cpp -ticks writes them, they are ROM-derived and
; stay in build/), runs S2_TICKS game ticks from each - the same calls the VBL
; handler makes, but one after the other and with no renderer - and prints
; what each took.  The memory afterwards goes to S2OUTnn.BIN, to be compared
; with the SNES's after the same number of ticks (tools/s2_ticks.py).
;
; S2_DRAW=2 also draws after every second tick, as the game will be shown: the
; raster interrupts run after each tick (their writes are the split lines), then
; the picture is made with the DSP's lists (src/s2_pic.c, s2_walk.s), the DSP a
; picture behind.  The last one goes to S2PXnn.BIN (256 x 224 RGB565).

	ifnd	S2_TICKS
S2_TICKS	equ	60
	endif
	ifnd	S2_PROF
S2_PROF		equ	0		; 1: PC samples while a tick runs, S2PCnn.BIN
	endif
	ifnd	S2_DRAW
S2_DRAW		equ	0
	endif
	ifnd	S2_LIVE
S2_LIVE		equ	0		; 1: pictures and ticks as the game is played (s2_live.s; needs S2_DRAW 2)
	endif
	ifnd	S2_LAYER
S2_LAYER	equ	0
	endif
	ifnd	S2_APUDUMP
S2_APUDUMP	equ	0		; 1: the SPC700 and a sum of its memory at the end (tests)
	endif
S2_PITCH	equ	1024		; src/s2_types.h
S2_SAMPLES	equ	8000		; 16 bytes each
S2_STATE	equ	198488		; bytes of a state file
S2_MEM		equ	$20000+$10000+512+544

	section	text,code

	xdef	rt_mark_s2
	ifne	S2_PLAY
	include	"s2_play.s"
	else
rt_mark_s2:
	move.w	sr,-(sp)
	movem.l	d0-d7/a0-a6,-(sp)
	tst.b	s2_on
	bne.s	.again
	st	s2_on
	move.w	#$2700,sr
	move.l	#s2_vbl,VBL_VECTOR.w	; count VBLs, nothing else
	move.w	#$2300,sr
	ifne	S2_DRAW
	bsr	s2_video
	endif
	ifeq	S2_DRAW-2
	bsr	s2_pipe_boot
	endif
	bra	.load
.again:	; back from a pass of the main loop: sound queue and decompressor
	bsr	rt_now
	sub.l	s2_t,d0
	add.l	d0,s2_t_main
	cmp.l	s2_t_mainmax,d0
	bls.s	.nm
	move.l	d0,s2_t_mainmax
.nm:	addq.l	#1,s2_n
	cmpi.l	#S2_TICKS,s2_n
	bcs	.tick
	ifne	S2_LIVE
	bsr	s2l_report
	endif
	bsr	s2_report
.load:	bsr	s2_load
	ifne	S2_LIVE
	move.l	d0,-(sp)
	bsr	s2l_start
	move.l	(sp)+,d0
	endif
	tst.l	d0
	beq.s	.tick
	lea	s2_m_end,a0
	bsr	rt_print
	moveq	#0,d7
	bra	rt_exit

.tick:	move.w	s2_pad,d7		; the joypad as the capture held it
	move.b	d7,rt_io+$2218
	lsr.w	#8,d7
	move.b	d7,rt_io+$2219
	move.b	#$3,smkx_wram+$5E	; -hold 5E=3,376=80: never dying
	move.b	#$80,smkx_wram+$376
	st	rt_rdnmi
	ifne	S2_LIVE
	bsr	s2l_flags
	endif
	ifne	S2_PROF
	bsr	s2_prof_on
	endif
	bsr	rt_now
	move.l	d0,s2_t
	bsr	s2_hdma_keep
	movem.l	(sp),d0-d7/a0-a6
	bsr	rt_entry_regs
	subq.l	#4,a6
	move.b	rt_vf,-(sp)
	jsr	smkx_nmi
	move.b	(sp)+,rt_vf
	st	rt_rdnmi
	bsr	rt_now
	ifne	S2_PROF
	ifeq	S2_DRAW
	clr.b	$fffffa19.w		; timer A stopped
	endif
	endif
	move.l	s2_t,d1
	move.l	d0,s2_t
	sub.l	d1,d0
	move.l	s2_n,d1
	lea	s2_times,a0
	move.l	d0,(a0,d1.l*4)
	add.l	d0,s2_t_nmi
	ifne	S2_DRAW
	bsr	s2_picture
	ifne	S2_PROF
	clr.b	$fffffa19.w
	endif
	bsr	rt_now
	move.l	d0,s2_t
	endif
	move.l	s2_n,d1			; the last tick's memory, before the main
	addq.l	#1,d1			; loop runs on
	cmpi.l	#S2_TICKS,d1
	bne	.go
	bsr	s2_save
	ifeq	S2_DRAW-2
	bsr	s2_pipe_last
	endif
	ifne	S2_DRAW
	bsr	s2_save_picture
	endif
	ifne	S2_PROF
	bsr	s2_prof_save
	endif
	bsr	rt_now
	move.l	d0,s2_t
.go:	movem.l	(sp)+,d0-d7/a0-a6
	move.w	(sp)+,sr
	rts
	endif

	ifne	S2_DRAW
	xref	s2_frame,s2_stat
	xdef	s2_regs,s2_ofs,s2_m7,s2_hdma
; True colour, 256 x 224, lines S2_PITCH bytes apart (the timings are
; rt_video_on's under SMKX_TC).
s2_video:
	tst.b	vid_active
	beq	.x
	cmpi.w	#2,vid_monitor
	beq.s	.vga
	move.l	#$00c70076,$ffff8282.w
	move.l	#$003f001e,$ffff8286.w
	move.l	#$007600ab,$ffff828a.w
	move.l	#$0271021f,$ffff82a2.w
	move.l	#$005f005f,$ffff82a6.w
	move.l	#$021f026b,$ffff82aa.w
	move.w	#$0200,$ffff820a.w
	move.w	#$0185,$ffff82c0.w
	clr.w	$ffff8266.w
	move.w	#$0100,$ffff8266.w
	clr.w	$ffff82c2.w
	bra.s	.common
.vga:	move.l	#$00fc00a9,$ffff8282.w
	move.l	#$002502f3,$ffff8286.w
	move.l	#$00a800c0,$ffff828a.w
	move.l	#$041903cf,$ffff82a2.w
	move.l	#$004d004b,$ffff82a6.w
	move.l	#$03cb0415,$ffff82aa.w
	move.w	#$0200,$ffff820a.w
	move.w	#$0182,$ffff82c0.w
	clr.w	$ffff8266.w
	move.w	#$0100,$ffff8266.w
	move.w	#5,$ffff82c2.w
.common:
	clr.w	$ffff8264.w
	move.w	#(S2_PITCH-512)/2,$ffff820e.w
	move.w	#256,$ffff8210.w
	clr.l	$ffff9800.w
	move.w	$ffff8288.w,s2_hdb
	move.w	$ffff8288.w,s2_hdbnext
.x:	rts

; The page's first pixel, d0, from the next V-blank on.  The Videl starts at a long
; word: at an odd pixel the display starts one pixel earlier instead (HDB, as F030Arcade's
; nemesis does), which the V-blank sets, because HDB counts at once.  Changes d0/d1.
s2_show:
	move.w	sr,-(sp)
	move.w	#$2700,sr
	move.l	d0,d1
	lsr.l	#1,d1
	andi.w	#1,d1
	neg.w	d1
	add.w	s2_hdb,d1
	move.w	d1,s2_hdbnext
	andi.b	#$fc,d0
	bsr	vid_set_base
	move.w	(sp)+,sr
	rts

; Before a tick: the HDMA channels (1 to 7) as its picture has them.  What the game writes there
; later in the tick, the tables it has just made ($04B9D3), counts from the next picture on.
s2_hdma_keep:
	lea	rt_io+$2310,a0
	lea	s2_hdma+$10,a1
	moveq	#$70/4-1,d0
.k:	move.l	(a0)+,(a1)+
	dbra	d0,.k
	rts

; After a tick: the registers as the V-blank left them, the frame's raster
; interrupts, and after every second tick the picture.
s2_picture:
	lea	rt_io+$100,a0
	lea	s2_regs,a1
	moveq	#64/4-1,d0
.r:	move.l	(a0)+,(a1)+
	dbra	d0,.r
	lea	rt_bgofs,a0		; and rt_m7, rt_m7ofs behind it
	lea	s2_ofs,a1
	moveq	#32/4-1,d0
.o:	move.l	(a0)+,(a1)+
	dbra	d0,.o
	clr.w	rt_nirqlog
	bsr	rt_now
	move.l	d0,s2_t
	bsr	s2_irqs
	bsr	rt_now
	move.l	d0,d1
	sub.l	s2_t,d1
	add.l	d1,s2_t_irq
	ifne	S2_LIVE
	bra	s2l_ticked
	endif
	btst	#0,s2_n+3
	beq.s	.x
	move.l	d0,s2_t
	ifeq	S2_DRAW-2
	bsr	s2_pipe_next
	else
	jsr	s2_frame
	move.l	d0,s2_shown
	endif
	tst.b	vid_active
	beq.s	.nv
	bsr	s2_show
.nv:	bsr	rt_now
	sub.l	s2_t,d0
	move.l	s2_n,d1
	lsr.l	#1,d1
	lea	s2_draws,a0
	move.l	d0,(a0,d1.l*4)
	ifeq	S2_DRAW-2
	lea	s2p_stat,a0
	else
	lea	s2_stat,a0		; what the renderer counted, summed
	endif
	lea	s2_sum,a1
	moveq	#S2_STATS-1,d1
.s:	move.l	(a0)+,d0
	add.l	d0,(a1)+
	dbra	d1,.s
.x:	rts
	ifeq	S2_DRAW-2
S2_STATS	equ	9		; longs in struct s2p_stat
S2_SKIP	equ	4		; pictures left out of the pipe's times (tools/s2_ticks.py --skip)
	include	"s2_walk.s"
	ifne	S2_LIVE
	include	"s2_live.s"
	endif

	xref	s2p_left_out,s2p_stat,s2p_origin,s2_clean_off,s2p_shift,s2p_shift_from
	xdef	s2_fresh
; A picture: its commands go out, then the last one's list is taken when the DSP
; is done with it and walked while the DSP works on this one.
s2_pipe_next:
	bsr	rt_now
	move.l	d0,d2
	move.l	s2p_origin,s2_from
	move.l	s2p_shift,s2_moves
	move.l	s2p_shift_from,s2_moves+4
	move.l	s2_next,s2_shows
	bsr	s2_pipe_room
	jsr	s2_frame
	move.l	d0,s2_next
	bsr	s2_pipe_go
	bsr	rt_now
	cmpi.l	#2*S2_SKIP+1,s2_n		; the first pictures do not count
	bhi.s	.sum
	clr.l	s2_t_wait
	clr.l	s2_t_prep
	clr.l	s2_t_walk
	clr.l	s2_t_words
	move.l	d0,d2
	lea	s2_sum,a1
	moveq	#S2_STATS-1,d1
.cs:	clr.l	(a1)+
	dbra	d1,.cs
.sum:	move.l	d0,-(sp)
	sub.l	d2,d0
	add.l	d0,s2_t_prep
	moveq	#2,d1
	bsr	s2_pipe_wait
	move.l	a0,s2_have
	move.l	d0,s2_words
	bsr	rt_now
	move.l	d0,d2
	sub.l	(sp)+,d0
	add.l	d0,s2_t_wait
	bra.s	s2_pipe_walk
; The last list, with nothing after it
s2_pipe_last:
	moveq	#1,d1
	bsr	s2_pipe_wait
	move.l	a0,s2_have
	move.l	d0,s2_words
	move.l	s2p_origin,s2_from
	move.l	s2p_shift,s2_moves
	move.l	s2p_shift_from,s2_moves+4
	move.l	s2_next,s2_shows
	bsr	rt_now
	move.l	d0,d2
s2_pipe_walk:
	tst.l	s2_have
	beq.s	.x
	bsr	s2_shift
	movec	cacr,d0			; the list came by DMA
	ori.w	#$0800,d0
	movec	d0,cacr
	movea.l	s2_have,a0
	movea.l	a0,a3
	movea.l	s2_from,a1
	move.l	s2_clean_off,d7
	bsr	s2_walk
	cmp.l	s2_words,d0
	beq.s	.ok
	addq.l	#1,s2_t_bad
.ok:	move.l	s2_words,d0
	add.l	d0,s2_t_words
	move.l	s2_shows,s2_shown
	bsr	rt_now
	sub.l	d2,d0
	add.l	d0,s2_t_walk
.x:	rts
	section	bss,bss
	cnop	0,4
s2_have:	ds.l	1		; the list that is there,
s2_words:	ds.l	1		; its words,
s2_from:	ds.l	1		; where it starts in the page
s2_shows:	ds.l	1		; and the picture's first pixel
s2_next:	ds.l	1		; that of the picture the DSP has
s2_t_wait:	ds.l	1	; (these five in this order: s2_report)
s2_t_prep:	ds.l	1
s2_t_walk:	ds.l	1
s2_t_words:	ds.l	1
s2_t_bad:	ds.l	1
s2_fresh:	ds.b	1
	even
	section	text,code
	else
S2_STATS	equ	14		; longs in struct s2_stat
	endif

; The frame's V-count interrupts in line order, as rt_vbl runs them.
s2_irqs:
	clr.w	rt_irqline
	moveq	#IRQ_CHAIN_MAX-1,d7
	move.w	d7,rt_irqleft
.irq:	move.b	rt_nmitimen,d7
	andi.b	#$30,d7
	beq.s	.x
	moveq	#0,d7
	move.b	rt_io+$220A,d7
	andi.w	#1,d7
	lsl.w	#8,d7
	move.b	rt_io+$2209,d7
	addq.w	#1,d7
	cmp.w	rt_irqline,d7
	bls.s	.x
	cmpi.w	#262,d7
	bcc.s	.x
	move.w	d7,rt_irqline
	st	rt_timeup
	st	rt_logging
	bsr	rt_entry_regs
	subq.l	#4,a6
	move.b	rt_vf,-(sp)
	jsr	smkx_irq
	move.b	(sp)+,rt_vf
	sf	rt_logging
	subq.w	#1,rt_irqleft
	bpl.s	.irq
.x:	rts

s2_save_picture:
	movea.l	s2_shown,a0
	lea	s2_buf,a1
	move.w	#224-1,d1
.l:	moveq	#512/4-1,d0
.c:	move.l	(a0)+,(a1)+
	dbra	d0,.c
	lea	S2_PITCH-512(a0),a0
	dbra	d1,.l
	pea	(256*224*2).l
	pea	s2_buf
	pea	s2_pix
	jsr	rt_dump
	lea	12(sp),sp
	rts
	endif

	ifne	S2_PROF
; Timer A, 2457600 / 16 / 61 = 2518 Hz: the interrupted PC and the three longs
; on top of its stack (a runtime helper's caller is one of them).
s2_prof_on:
	ifne	S2_DRAW			; the first pictures draw everything
	cmpi.l	#8,s2_n
	bcs.s	.x
	endif
	move.l	#s2_sample,$134.w
	bset	#5,$fffffa07.w
	bset	#5,$fffffa13.w
	move.b	#61,$fffffa1f.w
	move.b	#3,$fffffa19.w
.x:	rts
s2_prof_save:
	move.l	#start,s2_samp-4	; where the text is, then the samples
	move.l	s2_nsamp,d0
	lsl.l	#4,d0
	addq.l	#4,d0
	move.l	d0,-(sp)
	pea	s2_samp-4
	pea	s2_pcs
	jsr	rt_dump
	lea	12(sp),sp
	clr.l	s2_nsamp
	rts
s2_sample:
	movem.l	d0/a0,-(sp)
	move.l	s2_nsamp,d0
	cmpi.l	#S2_SAMPLES,d0
	bcc.s	.full
	addq.l	#1,s2_nsamp
	lsl.l	#4,d0
	lea	s2_samp,a0
	adda.l	d0,a0
	move.l	8+2(sp),(a0)+
	move.l	8+8(sp),(a0)+
	move.l	8+12(sp),(a0)+
	move.l	8+16(sp),(a0)+
.full:	movem.l	(sp)+,d0/a0
	bclr	#5,$fffffa0f.w		; software end of interrupt
	rte
	endif

s2_vbl:	addq.l	#1,rt_vblcount
	tst.b	vid_active
	beq.s	.nohdb
	move.w	s2_hdbnext,$ffff8288.w
.nohdb:
	ifne	S2_LIVE
	move.l	d0,-(sp)
	bsr	rt_now
	move.l	d0,s2l_vbl_at
	move.l	(sp)+,d0
	endif
	ifne	S2_PLAY
	; A tick that waits for the next V-blank gets its NMI (rt_vbl's .busy)
	tst.b	s2_ticking
	beq.s	.old
	tst.b	rt_idled
	beq.s	.old
	tst.b	rt_nmitimen
	bpl.s	.old
	tst.w	smkx_wram+$38		; the game's own: inside its NMI
	beq.s	.old
	addq.w	#1,s2_age
	cmpi.w	#3,s2_age
	bcs.s	.old
	movem.l	d0-d7/a0-a6,-(sp)
	sf	rt_idled
	sf	s2_ticking
	st	rt_rdnmi
	addq.l	#1,rt_nmis
	bsr	rt_entry_regs
	subq.l	#4,a6
	move.b	rt_vf,-(sp)
	jsr	smkx_nmi
	move.b	(sp)+,rt_vf
	st	rt_rdnmi
	st	s2_ticking
	movem.l	(sp)+,d0-d7/a0-a6
.old:
	endif
	move.l	rt_old_vbl,-(sp)
	rts

; The next state file into the machine.  d0 = 0, or -1 when there is none.
; The saved registers of rt_mark_s2 stay the main loop's own: S, D and the
; data bank are the same at every pass (checked).
s2_load:
	move.w	s2_file,d0
	bsr	s2_name
	clr.w	-(sp)
	pea	s2_in
	move.w	#$3d,-(sp)		; Fopen
	trap	#1
	addq.l	#8,sp
	tst.l	d0
	bmi	.none
	move.w	d0,d7
	pea	s2_buf
	move.l	#S2_STATE,-(sp)
	move.w	d7,-(sp)
	move.w	#$3f,-(sp)		; Fread
	trap	#1
	lea	12(sp),sp
	move.l	d0,d6
	move.w	d7,-(sp)
	move.w	#$3e,-(sp)		; Fclose
	trap	#1
	addq.l	#4,sp
	cmpi.l	#S2_STATE,d6
	bne	.none
	addq.w	#1,s2_file
	lea	s2_buf+4,a0
	move.w	6(a0),d0		; S: must be the one the loop has here
	ror.w	#8,d0
	move.l	a6,d1
	sub.l	#smkx_wram,d1
	cmp.w	d0,d1
	bne.s	.differ
	move.b	10(a0),d0		; and its data bank and D
	cmp.b	rt_dbr,d0
	bne.s	.differ
	move.w	8(a0),d0
	or.w	rt_dreg,d0
	beq.s	.sok
.differ:
	lea	s2_m_s,a0
	bsr	rt_print
	bra	.none
.sok:	move.w	12(a0),d0
	ror.w	#8,d0
	move.w	d0,s2_pad
	lea	16(a0),a0
	lea	smkx_wram,a1
	move.l	#$20000/4,d0
	bsr	s2_copy
	lea	rt_vram,a1
	move.l	#$10000/4,d0
	bsr	s2_copy
	lea	rt_cgram,a1
	move.l	#512/4,d0
	bsr	s2_copy
	lea	rt_oam,a1
	move.l	#544/4,d0
	bsr	s2_copy
	lea	rt_io+$100,a1
	move.l	#256/4,d0
	bsr	s2_copy
	lea	rt_io+$2200,a1
	move.l	#512/4,d0
	bsr	s2_copy
	move.b	rt_io+$2200,rt_nmitimen
	lea	rt_bgofs,a1
	moveq	#8-1,d0
.ofs:	move.w	(a0)+,d1
	ror.w	#8,d1
	move.w	d1,(a1)+
	dbra	d0,.ofs
	lea	rt_m7,a1
	moveq	#6-1,d0
.m7:	move.w	(a0)+,d1
	ror.w	#8,d1
	move.w	d1,(a1)+
	dbra	d0,.m7
	clr.l	s2_n
	clr.l	s2_t_nmi
	clr.l	s2_t_irq
	clr.l	s2_t_main
	clr.l	s2_t_mainmax
	ifeq	S2_DRAW-2
	st	s2_fresh
	endif
	moveq	#0,d0
	rts
.none:	moveq	#-1,d0
	rts

s2_copy:
	move.l	(a0)+,(a1)+
	subq.l	#1,d0
	bne.s	s2_copy
	rts

; d0.w = number: S2STnn.BIN and S2OUTnn.BIN.
s2_name:
	ext.l	d0
	divu.w	#10,d0
	addi.b	#'0',d0
	move.b	d0,s2_in+4
	move.b	d0,s2_out+5
	move.b	d0,s2_pcs+4
	move.b	d0,s2_pix+4
	swap	d0
	addi.b	#'0',d0
	move.b	d0,s2_in+5
	move.b	d0,s2_out+6
	move.b	d0,s2_pcs+5
	move.b	d0,s2_pix+5
	rts

s2_save:
	lea	s2_buf,a1
	lea	smkx_wram,a0
	move.l	#$20000/4,d0
	bsr	s2_copy
	lea	rt_vram,a0
	move.l	#$10000/4,d0
	bsr	s2_copy
	lea	rt_cgram,a0
	move.l	#512/4,d0
	bsr	s2_copy
	lea	rt_oam,a0
	move.l	#544/4,d0
	bsr	s2_copy
	pea	(S2_MEM).l
	pea	s2_buf
	pea	s2_out
	jsr	rt_dump
	lea	12(sp),sp
	rts

; One line per state: file, ticks, the NMIs' and the main loop's total time,
; the longest main loop pass, then every tick's time (rt_now units, 1/38400 s).
s2_report:
	ifne	S2_APUDUMP
	movem.l	d0-d1/a0-a1,-(sp)
	jsr	smkx_apu_dump
	movem.l	(sp)+,d0-d1/a0-a1
	endif
	lea	s2_m_state,a0
	bsr	rt_print
	moveq	#0,d7
	move.w	s2_file,d7
	subq.w	#1,d7
	bsr	rt_print_hex8
	lea	s2_t_nmi,a1
	moveq	#3-1,d5
.v:	lea	msg_sp,a0
	bsr	rt_print
	move.l	(a1)+,d7
	bsr	rt_print_hex8
	dbra	d5,.v
	lea	s2_m_ticks,a0
	bsr	rt_print
	lea	s2_times,a1
	move.w	#S2_TICKS-1,d5
.t:	lea	msg_sp,a0
	bsr	rt_print
	move.l	(a1)+,d7
	bsr	rt_print_hex8
	dbra	d5,.t
	ifne	S2_DRAW
	lea	msg_nl,a0
	bsr	rt_print
	lea	s2_m_draw,a0		; the interrupts' time, then every picture's
	bsr	rt_print
	move.l	s2_t_irq,d7
	bsr	rt_print_hex8
	lea	s2_draws,a1
	move.w	#S2_TICKS/2-1,d5
.d:	lea	msg_sp,a0
	bsr	rt_print
	move.l	(a1)+,d7
	bsr	rt_print_hex8
	dbra	d5,.d
	lea	msg_nl,a0
	bsr	rt_print
	ifeq	S2_DRAW-2
	lea	s2_m_pipe,a0
	bsr	rt_print
	lea	s2_t_wait,a1
	moveq	#5-1,d5
.p:	lea	msg_sp,a0
	bsr	rt_print
	move.l	(a1),d7
	clr.l	(a1)+
	bsr	rt_print_hex8
	dbra	d5,.p
	lea	msg_nl,a0
	bsr	rt_print
	endif
	lea	s2_m_stat,a0
	bsr	rt_print
	lea	s2_sum,a1
	moveq	#S2_STATS-1,d5
.u:	lea	msg_sp,a0
	bsr	rt_print
	move.l	(a1),d7
	clr.l	(a1)+
	bsr	rt_print_hex8
	dbra	d5,.u
	endif
	lea	msg_nl,a0
	bra	rt_print

	section	data,data
s2_in:		dc.b	"S2ST00.BIN",0
s2_out:		dc.b	"S2OUT00.BIN",0
s2_pcs:		dc.b	"S2PC00.BIN",0
s2_pix:		dc.b	"S2PX00.BIN",0
s2_m_draw:	dc.b	"S2 draw ",0
s2_m_stat:	dc.b	"S2 stat",0
s2_m_pipe:	dc.b	"S2 pipe",0
s2_m_state:	dc.b	"S2 state ",0
s2_m_ticks:	dc.b	" ticks",0
s2_m_end:	dc.b	"S2 done",13,10,0
s2_m_s:		dc.b	"S2 the state's S, D or data bank is not the main loop's",13,10,0
	even
	section	bss,bss
	cnop	0,4
s2_n:		ds.l	1
s2_t:		ds.l	1
s2_t_nmi:	ds.l	1	; (these three in this order: s2_report)
s2_t_main:	ds.l	1
s2_t_mainmax:	ds.l	1
s2_times:	ds.l	S2_TICKS
s2_t_irq:	ds.l	1
s2_shown:	ds.l	1
s2_draws:	ds.l	S2_TICKS/2+1
s2_sum:		ds.l	32
s2_ofs:		ds.w	8		; (as rt_bgofs, rt_m7 and rt_m7ofs)
s2_m7:		ds.w	8
s2_regs:	ds.b	64
s2_hdma:	ds.b	$80
s2_file:	ds.w	1
s2_hdb:		ds.w	1		; the mode's HDB,
s2_hdbnext:	ds.w	1		; and the one for the page that is shown next
s2_pad:		ds.w	1
s2_on:		ds.b	1
	cnop	0,4
	ifne	S2_PROF
s2_nsamp:	ds.l	1
		ds.l	1
s2_samp:	ds.b	S2_SAMPLES*16
	endif
s2_buf:		ds.b	S2_STATE+4
	section	text,code
