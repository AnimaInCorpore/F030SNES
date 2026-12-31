; SMK's race program on the Falcon DSP (analysis/race-program.md), milestone
; R1: the background of the race's Mode 7 rows. Only Mode 7 lives here, in a
; format chosen for the sampling loops; sprites, the sky rows and the
; per-line setup come in later milestones. RACETEST.TOS (src/racetest.c)
; checks every row word for word against the reference with OBJ off
; (tools/race_pack.c).
;
; Memory
;   X:$0000-$3FFF  Mode 7 VRAM word i as (tile ^ $80) << 16 | texel: tile =
;                  VRAM byte 2i (the map), texel = byte 2i+1 (the
;                  characters). Bits 15-8 are zero, so a texel word moved to
;                  an address register is its CGRAM index; the map byte is
;                  signed (tile - 128) for the multiplier (seg_in)
;   Y:$0000-$03FF  PL0..PL3: CGRAM index -> bit p of its palette slot, at
;                  bit 8 (PL0 in the internal RAM: a texel word addresses it)
;   Y:$0400-$0BFF  TUM[tu] = tu >> 3, TUF[tu] = tu & 7 (TUB, TUB + $400)
;   Y:$0C00-$13FF  TVM[tv] = (tv >> 3) * 128, TVF[tv] = (tv & 7) * 8 + 8192
;   Y:$1800-$1FFF  T0U[j] = (j >> 8) & 7, j = u mod 2048 (2048-aligned: the
;                  TILE0 loop steps u in the AGU, modulo 2048)
;   Y:$2000-$27FF  T0V[j] = T0W + ((j >> 8) & 7) * 8, j = v mod 2048
;   Y:$2800-$283F  T0W: tile 0's 64 texels, built at the first TILE0 segment
;                  after a VRAM upload
;   Y:$2840-$2941  LB: the row's 256 CGRAM indices (+2 the c2p reads ahead)
;   Y:$2950-$2A4F  HIST: the samples per CGRAM index (each group's first
;                  pixel), sent and cleared by END
;   Y:$2A50-       scalars
;   Y:$3000-       = P: the program beyond the boot image (TABLES)
;   Y:$2C00-$2FFF  RING: the output, 512 pairs [word, CRB value]; r6
;                  (m6 = 1023) belongs to the transmit interrupt, a fast one:
;                  it sends the word and writes the CRB value, which keeps
;                  the interrupt on (TIE) except after a batch's last word.
;                  The writer (OUTW) appends a batch (a row, the samples),
;                  then turns the previous batch's last value to "on" and
;                  the interrupt on if it had stopped: whichever the
;                  interrupt read, it never runs past a written word
;   P:$0000-$01FF  the program (Dsp_ExecBoot); with only the SSI transmit
;                  interrupt on, the vector area holds commands too
;
; Host commands (host port, 24-bit words):
;   2 SLOTS    1024 words: PL0[256], PL1[256], PL2[256], PL3[256]
;   4 PING     answers $524143 ("RAC")
;   5 VRAM7    first VRAM word ($0000-$3FFF), count (1-$4000), then count
;              16-bit words, low byte = VRAM byte 2i
;   6 LOAD     space (0 P, 1 X, 2 Y), address, count (at least 1), words
;   8 PEEK     address + space << 16 (0 P, 1 Y, 2 X): answers the word
;  10 OPTIONS  bit 0: rows are drawn but not sent (timing)
;  11 ROW      segments (1-8), then per segment its kind and pixel count
;              and, for INSIDE and TILE0, u, v, du, dv (src/m7_plan.c's
;              M7Seg, 24-bit two's complement): the row's 256 pixels; its
;              64 plane words go out over the SSI (for each 16-pixel group
;              planes 0-3, the leftmost pixel in bit 15)
;  12 END      the samples: 256 words over the SSI (unless OPTIONS bit 0),
;              then cleared; the ring drains first
;  13 TABLES   builds the coordinate tables
; SLOTS, VRAM7 and TABLES are beyond the boot image: LOAD its blocks first.

	opt	mex
	include	'ioequ.inc'

PL0	equ	$0000
TUB	equ	$0400
TVB	equ	$0C00
T0U	equ	$1800
T0V	equ	$2000
T0W	equ	$2800
LB	equ	$2840
HIST	equ	$2950
OPTS	equ	$2A50
T0OK	equ	$2A51
NSEG	equ	$2A52
SCNT	equ	$2A53		; the segment's pixels
SU	equ	$2A54		; INSIDE: u, v, du, dv as the loop takes them
SV	equ	$2A55
SDU	equ	$2A56
SDV	equ	$2A57
OUTW	equ	$2A58		; the ring's writer
TXON	equ	$2A59		; bit 0: this frame's first word went out
PLAST	equ	$2A5A		; the last batch's last CRB value (in the ring)
CON	equ	$2A5B		; CRB_ON
RING	equ	$2C00
TIE	equ	14		; SSI CRB: transmit interrupt enable
CRB_OFF	equ	$1A00		; TE, network, synchronous, clock in
CRB_ON	equ	$5A00		;   and TIE
EXT	equ	$3000		; P (= Y) beyond the boot image: TABLES

	org	p:$0000
	jmp	start

	org	p:$0010			; SSI transmit data (and with exception):
	movep	y:(r6)+,x:m_tx		; a fast interrupt, the ring's next pair
	movep	y:(r6)+,x:m_crb
	movep	y:(r6)+,x:m_tx
	movep	y:(r6)+,x:m_crb

cmd_ping:
	move	#>$524143,a
	jsr	put
	jmp	main

cmd_opts:
	jsr	get
	move	a1,y:OPTS
	jmp	main

; PEEK: address + space << 16 (0 P, 1 Y, 2 X)
cmd_peek:
	jsr	get
	move	a1,r0
	jset	#17,a1,pk_x
	jset	#16,a1,pk_y
	movem	p:(r0),a
	jmp	pk_e
pk_y:	move	y:(r0),a
	jmp	pk_e
pk_x:	move	x:(r0),a
pk_e:	jsr	put
	jmp	main

	if	@cvi(*)>$40
	fail	'the vector area overflows'
	endif

	org	p:$0040
start:
	movep	#1,x:m_pbc		; host port on
	movep	#0,x:m_bcr		; no wait states
	movep	#0,x:m_crb		; SSI transmitter off while set up
	movep	#$4000,x:m_cra		; 16-bit words
	movep	#$01C0,x:m_pcc		; PC6/SCK, PC7/SRD, PC8/STD to the SSI
	movep	#$0030,x:m_pcddr	; PC5 GPIO: the frame line (SC2), PC4
	movep	#$1a00,x:m_crb		; TE, network, synchronous, clock in
	movep	#$0020,x:m_pcd		; SC2 high: record may take words
	movep	#$3000,x:m_ipr		; SSI interrupts at level 2
	clr	a
	move	a1,y:OPTS
	move	a1,y:T0OK
	move	a1,y:TXON
	move	#RING,r6		; the ring: empty
	move	#>1023,x0
	move	x0,m6
	move	r6,y:OUTW
	move	#RING+1023,r0
	move	r0,y:PLAST
	andi	#$fc,mr			; interrupts on (the transmit one is off)
	move	#HIST,r0
	rep	#256
	move	a1,y:(r0)+

main:	jsr	get
	move	#CMDT,r0
	move	a1,n0
	move	#>CMDN,x0
	cmp	x0,a
	jhs	main			; unknown command
	movem	p:(r0+n0),r1
	nop
	jmp	(r1)

CMDT:	dc	main,main,cmd_slots,main,cmd_ping,cmd_vram,cmd_load,main
	dc	cmd_peek,main,cmd_opts,cmd_row,cmd_end,cmd_tables
CMDN	equ	*-CMDT

get:	jclr	#m_hrdf,x:m_hsr,get
	movep	x:m_hrx,a
	rts

put:	jclr	#m_htde,x:m_hsr,put
	movep	a1,x:m_htx
	rts

; LOAD: space, address, count, then the words
cmd_load:
	jsr	get
	move	a1,x1			; space
	jsr	get
	move	a1,r0
	jsr	get
	move	a1,x0			; count
	move	x1,a
	tst	a
	jeq	ld_p
	move	#>1,y1
	cmp	y1,a
	jeq	ld_x
	do	x0,ld_ye
	jsr	get
	move	a1,y:(r0)+
ld_ye:	jmp	main
ld_x:	do	x0,ld_xe
	jsr	get
	move	a1,x:(r0)+
ld_xe:	jmp	main
ld_p:	do	x0,ld_pe
	jsr	get
	movem	a1,p:(r0)+
ld_pe:	jmp	main

; END: the samples into the ring (unless OPTIONS bit 0); then the ring
; drains, the next frame's first word goes out polled again, the samples
; are cleared
cmd_end:
	move	y:OPTS,a
	jset	#0,a1,en_dr
	move	#>1024-514,y1		; room for 256 pairs
	jsr	room
	move	#HIST,r0
	move	#>CRB_ON,x1
	do	#256,en_e
	move	y:(r0)+,a
	rep	#8
	lsl	a
	move	a1,y:(r3)+
	move	x1,y:(r3)+
en_e:	jsr	batch
en_dr:	jset	#TIE,x:m_crb,en_dr	; the ring drains (the interrupt stops)
	clr	b
	move	b1,y:TXON
	move	#HIST,r0
	rep	#256
	move	b1,y:(r0)+
	jmp	main

; room: r3 = the writer (m3 = 1023) once at most y1 ring words are queued
room:	move	y:OUTW,r3
	move	#>1023,x0
	move	x0,m3
rm_w:	move	r6,x0			; queued: (writer - reader) mod 1024
	move	r3,a
	sub	x0,a
	move	#>1023,x0
	and	x0,a
	move	a1,a			; (and leaves a2: negative once the writer
	cmp	y1,a			; has wrapped below the reader)
	jgt	rm_w
	rts

; batch: the batch just written ends at r3: its last value "off", the
; previous batch's "on", the interrupt on if it stopped (the frame's first
; word polled: Hatari raises the interrupt only once record has taken one)
batch:	move	#>CRB_OFF,x0
	move	x0,y:-(r3)
	move	y:PLAST,r1
	move	r3,y:PLAST
	move	(r3)+
	move	#>CRB_ON,x0
	move	x0,y:(r1)
	move	r3,y:OUTW
	move	#>$FFFF,x0
	move	x0,m3
	jset	#TIE,x:m_crb,ba_x
	move	y:TXON,x0
	jset	#0,x0,ba_on
	move	#>1,x0
	move	x0,y:TXON
