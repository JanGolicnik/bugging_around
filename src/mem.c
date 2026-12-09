#define BUGGIN_MEM
#include "base.c"

struct {
    BumpAllocator _frame;
    Allocator* frame;
    Allocator* stable;
} mem;

bool mem_init(void) {
    mem.stable = nullptr;
    mem._frame = (BumpAllocator){ MRW_BUMP_IMPL };
    mem.frame = (Allocator*)&mem._frame;
    return true;
}
