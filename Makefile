OBJS=token.o anode.o main.o decl.o ssa_cons2.o parse.o dfa.o ra.o lower.o \
     ssa_cons.o code.o code_legacy.o code_olive.o backend.o \
     ssa_destruct.o emit.o isel.o burg.o codegen_burg.o emit_final.o backend_pipeline.o
Headers= anode.h

# Try to detect Lua via pkg-config
LUA_PC := $(shell pkg-config --exists lua5.2 && echo lua5.2 || \
                      (pkg-config --exists lua5.3 && echo lua5.3 || \
                      (pkg-config --exists lua5.4 && echo lua5.4 || \
                      (pkg-config --exists luajit && echo luajit || echo ""))))

# Try to detect Guile via pkg-config
GUILE_PC := $(shell pkg-config --exists guile-2.0 && echo guile-2.0 || \
                       (pkg-config --exists guile-2.2 && echo guile-2.2 || \
                       (pkg-config --exists guile-3.0 && echo guile-3.0 || echo "")))

CFLAGS=-g -std=c++0x
CXXFLAGS=-g -std=c++0x
LDFLAGS=

ifdef LUA_PC
CXXFLAGS += -DHAVE_LUA $(shell pkg-config --cflags $(LUA_PC))
CFLAGS   += -DHAVE_LUA $(shell pkg-config --cflags $(LUA_PC))
LDFLAGS  += $(shell pkg-config --libs $(LUA_PC))
$(info Lua detected: $(LUA_PC))
else
$(info Lua not found - building without Lua scripting support)
endif

ifdef GUILE_PC
CXXFLAGS += -DHAVE_GUILE $(shell pkg-config --cflags $(GUILE_PC))
CFLAGS   += -DHAVE_GUILE $(shell pkg-config --cflags $(GUILE_PC))
LDFLAGS  += -lguile-2.0
$(info Guile detected: $(GUILE_PC))
else
$(info Guile not found - building without Guile scripting support)
endif

bison=bison
all: lc
lc: ${OBJS} ${Headers}
	${CXX} ${CXXFLAGS} ${OBJS} ${LDFLAGS} -g -o lc
.l.cpp:
parse.cc : parse.y
	${bison} -d -o parse.cc parse.y
token.cpp : token.l
	${bison} -d -o parse.cc parse.y
	flex -t token.l > token.cpp
%.o:%.c ${Headers}

clean:
	rm -f *.o parse.cc parse.hh token.cpp lc
.PHONY: all clean