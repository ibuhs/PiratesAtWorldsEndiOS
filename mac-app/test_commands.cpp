// Engine commands for the macOS build only; the iOS app does not contain them.
//
// "cmd <text>" in the input script (input_script.cpp) queues a command here, which the game's main
// thread runs at the start of its next frame:
//
//   lua <code>             run a chunk in the game's own script state and print what it returns
//   file <path>            the same with the text of a file
//   peek <hex> [words]     print guest memory; each leading * follows a pointer first
//   poke <hex> <hex>       store a word
//   hold <hex> <hex>       store a word every frame ("hold off" ends it)
//   find <hex> <hex>       list the engine objects whose IDs lie in this range, with their classes
//   load <hex> [hex]       open a mission by its game-flow ID, at a restart point
//
// The engine (Eurocom's EngineX) runs its levels, menus and missions from Lua 5.1 scripts, and the
// retail executable still has the compiler. That opens any level, so that more of the game can be
// loaded and its shaders recorded.
//
// Addresses belong to default.xex 0.0.0.1 (title 425607D1, media 66DCBB9F).

#include "potc3_pch.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

REX_EXTERN(sub_82427848);  // luaL_loadbuffer(L, text, size, name)
REX_EXTERN(sub_82415B20);  // lua_pcall(L, arguments, results, error handler)
REX_EXTERN(sub_82091418);  // (out, &game-flow manager): counted reference to the manager
REX_EXTERN(sub_82273480);  // (manager, ID, 0): the object with this ID
REX_EXTERN(sub_8208B6F0);  // GameFlow_LoadWorld(mission, restart point)

