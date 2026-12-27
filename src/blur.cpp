// Turns off the game's depth of field: the blur on whatever is nearer or further than the point
// its camera focuses on, which follows the character and where they look.
//
// Each frame the renderer queues its lens filter (GXLensSimulationFilter) with a set of flags:
// 1 depth of field, 2 motion blur. The game leaves out flag 1 when its own Depth of Field option
// is off, or where an area has no such blur. The queueing function is hooked, and while the blur
// is off flag 1 is left out the same way. The game's option itself isn't touched, so with ours
// back on, or the app closed, the picture is as that option has it.
#include "common.h"
#include "MinHook.h"

namespace pm {

static volatile bool g_blur = true;  // render thread writes, the game's threads read
static bool g_hooked;

bool blur_hooked() { return g_hooked; }
bool blur_on() { return g_blur; }
void blur_set(bool on) {
    if (g_blur != on) logf("blur: depth of field %s", on ? "as the game has it" : "off");
    g_blur = on;
}

static const unsigned LENS_DEPTH_OF_FIELD = 1;

typedef void(__fastcall* QueueLensFn)(void* filter, void* ctx, int a, int b, void* c, void* d, void* e, void* f,
                                      unsigned flags, float alpha, void* g);
static QueueLensFn o_queue_lens;
static void __fastcall hk_queue_lens(void* filter, void* ctx, int a, int b, void* c, void* d, void* e, void* f,
                                     unsigned flags, float alpha, void* g) {
    if (!g_blur && mod_on()) flags &= ~LENS_DEPTH_OF_FIELD;
    o_queue_lens(filter, ctx, a, b, c, d, e, f, flags, alpha, g);
}

void blur_init() {
    // From its first instruction (rva 0xb9a6b0 in Scholar 1.03).
    uint8_t* f = find_pattern("40 53 55 41 54 41 57 48 83 EC 58 80 79 10 00 45 8B E1 45 8B F8 48 8B EA 48 8B D9 0F 84");
    g_hooked = f && MH_CreateHook(f, (void*)hk_queue_lens, (void**)&o_queue_lens) == MH_OK && MH_EnableHook(f) == MH_OK;
    logf("blur: lens filter %s", g_hooked ? "hooked" : f ? "hook FAILED" : "not found (unknown game version?)");
}

}  // namespace pm
