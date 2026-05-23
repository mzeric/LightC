#include "codegen.h"
#include "isel.h"
#include <cstdio>
#include <cstring>

// ── Direct Codegen (existing isel code, printf-based) ────────────────

class DirectCodegen : public Codegen {
    LocationManager &locs_;
public:
    DirectCodegen(LocationManager &locs) : locs_(locs) {}

    const char* name() const override { return "direct"; }

    void emit_function(basic_block_t *start) override {
        // Use the old printf-based select_instructions
        select_instructions(start, locs_);
    }
};