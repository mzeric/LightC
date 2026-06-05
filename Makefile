OBJS=token.o anode.o main.o decl.o ssa_cons2.o parse.o dfa.o ra.o lower.o \
     ssa_cons.o ssa_destruct.o emit.o isel.o burg.o codegen_burg.o \
     emit_final.o backend_pipeline.o types.o type_rules.o builtin_registry.o semantic.o \
     symbol_table.o type_builder.o abi_x86_64.o
Headers= anode.h abi.h abi_plan.h machine_insn.h machine_value_type.h types.h type_rules.h

CFLAGS?=-g -O2 -std=c++17
CXXFLAGS?=-g -O2 -std=c++17
LDFLAGS?=

all: lc
lc: ${OBJS} ${Headers}
	${CXX} ${CXXFLAGS} ${OBJS} ${LDFLAGS} -g -o lc
parse.cc : parse.y
	bison -d -o parse.cc parse.y
token.cpp : token.l parse.cc
	flex -t token.l > token.cpp
%.o:%.cc ${Headers}
	${CXX} ${CXXFLAGS} -c -o $@ $<

%.o:%.cpp ${Headers}
	${CXX} ${CXXFLAGS} -c -o $@ $<

%.o:%.c ${Headers}

test/test_types: test/test_types.cc types.o type_rules.o types.h type_rules.h
	${CXX} ${CXXFLAGS} -I. test/test_types.cc types.o type_rules.o -o test/test_types

test/test_semantic: test/test_semantic.cc semantic.o types.o type_rules.o builtin_registry.o anode.o decl.o symbol_table.o type_builder.o
	${CXX} ${CXXFLAGS} -I. test/test_semantic.cc semantic.o types.o type_rules.o builtin_registry.o anode.o decl.o symbol_table.o type_builder.o -o test/test_semantic

test: test/test_types test/test_semantic
	./test/test_types
	./test/test_semantic

clean:
	rm -f *.o parse.cc parse.hh token.cpp lc test/test_types test/test_semantic
.PHONY: all clean test