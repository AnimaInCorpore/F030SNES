; DSP1NTST.TOS: glue for src/dsp1ntest.c, which compares the DSP-1 commands
; in 68030 code (falcon/smkx_dsp1n.s) with the C ones (src/dsp1_native.c).
; Prints over NatFeats.

	xref	dsp1ntest_main
	xdef	t_print,t_hex,t_asm,upd_ram,upd_rom,dsp1n_in,dsp1n_out

	section	text,code
start:
	lea	stack_top,sp
	clr.l	-(sp)
	move.w	#$20,-(sp)		; Super(0)
	trap	#1
	addq.l	#6,sp
	pea	nf_name
	bsr	nf_id
	addq.l	#4,sp
	move.l	d0,nf_stderr
	jsr	dsp1ntest_main
	move.w	d0,-(sp)
	move.w	#$4c,-(sp)
	trap	#1

; int t_asm(unsigned cmd): the 68030 code on dsp1n_in/upd_ram; 0 = it took it.
t_asm:	move.l	4(sp),d0
	movem.l	d2-d7/a2-a6,-(sp)
	cmpi.w	#4,d0
	beq.s	.tri
	bsr	dsp1n_project
	tst.w	d0
	bne.s	.x
	bsr	dsp1n_settle
	bra.s	.x
.tri:	bsr	dsp1n_triangle
.x:	movem.l	(sp)+,d2-d7/a2-a6
	ext.l	d0
	rts

t_print:
	move.l	4(sp),a0
	bra	print

t_hex:	movem.l	d2,-(sp)
	move.l	8(sp),d0
	lea	hexbuf+8,a0
	clr.b	(a0)
	moveq	#7,d1
.dig:	move.b	d0,d2
	andi.b	#$f,d2
	cmpi.b	#10,d2
	bcs.s	.num
	addi.b	#'A'-10-'0',d2
.num:	addi.b	#'0',d2
	move.b	d2,-(a0)
	lsr.l	#4,d0
	dbra	d1,.dig
	bsr	print
	movem.l	(sp)+,d2
	rts

nf_id:	dc.w	$7300
	rts
nf_call:
	dc.w	$7301
	rts
print:	move.l	a0,-(sp)
	move.l	nf_stderr,-(sp)
	bsr.s	nf_call
	addq.l	#8,sp
	rts

UPD_NATIVE	equ	1
UPD_HLE		equ	0
SMKX_DIAG	equ	1
	include	'smkx_upd.s'
rt_upd_trap:
rt_now:	moveq	#0,d0
	rts

	section	bss,bss
rt_t_dsp1:	ds.l	1
rt_t_vbl:	ds.l	1
rt_n_hle:	ds.l	1
rt_t_hle:	ds.l	1
rt_dspwrites:	ds.l	1
nf_stderr:	ds.l	1
hexbuf:		ds.b	12
		ds.b	8192
stack_top:
	section	data,data
nf_name:	dc.b	"NF_STDERR",0
	even
