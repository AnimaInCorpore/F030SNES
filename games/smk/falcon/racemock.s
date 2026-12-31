; RACEMOCK.TOS: glue for src/racemock.c (analysis/race-true-colour.md, "The
; mock-up"). Boots falcon/dsp/racemock.asm, routes DSP transmit -> DMA record
; (handshake, four tracks, 32 MHz), sets 256 x 240 in true colour, reads the
; keyboard, and runs the code the DSP writes. Video, keyboard and the way the
; code is run safely follow F030TREX's torus (TREX/torus/torus.s).
;
; RM_CHECK: the test build (it prints over NatFeats, which only an emulator
; has).

	xref	racemock_main
	xdef	rm_run,rm_flush,rm_record,rm_recorded,rm_video,rm_base
	xdef	rm_keys,rm_leave,rm_again,rm_print,rm_file
	xdef	rm_data,rm_ext,rm_ext_end

xb	macro
	move.w	#\1,-(sp)
	trap	#14
	endm

	section	text,code
start:
	lea	stack_top,sp
	ifd	RM_CHECK
	pea	nf_name
	bsr	nf_id
	addq.l	#4,sp
	move.l	d0,nf_stderr
	endc
	move.w	#89,-(sp)		; VgetMonitor: 0 = ST monochrome
	trap	#14
	addq.l	#2,sp
	move.w	d0,monitor
	lea	msg_monitor,a0
	tst.w	d0
	beq	refuse
	xb	104			; Dsp_Lock
	addq.l	#2,sp
	lea	msg_dsp,a0
	tst.w	d0
	bne	refuse
	; Dsp_ExecBoot(image, words, ability) -- must be called from user mode
	move.w	#1,-(sp)
	move.l	#KERNEL_WORDS,-(sp)
	pea	kernel
	xb	110
	lea	12(sp),sp
	bsr	sound_claim
	lea	msg_sound,a0
	tst.w	d0
	bne	refuse_dsp
	clr.l	-(sp)
	move.w	#$20,-(sp)		; Super(0)
	trap	#1
	addq.l	#6,sp
	move.l	d0,old_ssp
	bsr	keys_open
	jsr	racemock_main
	move.w	d0,result
	bsr	video_close
	bsr	keys_close
	move.l	old_ssp,-(sp)
	move.w	#$20,-(sp)
	trap	#1
	addq.l	#6,sp
	bsr	sound_release
	xb	105			; Dsp_Unlock
	addq.l	#2,sp
	lea	msg_stopped,a0
	move.w	result,d0
	bne.s	refuse
	clr.w	-(sp)
	trap	#1
refuse_dsp:
	move.l	a0,-(sp)
	xb	105
	addq.l	#2,sp
	move.l	(sp)+,a0
refuse:
	pea	(a0)
	move.w	#9,-(sp)		; Cconws
	trap	#1
	addq.l	#6,sp
	ifnd	RM_CHECK
	move.w	#7,-(sp)		; Crawcin
	trap	#1
	addq.l	#2,sp
	endc
	move.w	#1,-(sp)
	move.w	#$4c,-(sp)
	trap	#1

; ---------------------------------------------------------------------------
; The DSP's code
; ---------------------------------------------------------------------------
; uint16_t *rm_run(const uint16_t *code, uint16_t *to, const uint32_t *regs):
; the colours into d0-d7/a0-a5, a6 to the first pixel, then the code, which
; ends in rts; its first unit is padding. Returns where a6 ended.
rm_run:
	movem.l	d2-d7/a2-a6,-(sp)
	movem.l	48(sp),a0/a6		; code, to
	move.l	56(sp),a1
	pea	.back(pc)
	pea	2(a0)
	movem.l	(a1),d0-d7/a0-a5
	rts				; into the code
.back:	move.l	a6,d0
	movem.l	(sp)+,d2-d7/a2-a6
	move.l	d0,a0
	rts

; void rm_flush(void): empties both caches; the DMA writes past them
rm_flush:
	movec	cacr,d0
	ori.w	#$0808,d0
	movec	d0,cacr
	rts

; void rm_record(uint16_t *buf, uint32_t bytes): one-shot record window
rm_record:
	move.l	4(sp),d0
	move.l	8(sp),a0
	add.l	d0,a0			; the end
	move.b	$ffff8901.w,d1
	andi.b	#$8f,d1
	ori.b	#$80,d1			; the record registers
	move.b	d1,$ffff8901.w
	swap	d0
	move.b	d0,$ffff8903.w
	swap	d0
	move.w	d0,-(sp)
	move.b	(sp)+,$ffff8905.w
	move.b	d0,$ffff8907.w
	move.l	a0,d0
	swap	d0
	move.b	d0,$ffff890f.w
	swap	d0
	move.w	d0,-(sp)
	move.b	(sp)+,$ffff8911.w
	move.b	d0,$ffff8913.w
	ori.b	#$10,d1
	move.b	d1,$ffff8901.w
	rts

; uint8_t *rm_recorded(void): stops the record window; how far it came
rm_recorded:
	andi.b	#$8f,$ffff8901.w
	moveq	#0,d0
	move.b	$ffff8909.w,d0
	swap	d0
	move.b	$ffff890b.w,d0
	lsl.w	#8,d0
	move.b	$ffff890d.w,d0
	move.l	d0,a0
	rts

; ---------------------------------------------------------------------------
; Sound system: the DSP -> DMA record route
; ---------------------------------------------------------------------------
sound_claim:				; d0 = 0 if it is ours
	xb	128			; Locksnd
	addq.l	#2,sp
	cmpi.w	#1,d0
	bne	.fail
	clr.w	-(sp)
	xb	136			; Buffoper(0)
	addq.l	#4,sp
	move.w	#1,-(sp)
	xb	132			; Setmode(STEREO16)
	addq.l	#4,sp
	move.w	#3,-(sp)
	move.w	#3,-(sp)
	xb	133			; Settracks(4 play, 4 record)
	addq.l	#6,sp
	clr.w	-(sp)
	xb	134			; Setmontracks(0)
	addq.l	#4,sp
	clr.w	-(sp)
	move.w	#1,-(sp)
	xb	137			; Dsptristate(xmit on)
	addq.l	#6,sp
	clr.w	-(sp)			; handshake
	move.w	#1,-(sp)		; prescale 1
	move.w	#2,-(sp)		; 32 MHz
	move.w	#1,-(sp)		; to DMA record
	move.w	#1,-(sp)		; from DSP transmit
	xb	139			; Devconnect
	lea	12(sp),sp
	moveq	#0,d0
	rts
.fail:	moveq	#1,d0
	rts

sound_release:
	clr.w	-(sp)
	xb	136			; Buffoper(0)
	addq.l	#4,sp
	clr.w	-(sp)
	clr.w	-(sp)
	xb	137			; Dsptristate(0, 0)
	addq.l	#6,sp
	clr.w	-(sp)
	clr.w	-(sp)
	xb	133			; Settracks(0, 0)
	addq.l	#6,sp
	xb	129			; Unlocksnd
	addq.l	#2,sp
	rts

; ---------------------------------------------------------------------------
; Video: 256 x 240 true colour with wide pixels (torus.s, ps1_demo.s)
; ---------------------------------------------------------------------------
; void rm_video(uint16_t *page)
rm_video:
	movem.l	d2-d3,-(sp)
	move.w	#2,-(sp)		; Physbase
	trap	#14
	addq.l	#2,sp
	move.l	d0,old_physbase
	move.b	$ffff8260.w,old_shift
	move.w	$ffff8266.w,old_spshift
	move.w	$ffff820a.w,old_sync
	move.l	$ffff820e.w,old_width
	move.l	$ffff8264.w,old_scroll
	movem.l	$ffff8282.w,d0-d3
	movem.l	d0-d3,old_htiming
	movem.l	$ffff82a2.w,d0-d3
	movem.l	d0-d3,old_vtiming
	move.l	$ffff82c0.w,old_control
	move.l	$ffff9800.w,old_border
	st	video_is_open
	clr.l	$ffff9800.w		; black border
	move.l	12(sp),d0
	bsr	set_base
	cmpi.w	#2,monitor
	beq.s	.vga
	; RGB/TV, 50 Hz, 25.175 MHz / 4 per pixel; lines $4f..$22f
	move.l	#$00c70076,$ffff8282.w
	move.l	#$003f001e,$ffff8286.w
	move.l	#$007600ab,$ffff828a.w
	move.l	#$0271022f,$ffff82a2.w
	move.l	#$004f004f,$ffff82a6.w
	move.l	#$022f026b,$ffff82aa.w
	move.w	#$200,$ffff820a.w
	move.w	#$185,$ffff82c0.w
	moveq	#0,d0
	bra.s	.common
.vga:	; 60 Hz, 32 MHz / 2 per pixel, every line shown twice
	move.l	#$00fc00a9,$ffff8282.w
	move.l	#$002502f3,$ffff8286.w
	move.l	#$00a800c0,$ffff828a.w
	move.l	#$041903ff,$ffff82a2.w
	move.l	#$003f003f,$ffff82a6.w
	move.l	#$03ff0415,$ffff82aa.w
	move.w	#$200,$ffff820a.w
	move.w	#$182,$ffff82c0.w
	moveq	#5,d0
.common:
	clr.w	$ffff8266.w
	move.w	#$100,$ffff8266.w
	move.w	d0,$ffff82c2.w
	move.w	#256,$ffff8210.w
	clr.w	$ffff820e.w
	movem.l	(sp)+,d2-d3
	rts

video_close:
	tst.b	video_is_open
	beq.s	.none
	move.l	old_border,$ffff9800.w
	movem.l	old_htiming,d0-d3
	movem.l	d0-d3,$ffff8282.w
	movem.l	old_vtiming,d0-d3
	movem.l	d0-d3,$ffff82a2.w
	move.l	old_control,$ffff82c0.w
	move.l	old_scroll,$ffff8264.w
	move.l	old_width,$ffff820e.w
	clr.w	$ffff8266.w
	move.w	old_spshift,$ffff8266.w
	move.b	old_shift,$ffff8260.w
	move.w	old_sync,$ffff820a.w
	move.l	old_physbase,d0
	bsr.s	set_base
.none:	rts

; void rm_base(uint16_t *page)
rm_base:
	move.l	4(sp),d0
set_base:				; d0 = address; the low byte goes last
	swap	d0
	move.b	d0,$ffff8201.w
	swap	d0
	move.w	d0,-(sp)
	move.b	(sp)+,$ffff8203.w
	move.b	d0,$ffff820d.w
	rts

; ---------------------------------------------------------------------------
; Keyboard: TOS's scan code vector lies before the table Kbdvbase returns
; ---------------------------------------------------------------------------
keys_open:
	move.w	#34,-(sp)		; Kbdvbase
	trap	#14
	addq.l	#2,sp
	move.l	d0,a0
	move.l	-(a0),old_keys
	move.l	a0,key_vector
	move.l	#key_event,(a0)
	rts
keys_close:
	move.l	key_vector,a0
	move.l	old_keys,(a0)
	rts
key_event:				; d0.b = scan code, bit 7 = released
	movem.l	d0/a0,-(sp)
	lea	rm_keys,a0
	andi.w	#$ff,d0
	bclr	#7,d0
	bne.s	.up
	st	(a0,d0.w)
	cmpi.b	#$01,d0			; Esc and Backspace are kept: a short press
	bne.s	.not_esc		; fits between two looks
	st	rm_leave
.not_esc:
	cmpi.b	#$0e,d0
	bne.s	.done
	st	rm_again
.done:	movem.l	(sp)+,d0/a0
	rts
.up:	sf	(a0,d0.w)
	movem.l	(sp)+,d0/a0
	rts

; ---------------------------------------------------------------------------
; The test build's output
; ---------------------------------------------------------------------------
; void rm_print(const char *s)
rm_print:
	ifd	RM_CHECK
	move.l	4(sp),-(sp)
	move.l	nf_stderr,-(sp)
	bsr.s	nf_call
	addq.l	#8,sp
	endc
	rts

; void rm_file(const char *name, const void *data, uint32_t bytes)
rm_file:
	ifd	RM_CHECK
	movem.l	d2-d3/a2,-(sp)
	clr.w	-(sp)
	move.l	18(sp),-(sp)
	move.w	#60,-(sp)		; Fcreate
	trap	#1
	addq.l	#8,sp
	move.w	d0,d3
	bmi.s	.none
	move.l	20(sp),-(sp)
	move.l	28(sp),-(sp)
	move.w	d3,-(sp)
	move.w	#64,-(sp)		; Fwrite
	trap	#1
	lea	12(sp),sp
	move.w	d3,-(sp)
	move.w	#62,-(sp)		; Fclose
	trap	#1
	addq.l	#4,sp
.none:	movem.l	(sp)+,d2-d3/a2
	endc
	rts

	ifd	RM_CHECK
nf_id:	dc.w	$7300
	rts
nf_call:
	dc.w	$7301
	rts
	endc

	section	data,data
	ifd	RM_CHECK
nf_name:	dc.b	"NF_STDERR",0
	endc
msg_monitor:	dc.b	"RACEMOCK needs a colour monitor.",13,10,0
msg_dsp:	dc.b	"The DSP is in use by another program.",13,10,0
msg_sound:	dc.b	"The sound system is in use: no way from the DSP.",13,10,0
msg_stopped:	dc.b	"RACEMOCK: the DSP does not answer.",13,10,0
	even
kernel:
	incbin	"racemock.bin"
KERNEL_WORDS	equ	(*-kernel)/3
	even
; the program beyond the boot image, as blocks for LOAD (tools/smkx/dsp_asm.py)
rm_ext:
	incbin	"racemock.ext"
rm_ext_end:
	cnop	0,4
rm_data:
	incbin	"racemock.dat"
	even

	section	bss,bss
nf_stderr:	ds.l	1
old_ssp:	ds.l	1
old_physbase:	ds.l	1
old_width:	ds.l	1
old_scroll:	ds.l	1
old_control:	ds.l	1
old_border:	ds.l	1
old_htiming:	ds.l	4
old_vtiming:	ds.l	4
old_spshift:	ds.w	1
old_sync:	ds.w	1
old_shift:	ds.w	1
monitor:	ds.w	1
old_keys:	ds.l	1
key_vector:	ds.l	1
result:		ds.w	1
rm_keys:	ds.b	128
rm_leave:	ds.b	1
rm_again:	ds.b	1
video_is_open:	ds.b	1
		even
		ds.b	8192
stack_top:
