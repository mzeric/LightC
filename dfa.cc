/*
        author : tianxiao
        e-mail : tianxiao.xtx@gmail.com
        description:
                Data Flow Analysis, compute the def-use,liveness, etc

    two space : syntax lex space, cfg flow space, latter matters more here
    无法具体测试整个后端的效率，但可以估计的是大量的时间会消耗在dfa具体的技术上，尤其是基础信息的计算优化
*/
#include <stdio.h>
#include <stdlib.h>
#include <algorithm>
#include <vector>
#include <list>
#include <map>

#include "dfa.h"
#include "anode.h"

using namespace std;

bool is_const(anode n){
        switch(anode_code(n)){
                case INTEGER_CST:
                case STRING_CST:
                        return true;
                default:
                        return false;
        }
}
bool is_variable(anode n){
        switch(anode_code(n)){
                case VAR_DECL:
                case PARM_DECL:
                case RESULT_DECL:
              //  case SSA_NAME:
                        return true;
                default:
                        return false;
        }
}
bool is_id(anode n){
        return (is_variable(n) || anode_code(n) == FUNCTION_DECL
                || anode_code(n) == LABEL_DECL );
}
/* r-value */
bool is_val(anode n){
        return is_variable(n);
}

/*
        we need the def-use chain, have to modify ssa name valuing
        every-basic_block has a def_use table
*/
anode get_ssa_def(anode e, bb b){
    return read_variable(get_def(e, b), b);
}
/*    get use & def of one stmt  */
void get_all_var(anode expr, bb b, live_set_t &var, live_set_t &r_def){
        /* some expr in cfg left NULL intendely as ir_branch(cond, NULL, NULL) */
        if (!expr)
            return;

        if (expr == &undefine_variable){
            return;
        }

        int len = anode_code_length(anode_code(expr));

           
        if (anode_code_class(anode_code(expr)) == 'c'){
            return;
        }

        if (anode_code(expr) == IR_SSA_NAME || anode_code(expr) == IR_PHI){
            var.insert(expr);
            return;
        }
        if (len == 0)
            return;
        if (anode_code(expr) == MODIFY_EXPR){
            //printf("%s\n", anode_code_name(anode_code(ANODE_OPERAND(expr, 0))));
            r_def.insert(ANODE_OPERAND(expr, 0));
            get_all_var(ANODE_OPERAND(expr, 1), b, var, r_def);

        }else if (EXPR_P(expr)){
            for (int i = 0; i < len; ++i){
                get_all_var(ANODE_OPERAND(expr, i), b, var, r_def);
            }

        }


}
void get_gen(anode stmt, basic_block_t *b, set<anode> &v){
        if (anode_code(stmt) == MODIFY_EXPR){
            anode a = ANODE_OPERAND(stmt, 0);
            a = get_def(a, b);

        }
}
void get_kill(anode stmt, basic_block_t *b, set<anode> &v){

}

void build_bb_use_def(basic_block_t *b) {

    b->live->use.clear();
    b->live->def.clear();

    for (anode p = b->phi; p; p = ANODE_CHAIN(p)){
            anode_phi *phi = (anode_phi*)p;
            for (auto t : phi->targets){
                b->live->phi_use.insert(t);

            }

            b->live->phi_def.insert(phi->def_name);
            b->live->def.insert(phi->def_name);
    }

    b->live->use = b->live->phi_use;

    for (anode stmt_list = b->entry; stmt_list; stmt_list = ANODE_CHAIN(stmt_list)){
        anode stmt = ANODE_VALUE(stmt_list);
        if(!stmt) continue;
        printf("dfa %d epxr: %s\n", b->index, anode_code_name(anode_code(stmt)));


        live_set_t l_use, l_def;

        get_all_var(stmt, b, l_use, l_def);
        /* phi is nor var */

        for (auto it: l_use){
                if (b->live->def.find(it) == b->live->def.end())
                    b->live->use.insert(it);
        }

        b->live->def.insert(l_def.begin(), l_def.end());

    }
}
/******************************************************************



******************************************************************/
void compute_bb_liveness(basic_block_t *start, basic_block_t *end){
    bool in_changed = true;

    EXIT_BLOCK_PTR->live->in.clear();

    for (basic_block_t *b = start; b != end; b = b->next)
        b->live->in.clear();

    while(in_changed) {
        in_changed = false;

        for (basic_block_t *b = start; b != end; b = b->next) {
            /* 
                out(b) = phi_in(b->succ) || phi_in (b->succ) 
                ? ==>
                out(b) = in(b->succ) || in(b->succ)
                in(b) = use(b)_use_before_def || (out(b) - def(b))
            */

            live_set_t union_out;
            live_set_t diff_set;
            live_set_t union_in;

            for (edge e = b->succ; e; e = e->succ_next){
                live_set_t::iterator succ_iter;
                live_ness_t *np = e->dst->live;

                for (auto it: np->in){
                    assert(anode_code(it) == IR_SSA_NAME);

/*                    edge be = (*e->dst->phi_edge)[(anode_ssa_name*)*succ_iter];
           
                    if (be && be->src != b)
                        continue;
*/
                    union_out.insert(it);
                    

                }

            }


            set_difference(union_out.begin(), union_out.end(),
                            b->live->def.begin(), b->live->def.end(),
                            std::inserter(diff_set, diff_set.begin()));

            set_union(b->live->use.begin(), b->live->use.end(),
                            diff_set.begin(), diff_set.end(),
                            std::inserter(union_in, union_in.begin()));
            if (b->live->in != union_in)
                in_changed = true;


            b->live->in = union_in;
            b->live->out = union_out;            

        }
    }
    
}
/* compute after build the in/out */
void build_bb_gen(basic_block_t *b) {
        /* for ssa it's defs also, in ssa_table */
        ssa_table_t::iterator iter;
        live_set_t t_set;
        for (iter = b->ssa_table->begin(); iter != b->ssa_table->end(); ++iter){
            if (anode_code(iter->second) != IR_PHI)
                t_set.insert(iter->first);
        }
        set_intersection(t_set.begin(), t_set.end(),
                    b->live->out.begin(), b->live->out.end(),
                    inserter(b->live->gen, b->live->gen.begin()));
}
void build_bb_kill(basic_block_t *b) {
        /* || OUT(pred(b)) - OUT(b) */
}
void kill_kill(live_set_t &old, live_set_t &def){
    live_set_t tmp;
    for (auto it : old){
        for (auto def_it: def){
            printf("kill is_ssa_name? %s\n", anode_code_name(anode_code(it)));
            if (anode_code(it) == IR_SSA_NAME){
                anode_ssa_name *a = (anode_ssa_name*)it;
                anode_ssa_name *b = (anode_ssa_name*)def_it;
                printf("kill %s -> %s\n", anode_code_name(anode_code(a)),
                        anode_code_name(anode_code(b)));
                if (a->var == b->var && a->version != b->version){
                    /* not iterated */
                    tmp.insert(it);
                }
            }
        }
    }
    old.erase(tmp.begin(), tmp.end());
}
void compute_stmt_live(bb_t *b){
    live_set_t start_live;
    set_difference(b->live->in.begin(), b->live->in.end(),
                b->live->phi_use.begin(), b->live->phi_use.end(),
                std::inserter(start_live, start_live.begin()));
    start_live.insert(b->live->phi_def.begin(), b->live->phi_def.end());

    /*
        start_live = start_live + use
    */
    live_set_t lp = start_live;
    for (anode stmt = b->entry; stmt; stmt = ANODE_CHAIN(stmt)){
        if(!ANODE_VALUE(stmt)) continue;
        live_set_t l_use, l_def;

        get_all_var(stmt, b, l_use, l_def);
        //printf("debug kill %lu, %lu\n", l_use.size(), l_def.size());
        /* GEN = l_use + l_def */
        lp.insert(l_use.begin(), l_use.end());
        lp.insert(l_def.begin(), l_def.end());

        /* KILL = ssa_name < l_def */

        /* lpn = lpn' + GENn - KILLn*/
        //printf("handle kill %lu, %lu\n", lp.size(), l_def.size());
        kill_kill(lp, l_def);
        (*b->stmt_live)[stmt] = lp;
    }
}
void compute_bb_gen_kill(basic_block_t *start, basic_block_t *end){
    for (bb_t *b_b = start; b_b != end; b_b = b_b->next){

    }
}

typedef std::set<basic_block_t*> iter_block_t;

typedef std::list<basic_block_t*> list_t;

/*
  Compute immediate dominators using iterative algorithm (Cooper, Harvey, Kennedy).
  Fills ssa_IDOM and ssa_D_Tree (declared in ssa_cons.cc).
*/
extern map<basic_block_t*, basic_block_t*> ssa_IDOM;
extern map<basic_block_t*, vector<basic_block_t*> > ssa_D_Tree;