namespace {
bool g_textures = false;
constexpr uint32_t kGameFlow = 0x826ABFD0;
constexpr uint32_t kLuaState = 0x826428D0;  // lua_State* (+8 top, +12 base; a value is 16 bytes, +8 its type)

std::mutex g_lock;
std::vector<std::string> g_commands;
std::vector<std::pair<std::string, uint32_t>> g_held;

bool Readable(uint32_t address) {
  return address % 4 == 0 && ((address >= 0x40000000 && address < 0x80000000) ||
                              (address >= 0x82000000 && address < 0x83020000) ||
                              (address >= 0xA0000000 && address < 0xFFFF0000));
}

// "82770000", "*82770000+e0" or "**82770000+18+40": each * follows one pointer, after which the
// next offset is added. Returns 0 when a pointer on the way is not one.
uint32_t Resolve(uint8_t* base, const std::string& text) {
  size_t stars = text.find_first_not_of('*');
  if (stars == std::string::npos) return 0;
  std::istringstream parts(text.substr(stars));
  std::string part;
  uint32_t at = 0;
  for (size_t i = 0; std::getline(parts, part, '+'); ++i) {
    if (i > 0 && i <= stars) {
      if (!Readable(at)) return 0;
      at = REX_LOAD_U32(at);
    }
    at += static_cast<uint32_t>(std::strtoul(part.c_str(), nullptr, 16));
  }
  return Readable(at) ? at : 0;
}

void RunLua(PPCContext& ctx, uint8_t* base, const std::string& code) {
  const uint32_t state = REX_LOAD_U32(kLuaState);
  if (!Readable(state)) {
    std::fprintf(stderr, "lua: no script state yet\n");
    return;
  }
  // Errors come back as text instead of reaching the game's own handler.
  const std::string text = "local f,e=loadstring([=====[" + code +
                           "]=====]) if not f then return 'ERROR '..e end "
                           "local ok,r=pcall(f) return (ok and '' or 'ERROR ')..tostring(r)";
  if (text.size() > 12000) {
    std::fprintf(stderr, "lua: chunk too long (%zu)\n", text.size());
    return;
  }
  const PPCContext saved = ctx;
  const uint32_t buffer = (ctx.r1.u32 - 14000) & ~63u;  // scratch below the caller's frame
  std::memcpy(base + buffer, text.c_str(), text.size() + 1);
  std::memcpy(base + buffer + 13000, "=test", 6);
  ctx.r1.u64 = buffer - 256;
  const uint32_t top = REX_LOAD_U32(state + 8) - REX_LOAD_U32(state + 12);
  ctx.r3.u64 = state;
  ctx.r4.u64 = buffer;
  ctx.r5.u64 = text.size();
  ctx.r6.u64 = buffer + 13000;
  sub_82427848(ctx, base);
  uint32_t failed = ctx.r3.u32;
  if (!failed) {
    ctx.r3.u64 = state;
    ctx.r4.u64 = 0;
    ctx.r5.u64 = 1;
    ctx.r6.u64 = 0;
    sub_82415B20(ctx, base);
    failed = ctx.r3.u32;
  }
  const uint32_t value = REX_LOAD_U32(state + 8) - 16;
  const bool is_string = REX_LOAD_U32(value + 8) == 4;
  std::fprintf(stderr, "lua%s: %s\n", failed ? " failed" : "",
               is_string ? reinterpret_cast<const char*>(base + REX_LOAD_U32(value) + 16) : "(no text)");
  REX_STORE_U32(state + 8, REX_LOAD_U32(state + 12) + top);
  ctx = saved;
}

void Run(PPCContext& ctx, uint8_t* base, const std::string& text) {
  std::istringstream words(text);
  std::string name;
  words >> name;
  if (name == "lua" || name == "file") {
    std::string code;
    std::getline(words >> std::ws, code);
    if (name == "file") {
      std::ifstream in(code);
      std::stringstream all;
      all << in.rdbuf();
      code = all.str();
    }
    RunLua(ctx, base, code);
  } else if (name == "textures") {
    g_textures = true;
  } else if (name == "restarts") {
    // The restart points of the loaded level: a list of 20-byte nodes from 82FC53F8; an object's ID is at +16.
    std::string found;
    for (uint32_t node = REX_LOAD_U32(0x82FC53F8), n = 0; Readable(node) && n < 400; node = REX_LOAD_U32(node), ++n) {
      for (uint32_t i = 1; i < 5; ++i) {
        const uint32_t object = REX_LOAD_U32(node + 4 * i);
        if (!Readable(object) || (REX_LOAD_U32(object + 16) >> 16) != 0xF630) continue;
        char id[12];
        std::snprintf(id, sizeof id, " %08X", static_cast<uint32_t>(REX_LOAD_U32(object + 16)));
        if (found.find(id) == std::string::npos) found += id;
      }
    }
    std::fprintf(stderr, "restarts:%s\n", found.c_str());
  } else if (name == "peek") {
    std::string where;
    uint32_t count = 16;
    words >> where >> count;
    const uint32_t at = Resolve(base, where);
    if (!at) {
      std::fprintf(stderr, "peek %s: not readable\n", where.c_str());
      return;
    }
    for (uint32_t i = 0; i < count; ++i) {
      if (i % 8 == 0) std::fprintf(stderr, "%speek %08X:", i ? "\n" : "", at + 4 * i);
      std::fprintf(stderr, " %08X", static_cast<uint32_t>(REX_LOAD_U32(at + 4 * i)));
    }
    std::fprintf(stderr, "\n");
  } else if (name == "load") {
    uint32_t mission = 0, restart = 0xFFFFFFFF;
    words >> std::hex >> mission >> restart;
    const PPCContext saved = ctx;
    ctx.r1.u64 -= 256;
    ctx.r3.u64 = mission;
    ctx.r4.u64 = restart;
    sub_8208B6F0(ctx, base);
    ctx = saved;
    std::fprintf(stderr, "load: %08X %08X\n", mission, restart);
  } else if (name == "find") {
    uint32_t first = 0, last = 0, count = 0;
    words >> std::hex >> first >> last;
    const PPCContext saved = ctx;
    const uint32_t out = (ctx.r1.u32 - 128) & ~15u;
    ctx.r1.u64 = out - 256;
    ctx.r3.u64 = out;
    ctx.r4.u64 = kGameFlow;
    sub_82091418(ctx, base);
    const uint32_t manager = REX_LOAD_U32(out);
    for (uint32_t id = first; manager && id <= last && id - first < 0x10000; ++id) {
      ctx.r3.u64 = manager;
      ctx.r4.u64 = id;
      ctx.r5.u64 = 0;
      sub_82273480(ctx, base);
      const uint32_t object = ctx.r3.u32;
      if (!Readable(object)) continue;
      // The first virtual function returns the class: parent, name, size.
      ctx.r3.u64 = object;
      const uint32_t get_class = REX_LOAD_U32(REX_LOAD_U32(object));
      if (get_class < 0x82080000 || get_class >= 0x82540800) continue;
      REX_CALL_INDIRECT_FUNC(get_class);
      const uint32_t type = ctx.r3.u32;
      std::fprintf(stderr, "find: %08X at %08X %s\n", id, object,
                   Readable(type) && REX_LOAD_U32(type + 4)
                       ? reinterpret_cast<const char*>(base + REX_LOAD_U32(type + 4)) : "?");
      ++count;
    }
    std::fprintf(stderr, "find: %u of %08X-%08X\n", count, first, last);
    ctx = saved;
  } else if (name == "poke" || name == "hold") {
    std::string where, value;
    words >> where >> value;
    if (where == "off") {
      g_held.clear();
      return;
    }
    const uint32_t word = static_cast<uint32_t>(std::strtoul(value.c_str(), nullptr, 16));
    if (name == "hold") {
      g_held.emplace_back(where, word);
    } else if (const uint32_t at = Resolve(base, where)) {
      REX_STORE_U32(at, word);
    }
  } else {
    std::fprintf(stderr, "test commands: no command '%s'\n", name.c_str());
  }
}
}  // namespace

