OBJS=token.o anode.o main.o decl.o ssa_cons2.o parse.o dfa.o ra.o lower.o \
     ssa_cons.o ssa_destruct.o emit.o isel.o burg.o codegen_burg.o \
     emit_final.o backend_pipeline.o types.o
Headers= anode.h

CFLAGS=-g -std=c++0x
CXXFLAGS=-g -std=c++0x
LDFLAGS=

all: lc
lc: ${OBJS} ${Headers}
	${CXX} ${CXXFLAGS} ${OBJS} ${LDFLAGS} -g -o lc
parse.cc : parse.y
	bison -d -o parse.cc parse.y
token.cpp : token.l parse.cc
	flex -t token.l > token.cpp
%.o:%.c ${Headers}

clean:
	rm -f *.o parse.cc parse.hh token.cpp lc
.PHONY: all clean