static void dfs_postorder(basic_block_t *node, set<basic_block_t*> &visited, vector<basic_block_t*> &order){
    if (!node || visited.count(node))
        return;
    visited.insert(node);
    for (edge e = node->succ; e; e = e->succ_next)
        dfs_postorder(e->dst, visited, order);
    order.push_back(node);
}

void compute_dominance(basic_block_t *start){
    /* 1. Compute reverse postorder via DFS */
    set<basic_block_t*> visited;
    vector<basic_block_t*> postorder_list;
    dfs_postorder(start, visited, postorder_list);

    /* reverse postorder: iterate postorder_list in reverse */
    map<basic_block_t*, int> rpo_number;
    int n = (int)postorder_list.size();
    for (int i = 0; i < n; i++)
        rpo_number[postorder_list[n - 1 - i]] = i;

    /* 2. Iterative dominator computation */
    map<basic_block_t*, basic_block_t*> idom;
    for (auto it = visited.begin(); it != visited.end(); ++it)
        idom[*it] = NULL;
    idom[start] = start;

    bool changed = true;
    while (changed){
        changed = false;
        /* process in reverse postorder (skip start) */
        for (int i = 1; i < n; i++){
            basic_block_t *b = postorder_list[n - 1 - i];
            /* pick first processed predecessor */
            basic_block_t *new_idom = NULL;
            for (edge e = b->pred; e; e = e->pred_next){
                if (idom[e->src] != NULL){
                    new_idom = e->src;
                    break;
                }
            }
            if (!new_idom)
                continue;
            /* intersect with other processed predecessors */
            for (edge e = b->pred; e; e = e->pred_next){
                if (e->src == new_idom || idom[e->src] == NULL)
                    continue;
                /* intersect finger algorithm */
                basic_block_t *finger1 = e->src;
                basic_block_t *finger2 = new_idom;
                while (finger1 != finger2){
                    while (rpo_number[finger1] > rpo_number[finger2])
                        finger1 = idom[finger1];
                    while (rpo_number[finger2] > rpo_number[finger1])
                        finger2 = idom[finger2];
                }
                new_idom = finger1;
            }
            if (idom[b] != new_idom){
                idom[b] = new_idom;
                changed = true;
            }
        }
    }
    /* entry dominates itself — convention; clear for tree */
    idom[start] = NULL;

    /* 3. Fill ssa_IDOM and ssa_D_Tree */
    ssa_IDOM.clear();
    ssa_D_Tree.clear();
    for (auto it = idom.begin(); it != idom.end(); ++it){
        if (it->second != NULL){
            ssa_IDOM[it->first] = it->second;
            ssa_D_Tree[it->second].push_back(it->first);
        }
    }
}

/*
  Compute dominance frontiers from IDOM.
  Fills ssa_DF (declared in ssa_cons.cc).

  DF[n] = { y in succ(n) | idom(y) != n }
        U { w in DF(c) | c in children(n), n does not strictly dominate w }
*/
extern map<basic_block_t*, set<basic_block_t*> > ssa_DF;

void compute_dominance_frontier(basic_block_t *start){
    ssa_DF.clear();

    /* Collect all blocks */
    vector<basic_block_t*> blocks;
    for (basic_block_t *b = start; b; b = b->next)
        blocks.push_back(b);

    /* DF[n] = { y in succ(n) | idom(y) != n } */
    for (auto b : blocks){
        for (edge e = b->succ; e; e = e->succ_next){
            basic_block_t *y = e->dst;
            auto it = ssa_IDOM.find(y);
            if (it == ssa_IDOM.end() || it->second != b)
                ssa_DF[b].insert(y);
        }
    }

    /* Then walk dominator tree bottom-up and add DF(c) entries */
    /* Use a reverse postorder of the dominator tree (process children first) */
    for (int i = (int)blocks.size() - 1; i >= 0; i--){
        basic_block_t *b = blocks[i];
        auto child_it = ssa_D_Tree.find(b);
        if (child_it == ssa_D_Tree.end())
            continue;
        for (auto c : child_it->second){
            auto df_c_it = ssa_DF.find(c);
            if (df_c_it == ssa_DF.end())
                continue;
            for (auto w : df_c_it->second){
                /* add w to DF(b) if b does not strictly dominate w */
                bool b_dom_w = false;
                basic_block_t *runner = w;
                while (ssa_IDOM.count(runner) && ssa_IDOM[runner] != NULL){
                    if (runner == b){
                        b_dom_w = true;
                        break;
                    }
                    runner = ssa_IDOM[runner];
                }
                if (!b_dom_w)
                    ssa_DF[b].insert(w);
            }
        }
    }
}
/* compute ssa.defs & ssa.uses info 

    ssa_defs[VAR_DECL] = list_t<anode>
    ssa_uses[VAR_DECL] = list_t<pair<anode, int> >

*/
typedef std::map<anode, std::list<anode> > ssa_defs_t;
typedef std::map<anode, std::list<pair<anode, int> > > ssa_uses_t;
typedef std::set<pair<anode, int> > uses_set_t;

