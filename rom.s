; Replacement monitor ROM for a2emu. Original code, written against the documented
; entry points, zero-page usage and register behaviour of the Apple IIe monitor.
; Anything not implemented is filled with $02, which the emulator reports as
; "ROM routine not implemented" instead of running into garbage.

.setcpu "6502"
WNDLFT = $20
WNDWDTH = $21
WNDTOP = $22
WNDBTM = $23
CH = $24
CV = $25
GBASL = $26
BASL = $28
BAS2L = $2A
H2 = $2C
V2 = $2D
MASK = $2E
COLOR = $30
INVFLG = $32
PROMPT = $33
YSAV1 = $35
CSWL = $36
KSWL = $38
RNDL = $4E
HPAG = $E6
KBD = $C000
KBDSTRB = $C010
SPKR = $C030

.macro at addr
        .res addr - *, $02
.endmacro
.macro exit                     ; stop the emulator: program finished
        .byte $02, $01
.endmacro

        .org $D000
; ---- bodies (free space below the fixed entry points) ----
reset:  cld
        jsr init
        jsr setnorm
        jsr setvid
        jsr setkbd
        lda $3F3                ; warm start if the check byte is good
        eor #$A5
        cmp $3F4
        bne cold
        jmp ($3F2)
cold:   jsr home
        exit

plot:   lsr a                   ; A = row, Y = column
        php
        jsr gbascalc
        plp
        lda #$0F
        bcc :+
        lda #$F0
:       sta MASK
plot1:  lda (GBASL),y
        eor COLOR
        and MASK
        eor (GBASL),y
        sta (GBASL),y
        rts
hline:  jsr plot
:       cpy H2
        bcs rts1
        iny
        jsr plot1
        jmp :-
vline:  pha
        jsr plot
        pla
        cmp V2
        bcs rts1
        adc #1
        bne vline
rts1:   rts
clrscr: ldy #$2F
        bne clrs
clrtop: ldy #$27
clrs:   sty V2
        ldy #$27
:       lda #0
        sta COLOR
        jsr vline
        dey
        bpl :-
        rts
gbascalc:
        pha                     ; A = row/2 -> GBASL/H
        lsr a
        and #3
        ora #4
        sta GBASL+1
        pla
        and #$18
        bcc :+
        adc #$7F
:       sta GBASL
        asl a
        asl a
        ora GBASL
        sta GBASL
        rts
setcol: and #$0F
        sta COLOR
        asl a
        asl a
        asl a
        asl a
        ora COLOR
        sta COLOR
        rts
scrn:   lsr a
        php
        jsr gbascalc
        lda (GBASL),y
        plp
        bcc :+
        lsr a
        lsr a
        lsr a
        lsr a
:       and #$0F
        rts

prntax: jsr PRBYTE
prntx:  txa
        jmp PRBYTE
prbl2:  lda #$A0
        jsr COUT
        dex
        bne prbl2
        rts
pread:  lda $C070
        ldy #0
        nop
        nop
:       lda $C064,x
        bpl :+
        iny
        bne :-
        dey
:       rts

init:   lda #0
        sta $48
        lda $C056
        lda $C054
settxt: lda $C051
        lda #0
        beq setwnd
setgr:  lda $C050
        lda $C053
        jsr clrtop
        lda #$14
setwnd: sta WNDTOP
        lda #0
        sta WNDLFT
        lda #40
        sta WNDWDTH
        lda #24
        sta WNDBTM
        lda #23
tabv:   sta CV
        jmp VTAB
setpwrc:
        lda $3F3
        eor #$A5
        sta $3F4
        rts
bascalc:
        pha                     ; A = line -> BASL/H
        lsr a
        and #3
        ora #4
        sta BASL+1
        pla
        and #$18
        bcc :+
        adc #$7F
:       sta BASL
        asl a
        asl a
        ora BASL
        sta BASL
        rts
vtabz:  jsr bascalc
        clc
        adc WNDLFT
        sta BASL
        rts

bell1:  lda #$40                ; ~1 kHz for 0.1 s
        jsr WAIT
        ldy #$C0
:       lda #$0C
        jsr WAIT
        lda SPKR
        dey
        bne :-
        rts
storadv:
        ldy CH
        sta (BASL),y
advance:
        inc CH
        lda CH
        cmp WNDWDTH
        bcs cr
        rts
vidout: cmp #$A0
        bcs storadv
        tay
        bpl storadv             ; high bit clear: inverse/flashing character
        cmp #$8D
        beq cr
        cmp #$8A
        beq lf
        cmp #$88
        beq bs
        cmp #$87
        beq bell1
        rts
bs:     dec CH
        bpl rts2
        lda WNDWDTH
        sta CH
        dec CH
up:     lda WNDTOP
        cmp CV
        bcs rts2
        dec CV
        jmp VTAB
cr:     lda #0
        sta CH
lf:     inc CV
        lda CV
        cmp WNDBTM
        bcc vtabz
        dec CV
scroll: lda WNDTOP
        pha
        jsr vtabz
@line:  lda BASL
        sta BAS2L
        lda BASL+1
        sta BAS2L+1
        ldy WNDWDTH
        dey
        pla
        clc
        adc #1
        cmp WNDBTM
        bcs @last
        pha
        jsr vtabz
@copy:  lda (BASL),y
        sta (BAS2L),y
        dey
        bpl @copy
        bmi @line
@last:  ldy #0
        jsr cleolz
        jmp VTAB
rts2:   rts
clreop: ldy CH                  ; clear to end of window
        lda CV
@next:  pha
        jsr vtabz
        jsr cleolz
        ldy #0
        pla
        clc
        adc #1
        cmp WNDBTM
        bcc @next
        jmp VTAB
