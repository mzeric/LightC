#include "decl.h"
#include "symbol_table.h"

anode bb_node = NULL;


void print_decl(anode node){
        if(!node)
                printf("type: null\tname: null\n");
        else if (anode_code(node) == IDENTIFIER_NODE){
                printf("ssa define: %s\n",
                        IDENTIFIER_POINTER(node));

        }else{
                const char *type_str = "unknown";
                if (node->type) type_str = node->type->to_string().c_str();
                printf("type: %s\t%s\tname: %s\n",
                        type_str,
                        anode_code_name(anode_code(node)),
                        IDENTIFIER_POINTER(decl_name(node)));

        }
}

void dump_block_list(anode l, int level){
        anode  t;
        for(t = l; t; t = ANODE_CHAIN(t)){
                if (anode_code_class(anode_code(t)) == 'd'){
                        print_decl(t);

                }else if (anode_code(t) == COMPOUND_STMT){
                        printf("compound_stmt {\n");
                        dump_block_list(((anode_expr*)t)->operands[0], level+1);
                        printf("}\n");
                }else if (anode_code(t) == IDENTIFIER_NODE){
                        printf("(identifier %s)", IDENTIFIER_POINTER(t));
                }else if (anode_code(t) == INTEGER_CST){
                        printf("(integer_cst %zu)", ((anode_int_cst*)t)->int_cst);
                }else if (anode_code(t) == COMPOUND_STMT){

                }else{
                        printf("node : %c (%s ",anode_code_class(anode_code(t)),
                         anode_code_name(anode_code(t)));
                        for(int i = 0; i < anode_code_length(anode_code(t)); i++)
                        dump_block_list(((anode_expr*)t)->operands[i], level+1);
                        printf(")\n");
        
                }
        }

}
void dump_stmt(anode stmt){

}

void push_decl(anode decl){
        /* only need to move the current_decl */
        anode_decl *d = ANODE_(ANODE_CLASS_CHECK(decl, 'd'), anode_decl);
        g_symbol_table->declare(d);
}
void push_block_note(){
        anode_list *l = new anode_list();
        ANODE_VALUE(l) = bb_node;
        g_symbol_table->declare((anode)l);
}
void push_ssa_decl(anode id, anode value){

      ANODE_CHECK(id, IDENTIFIER_NODE);
      // Note: this prepends (value, id) differently from normal declare
      // Use raw cons to preserve the value-id pairing
      anode ctx = g_symbol_table->current_context();
      anode new_ctx = anode_cons(value, id, ctx);
      // Directly update symbol table's internal state
      g_symbol_table->set_context(new_ctx);

}

anode decl_declar(anode node){
        return ANODE_CLASS_CHECK(ANODE_(node, anode_decl), 'd')->name;
}
anode get_inner_declar(anode node){
        anode name, t;
        char c = anode_code_class(anode_code(node));

        if (c != 'd') return node;
        t = node;
        while(anode_code(t) != VAR_DECL && anode_code(t) != CONST_DECL
              && anode_code(t) != PARM_DECL && anode_code(t) != FUNCTION_DECL
              && anode_code(t) != FIELD_DECL && anode_code(t) != RESULT_DECL){
            t = decl_declar(t);
        }
        return t;
}
anode decl_name(anode node){
        if(anode_code(node) == IDENTIFIER_NODE)
                return node;
        char c = anode_code_class(anode_code(node));
        if (c != 'd') return NULL;
        anode_decl *t = ANODE_(get_inner_declar(node), anode_decl);
        c = anode_code_class(anode_code(t));
        if (c != 'd') return NULL;
        return t->name;
}

anode build_var_decl(const lightc::Type *speci, anode decl){

        ANODE_CLASS_CHECK(decl, 'd');
        decl->type = speci;
        return decl;
}
anode build_parm_decl(const lightc::Type *speci, anode parm){
        // parm is a VAR_DECL from direct_declarator with name set
        ANODE_CLASS_CHECK(parm, 'd');
        anode_decl *d = (anode_decl*)parm;
        d->code = PARM_DECL;
        const lightc::Type *ty = speci;
        if (ty) {
                for (int i = 0; i < d->pointer_depth; i++)
                        ty = g_type_ctx->get_pointer_type(ty);
                // C standard 6.7.6.3p7: a parameter declared with array type
                // is adjusted to "pointer to element type". Apply only the
                // outermost dimension (the rest stay as part of the element type).
                if (d->array_length != 0)
                        ty = g_type_ctx->get_pointer_type(ty);
        }
        d->type = ty;
        return parm;
}
anode build_func_decl(anode name, anode parms ){
        anode_decl *t = new anode_decl();
        t->code = FUNCTION_DECL;
        // Extract the IDENTIFIER_NODE from the declarator
        anode id = decl_name(name);
        if (id && anode_code(id) == IDENTIFIER_NODE)
                t->name = id;
        else
                t->name = name;
        // Store parms list for later FunctionType construction in declaration rule
        t->initial = parms;
        return t;
}
anode build_if_else(anode cond, anode if_true, anode if_else){
        return NULL;
}
anode build_stmt(int code, ...){
        anode_expr    *t;
        va_list       vp;
        int           length;
        int           i;
        va_start(vp, code);
        t = new anode_expr(code);
        length = anode_code_length(code);

        for (i = 0; i < length; i++){
            ANODE_OPERAND (t, i) = va_arg(vp, anode);
        }

        va_end(vp);
	t->decl_outer = g_symbol_table->current_context();
        return t;
}
/*
 *
 *  called by lower 
 *
 */
anode build_ir_len(int code, int len, ...){
        anode_expr    *t;
        va_list       vp;
        int           length;
        int           i;
        va_start(vp, len);
        t = new anode_expr(code);

        for (i = 0; i < len; i++){
            ANODE_OPERAND (t, i) = va_arg(vp, anode);
        }

        va_end(vp);

        return t;
}


anode get_last_stmt(anode tree){
    return chain_last(tree);
}
anode add_stmt(anode *dst, anode src){
    anode last = get_last_stmt(*dst);
    ANODE_CHAIN(last) = src;
      return NULL;
}