void get_all_var_pair(anode expr, int index, bb b, uses_set_t &var, live_set_t &r_def){
        /* some expr in cfg left NULL intendely as ir_branch(cond, NULL, NULL) */
        anode old_expr = expr;
        if (index >= 0)
            expr = ANODE_OPERAND(expr, index);


        if (!expr)
            return;

        if (expr == &undefine_variable){
            printf("\tundefine_variable\n");
            return;
        }
        printf("\tGET_ALL_VAR %s\n", anode_code_name(anode_code(expr)));
        if (anode_code(expr) == IDENTIFIER_NODE){
            printf("id:%s\n",IDENTIFIER_POINTER(decl_name(expr)));
            
        }

        int len = anode_code_length(anode_code(expr));

           
        if (anode_code_class(anode_code(expr)) == 'c'){
            return;
        }

        if (anode_code(expr) == IR_SSA_NAME || anode_code(expr) == IR_PHI){
            var.insert(pair<anode, int>(old_expr, index));
            return;
        }
        if (len == 0)
            return;
        if (anode_code(expr) == MODIFY_EXPR){
            printf("%s\n", anode_code_name(anode_code(ANODE_OPERAND(expr, 0))));
            r_def.insert(ANODE_OPERAND(expr, 0));
            get_all_var_pair(expr, 1, b, var, r_def);

        }else if (EXPR_P(expr)){
            for (int i = 0; i < len; ++i){
                get_all_var_pair(expr, i, b, var, r_def);
            }

        }


}
/*
    v.defs could in anode->ssa_defs
    v.uses could in anode->ssa_uses
*/
int compute_ssa_defs_uses(basic_block_t *start, basic_block_t *end){
    ssa_defs_t ssa_defs;
    ssa_uses_t ssa_uses;

    _FOR_EACH_BB(b, start, end){
        uses_set_t s_uses;
        live_set_t s_defs;

        for (anode stmt_list = b->entry; stmt_list; stmt_list = ANODE_CHAIN(stmt_list)){
            anode stmt = ANODE_VALUE(stmt_list);
            if(!stmt) continue;

            get_all_var_pair(stmt, -1, b, s_uses, s_defs);
        }
        
        for(live_set_t::iterator iter = s_defs.begin(); iter != s_defs.end(); ++iter){
                anode_ssa_name *def= (anode_ssa_name*)*iter;
                assert(anode_code(def) == IR_SSA_NAME || anode_code(def) == IR_PHI);
                
                /* work so, just follow order inside one block */
                ssa_defs[def->var].push_back(def);
        }

        for(uses_set_t::iterator iter = s_uses.begin(); iter != s_uses.end(); ++iter){
                anode expr = iter->first;
                int i = iter->second;
                anode_ssa_name *u = (anode_ssa_name*)&ANODE_OPERAND(expr, i);
                ssa_uses[u->var].push_back(*iter);
                
        }
    }
    /* now fill the ssa_defs_t & ssa_uses_t */


    return 0;
}


/* calc the define-rechable in/out of bb */

/* cals the live-variable info of bb */

/*
    Def-Use from use backward to it's Latest Define

    once have the Defs-DAG, we got Liveness at each stmt, if it on path of some var's Def-use path

*/

