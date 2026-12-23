* Hi-res colour bars (Merlin syntax). Try:  ./a2 window examples/bars.s
HGR      EQU   $F3E2
KBD      EQU   $C000
KBDSTRB  EQU   $C010
PTR      EQU   $06

         ORG   $6000
START    JSR   HGR        ; clear and show hi-res page 1
         LDA   #$00
         STA   PTR
         LDA   #$20
         STA   PTR+1
]PAGE    LDY   #$00
]BYTE    TYA              ; column 0-39 within each 128-byte group
         AND   #$7F
         LSR
         LSR
         AND   #$0E       ; colour changes every 8 columns
         TAX
         TYA
         AND   #$01       ; even and odd columns need different bytes
         BEQ   :EVEN
         INX
:EVEN    LDA   COLORS,X
         STA   (PTR),Y
         INY
         BNE   ]BYTE
         INC   PTR+1
         LDA   PTR+1
         CMP   #$40
         BNE   ]PAGE
WAITKEY  LDA   KBD
         BPL   WAITKEY
         STA   KBDSTRB
         LDA   $C051      ; back to text
         RTS

COLORS   HEX   552A,2A55,D5AA,AAD5,7F7F,0000,552A,2A55
