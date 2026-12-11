#define BUGGIN_MEM
#include "base.c"

struct {
    BumpAllocator _frame;
    Allocator* frame;
    BumpAllocator _sim;
    Allocator* sim;
    Allocator* stable;
} mem;

bool mem_init(void) {
    mem.stable = nullptr;
    mem._frame = (BumpAllocator){ MRW_BUMP_IMPL };
    mem.frame = (Allocator*)&mem._frame;
    mem._sim = (BumpAllocator){ MRW_BUMP_IMPL };
    mem.sim = (Allocator*)&mem._sim;
    return true;
}