void RunEngineCommand(const std::string& text) {
  std::lock_guard lock(g_lock);
  g_commands.push_back(text);
}

// The engine's per-frame look at the system's notifications, on the main thread.
REX_EXTERN(__imp__sub_82348948);
REX_HOOK_RAW(sub_82348948) {
  std::vector<std::string> commands;
  {
    std::lock_guard lock(g_lock);
    commands.swap(g_commands);
  }
  for (const std::string& command : commands) Run(ctx, base, command);
  for (const auto& [where, word] : g_held) {
    if (const uint32_t at = Resolve(base, where)) REX_STORE_U32(at, word);
  }
  __imp__sub_82348948(ctx, base);
}

// "cmd textures": names each place in the game that sets a texture from now on, once per place, sampler and
// size, with the edge modes in force (fetch constant bits 10-12 across, 13-15 down; 0 wraps, 2 is the edge).
REX_EXTERN(__imp__sub_822AC668);  // SetTexture(device, sampler, texture, dirty bit)
REX_HOOK_RAW(sub_822AC668) {
  const uint32_t device = ctx.r3.u32, sampler = ctx.r4.u32, texture = ctx.r5.u32, caller = static_cast<uint32_t>(ctx.lr);
  const uint32_t stack = ctx.r1.u32;
  __imp__sub_822AC668(ctx, base);
  if (!g_textures || !texture || sampler > 15) return;
  static std::vector<std::string> seen;
  const uint32_t word0 = REX_LOAD_U32(device + 1024 + 24 * sampler), size = REX_LOAD_U32(texture + 36);
  uint32_t up = REX_LOAD_U32(stack), chain[3] = {};
  for (auto& c : chain) {
    if (!Readable(up)) break;
    c = REX_LOAD_U32(up - 8);
    up = REX_LOAD_U32(up);
  }
  char line[200];
  std::snprintf(line, sizeof line, "texture: from %08X %08X %08X %08X sampler %u %ux%u edges %u %u", caller, chain[0], chain[1],
                chain[2], sampler, (size & 0x1FFF) + 1, ((size >> 13) & 0x1FFF) + 1, (word0 >> 10) & 7, (word0 >> 13) & 7);
  if (std::find(seen.begin(), seen.end(), line) != seen.end() || seen.size() > 400) return;
  seen.push_back(line);
  std::fprintf(stderr, "%s\n", line);
}
