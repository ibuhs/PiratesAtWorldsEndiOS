// Pirates of the Caribbean: At World's End: game-specific host code.
//
// Every address belongs to the default.xex pinned in disc-manifest.json.

#include "potc3_pch.h"

#include <sched.h>
#include <time.h>

#include <chrono>

// The XDK Direct3D library waits for the GPU (ring buffer space, fences) in loops that call
// sub_822AF608 with a wait record (+0 device, +8 last fence seen, +12 tick count at that time). It
// pauses with 32 db16cyc instructions, checks for a GPU hang, and returns 1 to keep waiting. The pause
// translates to nothing, so a waiting thread would spin a whole core. A check that says "keep waiting"
// yields during the first millisecond of a wait, so short waits end as soon as the GPU catches up, and
// sleeps 0.1 ms at a time after that. Checks of one wait follow each other at once, so a pause of more
// than 2 ms since the last one starts a new wait.
REX_EXTERN(__imp__sub_822AF608);
REX_HOOK_RAW(sub_822AF608) {
  using Clock = std::chrono::steady_clock;
  thread_local u32 wait_record = 0;
  thread_local Clock::time_point wait_started, last_check;
  const u32 record = ctx.r3.u32;
  __imp__sub_822AF608(ctx, base);
  if (ctx.r3.u32 == 0) {
    return;
  }
  const auto now = Clock::now();
  if (record != wait_record || now - last_check > std::chrono::milliseconds(2)) {
    wait_record = record;
    wait_started = now;
  }
  if (now - wait_started < std::chrono::milliseconds(1)) {
    sched_yield();
  } else {
    const timespec pause = {0, 100000};
    nanosleep(&pause, nullptr);
  }
  last_check = Clock::now();
}

namespace potc3 {
void ResetGameFixes();
}

// State of the hooks begins again when the game is started a second time in one process (Xenith).
void potc3::ResetGameFixes() {}

// The game's options are profile settings, three of them blobs of its own (63E83FFD to 63E83FFF). It
// saves 1,024 bytes in each, but such a setting holds at most 1,000, and that is what the size asked
// for here counts with. The runtime stores and returns all 1,024, so reading them back on the next
// launch wrote 88 bytes past the buffer, over the header of the heap's one large free block: soon
// after, small allocations failed with 28 MB free and the game wrote to address 0. The game copies
// 1,024 bytes out of each blob, so ask for a buffer that holds them.
REX_EXTERN(__imp__sub_82510E38);  // XUserReadProfileSettings(title, user, count, IDs, &bytes, buffer, overlapped)
REX_HOOK_RAW(sub_82510E38) {
  const uint32_t bytes = ctx.r7.u32;
  __imp__sub_82510E38(ctx, base);
  constexpr uint32_t kInsufficientBuffer = 122;
  if (ctx.r3.u32 == kInsufficientBuffer && bytes) REX_STORE_U32(bytes, REX_LOAD_U32(bytes) + 256);
}

// Puts a texture on a sampler (texture record, sampler, mode). The call that returns to 8244C0F4 is the
// one for film frames, whose three planes are drawn with coordinates that start exactly on the edge and
// with wrapping on, so the first row and column were half the opposite edge of the planes: a green line
// along the top and left of every film and of the menus. A television of the time hid it. Films stop at
// the edge instead (mode 2 in bits 10-12 and 13-15 of the sampler's first word).
REX_EXTERN(__imp__sub_8244D200);
REX_HOOK_RAW(sub_8244D200) {
  const bool film = static_cast<uint32_t>(ctx.lr) == 0x8244C0F4;
  const uint32_t sampler = ctx.r4.u32;
  __imp__sub_8244D200(ctx, base);
  if (!film || sampler > 15) return;
  const uint32_t device = REX_LOAD_U32(REX_LOAD_U32(0x825BDC60 + 1672) + 116);
  const uint32_t word = device + 1024 + 24 * sampler;
  REX_STORE_U32(word, (REX_LOAD_U32(word) & ~0xFC00u) | (2u << 10) | (2u << 13));
}