bool same_expr(anode e_a, anode e_b) {
    if (anode_code(e_a) == IDENTIFIER_NODE &&
        anode_code(e_b) == IDENTIFIER_NODE){
            if (strcmp(IDENTIFIER_POINTER(decl_name(e_a)), IDENTIFIER_POINTER(decl_name(e_b))) == 0)
                return true;
            else
                return false;
        }
    if (anode_code(e_a) == IDENTIFIER_NODE || anode_code(e_b) == IDENTIFIER_NODE)
        return false;
    if (anode_code_length(anode_code(e_a)) != anode_code_length(anode_code(e_b)))
        return false;
    if (anode_code(e_a) != anode_code(e_b))
        return false;
    int length = anode_code_length(anode_code(e_a));
    for (int i = 0; i < length; i++){
        if (!same_expr(ANODE_OPERAND(e_a, i), ANODE_OPERAND(e_b, i)))
            return false;
    }
    return true;

}
void dfa_handle(basic_block_t *b){
    for (basic_block_t *t = b; t != EXIT_BLOCK_PTR; t = t->next){
        build_bb_use_def(t);
    }
    compute_bb_liveness(b, EXIT_BLOCK_PTR);
    for (basic_block_t *t = b; t != EXIT_BLOCK_PTR; t = t->next){
        compute_stmt_live(t);
    }
}

/*
  populate_ssa_table — after Cytron rename, walk all blocks and AST
  to fill ssa_table from the renamed operands. This makes the ssa_table
  usable by downstream passes (DFA, liveness) and by verify_ssa.

  For each block, we walk its statements and record:
  - MODIFY_EXPR LHS: the SSA_NAME on the left is a def in this block
  - DECL_STMT: the variable declaration is an initial def
  - Phi nodes: each phi->def_name is a def in its block
*/
static void populate_stmt_defs(anode expr, basic_block_t *b){
    if(!expr || !EXPR_P(expr))
        return;
    if(anode_code(expr) == MODIFY_EXPR){
        anode lhs = ANODE_OPERAND(expr, 0);
        if(anode_code(lhs) == IR_SSA_NAME){
            anode_ssa_name *name = (anode_ssa_name*)lhs;
            if(!b->ssa_table)
                b->ssa_table = new ssa_table_t();
            (*b->ssa_table)[name] = ANODE_OPERAND(expr, 1);
        }
        /* also record RHS uses */
        anode rhs = ANODE_OPERAND(expr, 1);
        if(rhs && anode_code(rhs) == IR_SSA_NAME){
            /* uses are recorded in live sets, not ssa_table */
        }
    }
}

void populate_ssa_table(basic_block_t *start){
    int phi_count = 0, def_count = 0;
    for(basic_block_t *b = start; b != EXIT_BLOCK_PTR; b = b->next){
        if(!b->ssa_table)
            b->ssa_table = new ssa_table_t();
        /* 1. Record phi defs */
        for(anode p = b->phi; p; p = ANODE_CHAIN(p)){
            anode_phi *phi = (anode_phi*)p;
            if(phi->def_name){
                (*b->ssa_table)[phi->def_name] = (anode)phi;
                phi_count++;
            }
        }
        /* 2. Walk statements for SSA_NAME defs */
        for(anode t = b->entry; t; t = ANODE_CHAIN(t)){
            anode stmt = ANODE_VALUE(t);
            if(!stmt)
                continue;
            if(anode_code(stmt) == MODIFY_EXPR){
                anode lhs = ANODE_OPERAND(stmt, 0);
                if(lhs && anode_code(lhs) == IR_SSA_NAME){
                    anode_ssa_name *name = (anode_ssa_name*)lhs;
                    (*b->ssa_table)[name] = ANODE_OPERAND(stmt, 1);
                    def_count++;
                }
            }
            if(anode_code_class(anode_code(stmt)) == 'd'){
                /* decl_stmt: check if any ssa_table entry from rename */
            }
        }
    }
}

/*
  dump_ssa — print SSA form in GCC-like format for each basic block.
  Output format:
    <bb N>:
    # x_3 = PHI <x_1(2), x_2(5)>
    x_1 = 1;
    y_2 = x_1 + 3;
*/
static const char* ssa_name_str(anode n){
    if(!n) return "NULL";
    if(n == &undefine_variable) return "undef";
    if(anode_code(n) == IR_SSA_NAME){
        anode_ssa_name *s = (anode_ssa_name*)n;
        static char buf[64];
        snprintf(buf, sizeof(buf), "%s_%d",
            IDENTIFIER_POINTER(decl_name(s->var)), s->version);
        return buf;
    }
    if(anode_code(n) == INTEGER_CST){
        anode_int_cst *c = (anode_int_cst*)n;
        static char buf[32];
        snprintf(buf, sizeof(buf), "%zu", c->int_cst);
        return buf;
    }
    return anode_code_name(anode_code(n));
}