ba_w:	jclr	#m_tde,x:m_sr,ba_w
	movep	y:(r6)+,x:m_tx
	movep	y:(r6)+,x:m_crb
	rts
ba_on:	bset	#TIE,x:m_crb
ba_x:	rts

; ---------------------------------------------------------------------------
; ROW: the segments into LB, then the c2p and the 64 words out.
cmd_row:
	move	#LB,r7
	jsr	get
	move	a1,y:NSEG
rw_seg:	jsr	get			; kind
	move	a1,x1
	jsr	get			; count
	move	a1,y:SCNT
	move	#>1,x0
	move	x1,a
	cmp	x0,a
	jeq	seg_in
	move	#>2,x0
	cmp	x0,a
	jeq	seg_t0
	; FILL: CGRAM index 0
	clr	b
	move	y:SCNT,r5
	nop
	rep	r5
	move	b1,y:(r7)+
rw_nx:	move	y:NSEG,a		; the next segment
	move	#>1,x0
	sub	x0,a
	move	a1,y:NSEG
	jgt	rw_seg
	jmp	c2p

; INSIDE: u, v in 0..$3FFFF over the segment. A packs them: a1 = (v << 2)
; + 1024 TVB, a0 = (u << 2) + 1024 TUB; the 48-bit step x = (dv << 2) <<
; 24 + (du << 2) (du's sign borrowing from dv). Both stay below 2^23, so
; one product by 2^13 (y1) takes either >> 10: tv + TVB, tu + TUB, the
; addresses of their table entries. The map word times 2^13 adds (tile -
; 128) * 64 to TVF's (tv & 7) * 8 + 8192: the character row's address.
seg_in:	jsr	get			; u
	asl	a
	asl	a
	move	#>1024*TUB,x0
	add	x0,a
	move	a1,y:SU
	jsr	get			; v
	asl	a
	asl	a
	move	#>1024*TVB,x0
	add	x0,a
	move	a1,y:SV
	jsr	get			; du
	asl	a
	asl	a
	move	a1,y:SDU
	move	a,b			; (its sign)
	jsr	get			; dv
	asl	a
	asl	a
	tst	b
	jge	si_p
	move	#>1,x0
	sub	x0,a
si_p:	move	a1,y:SDV
	move	y:SCNT,b
	move	#>1,y0
	sub	y0,b
	move	b1,r5			; count - 1
	move	y:SV,a
	move	y:SU,a0
	move	y:SDU,x0
	move	y:SDV,x1
	move	#>$2000,y1
	move	#>$400,n1
	move	#>$400,n0
	jeq	si_one			; (the sub's Z: moves keep the CCR)
	jsr	si_head
	; count - 1 times: a pixel's tail with the next pixel's head
	do	r5,si_e
	move	b1,r3			; the character row
	move	a1,y0			;   next: v
	move	x:(r3+n3),n5		; the texel (its CGRAM index)
	mpy	y0,y1,b		a0,y0	;   tv + TVB; u
	mpy	y0,y1,b		b1,r1	;   tu + TUB
	add	x,a		b1,r0	;   the coordinates step
	move	y:(r1)+n1,r2		;   TVM[tv]
	move	y:(r0)+n0,n2		;   TUM[tu]
	move	y:(r1),b		;   TVF[tv]
	move	x:(r2+n2),y0		;   the map word
	mac	y0,y1,b		y:(r0),n3	;   + (tile - 128) * 64; TUF[tu]
	move	n5,y:(r7)+
si_e:	jmp	si_tl
si_one:	jsr	si_head
si_tl:	move	b1,r3			; the last pixel's tail
	nop
	move	x:(r3+n3),n5
	move	n5,y:(r7)+
	jmp	rw_nx

; si_head: the first pixel's head (B = its character row, n3 = TUF)
si_head:
	move	a1,y0
	mpy	y0,y1,b		a0,y0
	mpy	y0,y1,b		b1,r1
	add	x,a		b1,r0
	move	y:(r1)+n1,r2
	move	y:(r0)+n0,n2
	move	y:(r1),b
	move	x:(r2+n2),y0
	mac	y0,y1,b		y:(r0),n3
	rts

; TILE0: tile 0's texels; u and v (mod 2048) step in r0 and r4, modulo 2048,
; and address their tables directly
seg_t0:	move	y:T0OK,a
	tst	a
	jne	st_ok
	move	#>1,a
	move	a1,y:T0OK
	move	#0,r0			; tile 0's texels: X:0..63, bits 7-0
	move	#T0W,r1
	move	#>$FF,y0
	do	#64,st_b
	move	x:(r0)+,a
	and	y0,a
	move	a1,y:(r1)+
st_b:
st_ok:	jsr	get			; u
	move	#>T0U,x0
	add	x0,a
	move	a1,r0
	jsr	get			; v
	move	#>T0V,x0
	add	x0,a
	move	a1,r4
	jsr	get			; du
	move	a1,n0
	jsr	get			; dv
	move	a1,n4
	move	#>2047,x0
	move	x0,m0
	move	x0,m4
	move	y:SCNT,r5
	move	y:(r0)+n0,n2		; the first pixel's column
	move	y:(r4)+n4,r2		;   and row
	do	r5,st_e
	move	y:(r2+n2),x0		; the texel
	move	y:(r0)+n0,n2		; the next pixel's
	move	y:(r4)+n4,r2
	move	x0,y:(r7)+
st_e:	move	#>$FFFF,x0
	move	x0,m0
	move	x0,m4
	jmp	rw_nx

; c2p: LB's CGRAM indices (PL0 addresses) through PL0..PL3, two pixels a
; pass: A = planes 0 (a1) and 1 (a0), B = planes 2 and 3, each 2A + the
; table bits (at bit 8: after 16 pixels the leftmost is bit 23). Each
; group's first pixel counts in HIST.
c2p:	move	y:OPTS,x0
	jset	#0,x0,c2_r
	move	#>1024-130,y1		; room for the row's 64 pairs
	jsr	room
c2_r:	move	#LB,r5
	move	#>CRB_ON,x0
	move	x0,y:CON
	move	#>$100,n4
	move	#>$100,n7
	move	#>HIST,n2
	move	y:(r5)+,r4
	move	y:(r5)+,r7
	do	#16,c2_e
	move	r4,r2			; the sample: HIST[index] + 1
	move	#>1,x0
	clr	a
	move	y:(r2+n2),a
	add	x0,a
	move	a1,y:(r2+n2)
	clr	a
	clr	b
	do	#8,c2_px
	asl	a	y:(r4)+n4,x1
	asl	b	y:(r4)+n4,x0
	add	x,a	y:(r4)+n4,y1
	move	y:(r4)+n4,y0
	add	y,b	y:(r5)+,r4
	asl	a	y:(r7)+n7,x1
	asl	b	y:(r7)+n7,x0
	add	x,a	y:(r7)+n7,y1
	move	y:(r7)+n7,y0
	add	y,b	y:(r5)+,r7
c2_px:	move	y:OPTS,x0
	jset	#0,x0,c2_ns
	move	y:CON,x0		; planes 0-3, each with "on"
	move	a1,y:(r3)+
	move	x0,y:(r3)+
	move	a0,y:(r3)+
	move	x0,y:(r3)+
	move	b1,y:(r3)+
	move	x0,y:(r3)+
	move	b0,y:(r3)+
	move	x0,y:(r3)+
c2_ns:	nop
c2_e:	move	y:OPTS,x0
	jset	#0,x0,main
	jsr	batch
	jmp	main

	if	@cvi(*)>$200
	fail	'the program is larger than the internal program RAM'
	endif

; ---------------------------------------------------------------------------
; Beyond the boot image (LOAD, as the extension's blocks): the commands
; the host's transfer paces anyway, and TABLES (once, after the load).
	org	p:EXT
; SLOTS: the colour tables PL0..PL3
cmd_slots:
	move	#PL0,r0
	do	#1024,sl_e
	jsr	get
	move	a1,y:(r0)+
sl_e:	jmp	main

; VRAM7: words as (tile ^ $80) << 16 | texel
cmd_vram:
	clr	a
	move	a1,y:T0OK		; tile 0 may change
	jsr	get
	move	a1,r0
	jsr	get
	move	a1,x0
	do	x0,vr_e
	jsr	get			; a1 = texel << 8 | tile
	move	a1,x0
	move	#>$8000,y0		; texel = w >> 8: a product's high word
	mpy	x0,y0,b
	move	#>$FF,y1
	and	y1,a			; tile
	move	#>$80,y1
	eor	y1,a
	move	a1,x0
	mpy	x0,y0,a			; (tile ^ $80) << 16 in a0
	move	a0,a
	move	b1,y1
	or	y1,a
	move	a1,x:(r0)+
vr_e:	jmp	main

cmd_tables:
	move	#TUB,r0			; TUM, TUF
	move	#TUB+$400,r1
	move	#TVB,r2			; TVM, TVF
	move	#TVB+$400,r3
	clr	a
	move	#>1,x0
	move	#>7,x1
	move	#>8192,y1
	do	#1024,tb_e
	move	a1,b
	lsr	b
	lsr	b
	lsr	b
	move	b1,y:(r0)+		; tu >> 3
	rep	#7
	lsl	b
	move	b1,y:(r2)+		; (tv >> 3) * 128
	move	a1,b
	and	x1,b
	move	b1,y:(r1)+		; tu & 7
	lsl	b
	lsl	b
	lsl	b
	add	y1,b
	move	b1,y:(r3)+		; (tv & 7) * 8 + 8192
	add	x0,a
tb_e:
	move	#T0U,r0			; T0U, T0V
	move	#T0V,r1
	move	#>T0W,y1
	clr	a
	do	#2048,t0_e
	move	a1,b
	rep	#8
	lsr	b
	and	x1,b
	move	b1,y:(r0)+		; (j >> 8) & 7
	lsl	b
	lsl	b
	lsl	b
	add	y1,b
	move	b1,y:(r1)+		; T0W + ((j >> 8) & 7) * 8
	add	x0,a
t0_e:	jmp	main

	end
