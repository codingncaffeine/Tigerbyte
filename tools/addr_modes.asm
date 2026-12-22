; Where the 8-bit addressing modes reach, per the datasheet's addressing-mode table:
;
;   @r  (r)+  -(r)  n(r)    memory 0000h-00FFh, through one 8-bit register
;   FFnn                    the special page, FF00h-FFFFh
;
; Each block leaves its results in memory, and the lines that begin with the
; check mark say what must be there when the program stops ("make cputest").
; Every value is different, so a byte that lands in the wrong place shows.

	org	1020h

; --- mov (r)+,#n writes through r2 alone and steps r2 alone
	mov	r3,#40h
	mov	r2,#0d6h
	mov	(r2)+,#11h
	mov	(r2)+,#22h
	mov	0b8h,r2
	mov	0b9h,r3
;! 00D6 = 11 22
;! 00B8 = D8 40		r2 stepped twice, r3 untouched
;! D640 = 00 00		nothing went through the pair r2:r3

; --- mov @r,#n, mov -(r),#n and mov n(r),#n
	mov	r4,#0c1h
	mov	@r4,#33h
	mov	-(r4),#44h
	mov	12h(r4),#55h
	mov	0bah,r4
;! 00C0 = 44 33
;! 00D2 = 55
;! 00BA = C0

; --- mov FFnn,#n reaches the special page
	mov	0ff80h,#66h
;! FF80 = 66
;! 0080 = 00

; --- cmp with an immediate reads the same places; one bit of r6 per form
	mov	r5,#0d6h
	clr	r6
	cmp	@r5,#11h
	br	ne,cmp1
	bset	r6,#0
cmp1:	cmp	0ff80h,#66h
	br	ne,cmp2
	bset	r6,#1
cmp2:	cmp	(r5)+,#11h
	br	ne,cmp3
	bset	r6,#2
cmp3:	cmp	-(r5),#11h
	br	ne,cmp4
	bset	r6,#3
cmp4:	cmp	1(r5),#22h
	br	ne,cmp5
	bset	r6,#4
cmp5:	mov	0b0h,r6
	mov	0bbh,r5
;! 00B0 = 1F
;! 00BB = D6

; --- the special page through mov and the two-operand group
	mov	r1,#5ah
	mov	0ff81h,r1
	mov	r7,0ff81h
	mov	0b1h,r7
	add	r7,0ff80h
	mov	0b2h,r7
;! FF81 = 5A
;! 0081 = 00
;! 00B1 = 5A C0		5Ah read back, then 5Ah + 66h

; --- n(r) stays inside 0000h-00FFh: a displacement of -2 is two bytes below r
	mov	r3,#0f0h
	mov	r1,#99h
	mov	-2(r3),r1
	mov	r0,0feh(r3)
	mov	0b3h,r0
	bset	-3(r3),#7
;! 00ED = 80 99
;! 01ED = 00 00
;! 00B3 = 99

; --- -(r) steps before the access and (r)+ after it, so a push and a pop meet
	mov	r4,#0a8h
	mov	r1,#0e7h
	mov	-(r4),r1
	mov	0bch,r4
	mov	r0,(r4)+
	mov	0b4h,r0
	mov	0bdh,r4
;! 00A7 = E7 00
;! 00B4 = E7
;! 00BC = A7 A8

	stop
