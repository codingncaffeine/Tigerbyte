; Every instruction form the assembler knows, with the bytes each line must produce.
; "make asmtest" assembles this file and compares each line with the bytes in its comment.
; Operands are deliberately uneven (r1 with r2, 21h with 22h) so that a swapped
; field shows up as different bytes.

count	equ	5
table	equ	1234h
latch	equ	0ff12h			; special page

	org	4000h
start:
; --- no operand
	stop				;= F0
	halt				;= F1
	ret				;= F8
	iret				;= F9
	clrc				;= FA
	comc				;= FB
	setc				;= FC
	ei				;= FD
	di				;= FE
	nop				;= FF

; --- one byte operand: register file, or through an 8-bit register
	clr	r1			;= 0001
	neg	21h			;= 0121
	com	21h			;= 0221
	rr	21h			;= 0321
	rl	21h			;= 0421
	rrc	21h			;= 0521
	rlc	21h			;= 0621
	srl	21h			;= 0721
	inc	r3			;= 0803
	dec	21h			;= 0921
	sra	21h			;= 0A21
	sll	21h			;= 0B21
	da	21h			;= 0C21
	swap	21h			;= 0D21
	push	r1			;= 0E01
	pop	21h			;= 0F21
	clr	@r1			;= 1A08
	srl	@r2			;= 1A17
	inc	@r2			;= 1B10
	pop	@r3			;= 1B1F

; --- one word operand
	incw	rr2			;= 1802
	decw	rr6			;= 1906
	pushw	rr4			;= 1E04
	popw	24h			;= 1F24
	exts	rr8			;= 2C08

; --- two byte operands: cmp add sub adc sbc and or xor
	cmp	r1,r2			;= 100A
	add	r1,@r2			;= 210A
	sub	r1,(r2)+		;= 224A
	adc	r1,-(r2)		;= 23CA
	sbc	r1,12h(r2)		;= 248A12
	and	r1,latch		;= 258812
	or	r1,@rr2			;= 360A
	xor	r1,(rr4)+		;= 374C
	cmp	r1,-(rr6)		;= 30CE
	add	r1,table(rr8)		;= 31891234
	sub	r1,table		;= 32881234
	adc	r1,21h			;= 432101
	sbc	21h,22h			;= 442221
	and	r1,#12h			;= 551201
	or	21h,#12h		;= 561221
	xor	21h,r1			;= 470121
	cmp	@r2,#12h		;= 5A0212
	cmp	(r2)+,#12h		;= 5A4212
	cmp	-(r2),#12h		;= 5AC212
	cmp	12h(r2),#34h		;= 5A821234
	cmp	latch,#34h		;= 5A801234

; --- mov
	mov	r1,#12h			;= C112
	mov	r1,r2			;= B102
	mov	r1,21h			;= B121
	mov	21h,r1			;= B921
	mov	21h,22h			;= 482221
	mov	21h,#12h		;= 581221
	mov	p0,#12h			;= CC12
	mov	ie0,#12h		;= C812
	mov	ps0,#12h		;= 2E12
	mov	14h,#12h		;= 581214
	mov	r1,@r2			;= 280A
	mov	r1,(r2)+		;= 284A
	mov	r1,-(r2)		;= 28CA
	mov	r1,12h(r2)		;= 288A12
	mov	r1,latch		;= 288812
	mov	@r2,r1			;= 290A
	mov	12h(r2),r1		;= 298A12
	mov	latch,r1		;= 298812
	mov	r1,@rr2			;= 380A
	mov	r3,table(rr4)		;= 389C1234
	mov	r1,table		;= 38881234
	mov	@rr2,r1			;= 390A
	mov	table(rr4),r3		;= 399C1234
	mov	table,r1		;= 39881234
	mov	@r2,#12h		;= 5B0212
	mov	(r2)+,#12h		;= 5B4212
	mov	-(r2),#12h		;= 5BC212
	mov	12h(r2),#34h		;= 5B821234
	mov	latch,#34h		;= 5B801234

; --- movw
	movw	rr2,#table		;= 7A1234
	movw	rr8,#table		;= 791234
	movw	22h,#table		;= 4B221234
	movw	rr2,rr4			;= 3C14
	movw	rr8,rr10		;= 3C0B
	movw	22h,24h			;= 4A2422
	movw	rr2,24h			;= 4A2402
	movw	rr2,@rr4		;= 3A14
	movw	rr2,(rr4)+		;= 3A54
	movw	rr2,-(rr4)		;= 3AD4
	movw	rr2,table(rr4)		;= 3A941234
	movw	rr2,table		;= 3A901234
	movw	@rr4,rr2		;= 3B14
	movw	table(rr4),rr2		;= 3B941234
	movw	table,rr2		;= 3B901234

; --- two word operands: cmpw addw subw adcw sbcw andw orw xorw
	cmpw	rr2,rr4			;= 600402
	addw	22h,24h			;= 612422
	subw	rr2,#table		;= 6A021234
	adcw	rr2,rr4			;= 630402
	sbcw	rr2,rr4			;= 640402
	andw	rr2,rr4			;= 650402
	orw	rr2,rr4			;= 660402
	xorw	rr2,#table		;= 6F021234

; --- multiply, divide, move under mask
	mult	rr2,r1			;= 4C0102
	mult	rr2,#12h		;= 4D1202
	div	rr2,rr4			;= 5C0402
	div	rr2,#12h		;= 5D1202
	movm	21h,#12h,22h		;= 5E211222
	movm	21h,#12h,#34h		;= 5F211234

; --- bits
	bclr	21h,#3			;= A321
	bset	21h,#3			;= AB21
	bclr	12h(r1),#3		;= 1C0B12
	bset	latch,#3		;= 1D0312
	btst	21h,#34h		;= 2F2134
	bmov	bf,21h,#3		;= 4E0321
	bmov	21h,#3,bf		;= 4E4321
	bcmp	bf,21h,#3		;= 4F0321
	band	bf,21h,#3		;= 4F4321
	bor	bf,21h,#3		;= 4F8321
	bxor	bf,21h,#3		;= 4FC321

; --- jumps and calls
	jmp	start			;= 984000
	jmp	eq,start		;= 964000
	jmp	nc,start		;= 9F4000
	jmp	@rr2			;= 3E02
	jmp	@table			;= 3E401234
	jmp	@table(r1)		;= 3E481234
	call	start			;= 494000
	call	@rr2			;= 3F02
	call	@table			;= 3F401234
	call	@table(r7)		;= 3F781234
	cals	1234h			;= E234

; --- relative branches, backward and forward
back:	nop				;= FF
	br	back			;= D8FD
	br	ne,back			;= DEFB
	br	ult,ahead		;= D712
	dbnz	r1,back			;= 71F7
	dbnz	r2,ahead		;= 720E
	bbc	21h,#1,back		;= 8121F2
	bbs	21h,#5,ahead		;= 8D2108
	bbc	12h(r1),#3,back		;= 2A0B12EB
	bbs	latch,#3,ahead		;= 2B031200
ahead:	nop				;= FF

; --- data and expressions
	db	12h,'A',count+1,-1	;= 124106FF
	dw	table,start		;= 12344000
	dm	'Text'			;= 54657874
	mov	r1,#$-ahead		;= C10D
	mov	r1,#$12			;= C112
	mov	r1,#00010010b		;= C112
	mov	r1,#count*2		;= C10A
	end