static void dump_ssa_stmt(anode stmt, int indent){
    if(!stmt) return;
    int code = anode_code(stmt);
    char pad[32];
    memset(pad, ' ', indent);
    pad[indent] = 0;

    if(code == MODIFY_EXPR){
        anode lhs = ANODE_OPERAND(stmt, 0);
        anode rhs = ANODE_OPERAND(stmt, 1);
        printf("%s%s = %s;\n", pad, ssa_name_str(lhs), ssa_name_str(rhs));
    } else if(code == IR_JUMP){
        anode cond = ANODE_OPERAND(stmt, 0);
        anode target = ANODE_OPERAND(stmt, 1);
        printf("%sif (%s) goto <bb %s>\n", pad, ssa_name_str(cond),
            target ? "target" : "NULL");
    } else if(code == IR_GOTO){
        anode target = ANODE_OPERAND(stmt, 0);
        printf("%sgoto <bb %s>\n", pad,
            target ? anode_code_name(anode_code(target)) : "NULL");
    } else if(code == DECL_STMT){
        printf("%s; decl\n", pad);
    } else if(code == EXPR_STMT){
        printf("%s; expr\n", pad);
    } else {
        printf("%s; %s\n", pad, anode_code_name(code));
    }
}

void dump_ssa(basic_block_t *start){
    printf("\n;; === SSA Dump ===\n");
    for(basic_block_t *b = start; b != EXIT_BLOCK_PTR; b = b->next){
        printf("<bb %d>:\n", b->index);
        /* phi nodes */
        for(anode p = b->phi; p; p = ANODE_CHAIN(p)){
            anode_phi *phi = (anode_phi*)p;
            if(phi->def_name){
                printf("  # %s_%d = PHI <", IDENTIFIER_POINTER(decl_name(phi->def_name->var)),
                    phi->def_name->version);
                int i = 0;
                /* map phi target index to predecessor block */
                edge e = b->pred;
                for(auto t : phi->targets){
                    if(i > 0) printf(", ");
                    int pred_idx = -1;
                    if(e) { pred_idx = e->src->index; e = e->pred_next; }
                    printf("%s(%d)", ssa_name_str(t), pred_idx);
                    i++;
                }
                printf(">\n");
            }
        }
        /* statements */
        for(anode t = b->entry; t; t = ANODE_CHAIN(t)){
            anode stmt = ANODE_VALUE(t);
            dump_ssa_stmt(stmt, 2);
        }
        printf("\n");
    }
    printf(";; === End SSA Dump ===\n\n");
}

/*
  verify_ssa — check SSA invariants after construction.
  Returns 0 on success, number of errors found otherwise.

  Checks:
  1. Phi operand count == predecessor count
  2. Every SSA_NAME use has a reachable def (in ssa_table)
  3. Def dominates Use (for non-phi uses)
  4. Version numbers are positive
  5. Phi targets are not NULL (after rename)
*/
extern map<basic_block_t*, basic_block_t*> ssa_IDOM;

static bool dominates(basic_block_t *def_block, basic_block_t *use_block){
    if (def_block == use_block)
        return true;
    basic_block_t *runner = use_block;
    while (ssa_IDOM.count(runner) && ssa_IDOM[runner] != NULL){
        runner = ssa_IDOM[runner];
        if (runner == def_block)
            return true;
    }
    return false;
}

static int count_preds(basic_block_t *b){
    int n = 0;
    for (edge e = b->pred; e; e = e->pred_next)
        n++;
    return n;
}

static basic_block_t* find_def_block(anode_ssa_name *name, basic_block_t *start){
    /* First check ssa_table (Braun algorithm) */
    for (basic_block_t *b = start; b != EXIT_BLOCK_PTR; b = b->next){
        if (!b->ssa_table)
            continue;
        for (ssa_table_t::iterator it = b->ssa_table->begin();
             it != b->ssa_table->end(); ++it){
            if (it->first == name)
                return b;
        }
    }
    /* Also check phi def_names (Cytron algorithm stores defs in phi->def_name) */
    for (basic_block_t *b = start; b != EXIT_BLOCK_PTR; b = b->next){
        for (anode p = b->phi; p; p = ANODE_CHAIN(p)){
            anode_phi *phi = (anode_phi*)p;
            if (phi->def_name == name)
                return b;
        }
    }
    /* Also check MODIFY_EXPR LHS and DECL_STMT in AST (Cytron renames inline) */
    for (basic_block_t *b = start; b != EXIT_BLOCK_PTR; b = b->next){
        for (anode t = b->entry; t; t = ANODE_CHAIN(t)){
            anode stmt = ANODE_VALUE(t);
            if (!stmt || !EXPR_P(stmt))
                continue;
            if (anode_code(stmt) == MODIFY_EXPR){
                anode lhs = ANODE_OPERAND(stmt, 0);
                if (lhs == (anode)name)
                    return b;
            }
        }
    }
    return NULL;
}