home:   lda WNDTOP
        sta CV
        lda #0
        sta CH
        beq clreop
cleolz: lda #$A0
:       sta (BASL),y
        iny
        cpy WNDWDTH
        bcc :-
        rts

rdkey:  ldy CH
        lda (BASL),y
        pha
        and #$3F
        ora #$40                ; flashing cursor
        sta (BASL),y
        pla
        jmp (KSWL)
keyin:  inc RNDL
        bne :+
        inc RNDL+1
:       bit KBD
        bpl keyin
        sta (BASL),y            ; put the character under the cursor back
        lda KBD
        bit KBDSTRB
        rts

getln:  jsr COUT                ; A = prompt
getln1: ldx #0
@next:  jsr RDCHAR
        cmp #$95                ; right arrow: copy from screen
        bne :+
        ldy CH
        lda (BASL),y
:       cmp #$88
        beq @bksp
        cmp #$98
        beq @cancel
        sta $200,x
        cmp #$8D
        beq @done
        jsr COUT
        inx
        bne @next
@cancel:
        lda #$DC
        jsr COUT
        jsr CROUT
        lda PROMPT
        jmp getln
@bksp:  txa
        beq @cancel
        dex
        lda #$88
        jsr COUT
        jmp @next
@done:  jsr CLREOL
        lda #$8D
        jmp COUT

prbyte: pha
        lsr a
        lsr a
        lsr a
        lsr a
        jsr prhexz
        pla
prhex:  and #$0F
prhexz: ora #$B0
        cmp #$BA
        bcc :+
        adc #6
:       jmp COUT
cout1:  cmp #$A0
        bcc :+
        and INVFLG
:       sty YSAV1
        pha
        jsr vidout
        pla
        ldy YSAV1
        rts
setinv: ldy #$3F
        bne :+
setnorm:
        ldy #$FF
:       sty INVFLG
        rts
setkbd: lda #<KEYIN
        sta KSWL
        lda #>KEYIN
        sta KSWL+1
        rts
setvid: lda #<COUT1
        sta CSWL
        lda #>COUT1
        sta CSWL+1
        rts
iosave: sta $45
        stx $46
        sty $47
        php
        pla
        sta $48
        tsx
        stx $49
        cld
        rts
iorest: lda $48
        pha
        lda $45
        ldx $46
        ldy $47
        plp
        rts

hgr2:   bit $C055
        bit $C052
        lda #$40
        bne :+
hgr:    lda #$20
        bit $C054
        bit $C053
:       sta HPAG
        bit $C057
        bit $C050
        sta $1B
        ldy #0
        sty $1A
        tya
        ldx #$20
:       sta ($1A),y
        iny
        bne :-
        inc $1B
        dex
        bne :-
        rts

; ---- fixed entry points ----
        at $E000                ; BASIC cold / warm start
        exit
        at $E003
        exit
        at $F3D8
        jmp hgr2
        at $F3E2
        jmp hgr
        at $F800
        jmp plot
        at $F80E
        jmp plot1
        at $F819
        jmp hline
        at $F828
        jmp vline
        at $F832
        jmp clrscr
        at $F836
        jmp clrtop
        at $F847
        jmp gbascalc
        at $F864
        jmp setcol
        at $F871
        jmp scrn
        at $F940
        tya
        jmp prntax
        at $F944
        jmp prntx
        at $F948
        ldx #3
        jmp prbl2
        at $FB1E
        jmp pread
        at $FB2F
        jmp init
        at $FB39
        jmp settxt
        at $FB40
        jmp setgr
        at $FB4B
        jmp setwnd
        at $FB5B
        jmp tabv
        at $FB6F
        jmp setpwrc
        at $FBB3                ; machine ID: IIe (a2.py patches $FBC0 for --cpu)
        .byte $06
        at $FBC0
        .byte $EA
        jmp bascalc
        at $FBDD
        jmp bell1
        at $FBF0
        jmp storadv
        at $FBF4
        jmp advance
        at $FBFD
        jmp vidout
        at $FC10
        jmp bs
        at $FC1A
        jmp up
        at $FC22
VTAB:   lda CV
        jmp vtabz
        at $FC42
        jmp clreop
        at $FC58
        jmp home
        at $FC62
        jmp cr
        at $FC66
        jmp lf
        at $FC70
        jmp scroll
        at $FC9C
CLREOL: ldy CH
        jmp cleolz
        at $FCA8
WAIT:   sec                     ; (26 + 27A + 5A^2)/2 cycles including JSR
@outer: pha
@inner: sbc #1
        bne @inner
        pla
        sbc #1
        bne @outer
        rts
        at $FD0C
        jmp rdkey
        at $FD1B
KEYIN:  jmp keyin
        at $FD35
RDCHAR: jmp rdkey
        at $FD67
        jsr CROUT
        lda PROMPT
        jmp getln
        jmp getln1              ; $FD6F
        at $FD8B
        jsr CLREOL
CROUT:  lda #$8D
        jmp COUT
        at $FDDA
PRBYTE: jmp prbyte
        at $FDE3
        jmp prhex
        at $FDED
COUT:   jmp (CSWL)
COUT1:  jmp cout1               ; $FDF0
        at $FE80
        jmp setinv
        at $FE84
        jmp setnorm
        at $FE89
        jmp setkbd
        at $FE93
        jmp setvid
        at $FF3A
        lda #$87
        jmp COUT
        at $FF3F
        jmp iorest
        at $FF4A
        jmp iosave
        at $FF58
        rts
        exit                    ; $FF59 monitor cold entry
        at $FF65
        exit
        at $FF69
        exit
        at $FFFA
        .word $3FB, reset, reset
.assert VTAB = $FC22 && CROUT = $FD8E && COUT1 = $FDF0, error, "entry point moved"
