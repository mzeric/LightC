#include "backend.h"

/* BURG instruction opcodes (from olive.h/code_olive.h) */
#ifndef ADDI
enum {
        ADDI=309, ADDRLP=295, ASGNI=53,
        CNSTI=21, CVCI=85, I0I=661, INDIRC=67,
        CNSTI4=310, ADDRGP4=311, JUMPV=312,
        ARGI4=313, MULI4=314, DIVI4=315,
        EQI4=316, GEI4=317
};
#endif

enum { EAX=0, ECX=1, EDX=2, EBX=3, ESI=6, EDI=7 };
int REG_MASK = (1<<EDI) | (1<<ESI) | (1<<EBX) | (1<<EDX) | (1<<ECX) | (1<<EAX);
int RA_MASK = 0;
int memop(NODEPTR a){
        return 3;
}
int OP_LABEL(NODEPTR p) {
        switch (p->op) {
        case CNSTI:  if (p->val == 0) return 661 /* I0I */;
        default:     return p->op;
        }
}

void emit_code(){

}
void register_alloc(){

}