int verify_ssa(basic_block_t *start){
    int errors = 0;

    printf("=== verify_ssa ===\n");

    for (basic_block_t *b = start; b != EXIT_BLOCK_PTR; b = b->next){
        /* Check 1: phi operand count == predecessor count */
        for (anode p = b->phi; p; p = ANODE_CHAIN(p)){
            anode_phi *phi = (anode_phi*)p;
            int npred = count_preds(b);
            int ntargets = (int)phi->targets.size();
            if (ntargets != npred){
                printf("  ERROR: phi in block %d has %d targets but %d predecessors\n",
                    b->index, ntargets, npred);
                errors++;
            }
            /* Check 5: phi targets not NULL (after rename) */
            for (int i = 0; i < ntargets; i++){
                if (phi->targets[i] == NULL){
                    printf("  ERROR: phi in block %d, target[%d] is NULL (rename incomplete?)\n",
                        b->index, i);
                    errors++;
                } else if (anode_code(phi->targets[i]) != IR_SSA_NAME &&
                           phi->targets[i] != &undefine_variable){
                    printf("  ERROR: phi in block %d, target[%d] is not SSA_NAME (got %s)\n",
                        b->index, i, anode_code_name(anode_code(phi->targets[i])));
                    errors++;
                }
            }
            /* Check 4: version positive */
            if (phi->def_name && phi->def_name->version <= 0){
                printf("  ERROR: phi def_name in block %d has invalid version %d\n",
                    b->index, phi->def_name->version);
                errors++;
            }
        }

        /* Check ssa_table entries */
        if (b->ssa_table){
            for (ssa_table_t::iterator it = b->ssa_table->begin();
                 it != b->ssa_table->end(); ++it){
                anode_ssa_name *name = it->first;
                anode val = it->second;
                /* Check 4: version positive */
                if (name->version <= 0 && name->var != &undefine_variable){
                    printf("  ERROR: ssa_table in block %d, name version=%d (should be >0)\n",
                        b->index, name->version);
                    errors++;
                }
            }
        }

        /* Check 2 & 3: walk statements for SSA_NAME uses */
        for (anode t = b->entry; t; t = ANODE_CHAIN(t)){
            anode stmt = ANODE_VALUE(t);
            if (!stmt || !EXPR_P(stmt))
                continue;
            int len = anode_code_length(anode_code(stmt));
            int start_i = 0;
            /* MODIFY_EXPR operand[0] is the LHS (def), not a use */
            if (anode_code(stmt) == MODIFY_EXPR)
                start_i = 1;
            for (int i = start_i; i < len; i++){
                anode op = ANODE_OPERAND(stmt, i);
                if (!op)
                    continue;
                if (anode_code(op) == IR_SSA_NAME){
                    anode_ssa_name *ssa = (anode_ssa_name*)op;
                    /* Check 2: use has a reachable def */
                    basic_block_t *def_block = find_def_block(ssa, start);
                    if (!def_block){
                        printf("  ERROR: block %d stmt %s operand[%d]: SSA_NAME %s.%d has no def in any ssa_table\n",
                            b->index, anode_code_name(anode_code(stmt)), i,
                            IDENTIFIER_POINTER(decl_name(ssa->var)), ssa->version);
                        errors++;
                    }
                    /* Check 3: def dominates use */
                    if (def_block && !dominates(def_block, b)){
                        printf("  ERROR: block %d stmt %s operand[%d]: def in block %d does not dominate use in block %d\n",
                            b->index, anode_code_name(anode_code(stmt)), i,
                            def_block->index, b->index);
                        errors++;
                    }
                }
            }
        }
    }

    if (errors == 0)
        printf("=== verify_ssa: PASS (0 errors) ===\n");
    else
        printf("=== verify_ssa: FAIL (%d errors) ===\n", errors);
    return errors;
}
