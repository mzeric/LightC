#pragma once

#include "anode.h"
#include "ra.h"
#include <map>
#include <string>
#include <cstdio>

// ── Location Manager ─────────────────────────────────────────────────

class LocationManager {
    std::map<anode, int> offsets_;
    int next_offset_;
    RegisterAllocator* ra_;
    static const char* const reg_names[4];
public:
    // Start below callee-saved register area (rbx, r12-r15 = 5 * 8 = 40 bytes)
    LocationManager(RegisterAllocator* ra = NULL)
        : next_offset_(-40), ra_(ra) {}

    void set_ra(RegisterAllocator* ra) { ra_ = ra; }

    int alloc(anode var) {
        if (offsets_.find(var) == offsets_.end()) {
            // Determine size from type
            int sz = 4; // default: int
            if (var->type) {
                int tsz = var->type->size();
                if (tsz > 0) sz = tsz;
                if (var->type->is_pointer()) sz = 8;
                // Arrays: use the full array size from type
            }
            if (sz <= 0) sz = 4;
            // Align current offset down, then allocate sz bytes
            int align = (sz >= 8) ? 8 : 4;
            next_offset_ &= ~(align - 1);
            next_offset_ -= sz;
            offsets_[var] = next_offset_;
        }
        return offsets_[var];
    }

    int get_offset(anode var) {
        auto it = offsets_.find(var);
        if (it != offsets_.end())
            return it->second;
        return alloc(var);
    }

    std::string ref(anode var) {
        if (offsets_.find(var) != offsets_.end()) {
            return format("%d(%%rbp)", offsets_[var]);
        }
        alloc(var);
        return format("%d(%%rbp)", offsets_[var]);
    }

    bool in_register(anode var) {
        if (ra_) {
            int reg = ra_->get_reg(var);
            return reg >= 0;
        }
        return false;
    }

    int stack_size() const {
        return -next_offset_;
    }

private:
    std::string format(const char* fmt, int val) {
        char buf[64];
        snprintf(buf, sizeof(buf), fmt, val);
        return std::string(buf);
    }
};

// ── Legacy Codegen Interface (kept for old codegen paths) ────────────

enum CodegenType {
    CODEGEN_DIRECT,
    CODEGEN_BURG
};

class Codegen {
public:
    virtual ~Codegen() {}
    virtual void emit_function(basic_block_t* start) = 0;
    virtual const char* name() const = 0;
};

Codegen* create_codegen(CodegenType type, LocationManager& locs);
