; Smallest useful program (ca65 syntax). Try:  ./a2 run examples/hello.s
COUT = $FDED

        .org $6000
start:  ldx #0
loop:   lda msg,x
        beq done
        jsr COUT
        inx
        bne loop
done:   rts

msg:    .byte $8D                       ; the Apple wants bit 7 set on text
        .repeat .strlen("HELLO, APPLE IIE"), i
        .byte .strat("HELLO, APPLE IIE", i) | $80
        .endrepeat
        .byte $8D, 0
