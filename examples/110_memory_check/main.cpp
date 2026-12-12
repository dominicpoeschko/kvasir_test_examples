// 110_memory_check: memcpy, memmove and memset and their AEABI entry points, checked against plain
// byte loops for every length, alignment and overlap that their word and block paths branch on.
//
// What it shows
//   - which functions a copy ends in: std::memcpy / memmove / memset, and the entry points the
//     compiler calls by itself for a copy it knows the alignment of (__aeabi_memcpy4,
//     __aeabi_memclr8 ...). On the RP2040 they are Kvasir's Thumb-1 assembly (Kvasir_SDK
//     lib/libc/kvasir/arm/memory_v6m.S), on the RP2350 llvm-libc's C++ behind compiler-rt's
//     entry points
//   - the cases such a routine can get wrong: every length from 0 to 80 and around 128, 256 and
//     1024 (the short loop, the word loop, the 16- and 32-byte blocks and their tails), every
//     pair of alignments of the two pointers, and for memmove every small distance in both
//     directions, where a copy in the wrong direction destroys its own source
//   - the reference is a byte loop the compiler cannot turn back into the function under test
//     (an empty asm in each turn); the bytes in front of and behind the destination must not
//     change, and the returned pointer is the destination
//
// Judged by the device itself: `MEM|DONE|ok=N|fail=0`.
#include "Board.hpp"
#include "Periodic.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <kvasir/StartUp/StartUp.hpp>
#include <string_view>

using namespace std::chrono_literals;

using Clock = HW::SystickClock;

using Startup = Kvasir::Startup::Startup<HW::ClockSettings,
                                         Clock,
                                         HW::ComBackend,
                                         Kvasir::Boot::Report<>,
                                         FaultHandler,
                                         StackProtector,
                                         HW::LedPinConfig>;

extern "C" {
void __aeabi_memcpy(void*       to,
                    void const* from,
                    std::size_t n);
void __aeabi_memcpy4(void*       to,
                     void const* from,
                     std::size_t n);
void __aeabi_memcpy8(void*       to,
                     void const* from,
                     std::size_t n);
void __aeabi_memmove(void*       to,
                     void const* from,
                     std::size_t n);
void __aeabi_memmove4(void*       to,
                      void const* from,
                      std::size_t n);
void __aeabi_memmove8(void*       to,
                      void const* from,
                      std::size_t n);
void __aeabi_memset(void*       to,
                    std::size_t n,
                    int         value);
void __aeabi_memset4(void*       to,
                     std::size_t n,
                     int         value);
void __aeabi_memset8(void*       to,
                     std::size_t n,
                     int         value);
void __aeabi_memclr(void*       to,
                    std::size_t n);
void __aeabi_memclr4(void*       to,
                     std::size_t n);
void __aeabi_memclr8(void*       to,
                     std::size_t n);
}

namespace {
constexpr std::size_t longest = 1024;
constexpr std::size_t guard   = 40;   // bytes in front of and behind every destination
constexpr std::size_t room    = guard + longest + guard + 8;

alignas(8) std::array<std::uint8_t,
                      room> source{};
alignas(8) std::array<std::uint8_t,
                      room> destination{};
alignas(8) std::array<std::uint8_t,
                      room> model{};

// 0..80, and one below, at and above each block size
constexpr auto lengths = [] {
    std::array<std::size_t, 81 + 9> l{};
    for(std::size_t i = 0; i <= 80; ++i) { l[i] = i; }
    std::size_t at = 81;
    for(std::size_t const n : {127U, 128U, 129U, 255U, 256U, 257U, 1022U, 1023U, 1024U}) {
        l[at++] = n;
    }
    return l;
}();

// Read through this, a length is a run-time value: the call is the library's, whatever the
// compiler could have done with a constant.
std::size_t volatile length{};

std::uint32_t ok{};
std::uint32_t failed{};
std::uint32_t logged{};

constexpr std::uint32_t maxLogged = 12;

void count(bool             pass,
           std::string_view what,
           std::size_t      n,
           std::size_t      toOffset,
           std::size_t      fromOffset) {
    if(pass) {
        ++ok;
        return;
    }
    ++failed;
    if(logged++ < maxLogged) {
        UC_LOG_E("MEM|FAIL|{}|n={}|to +{}|from +{}", what, n, toOffset, fromOffset);
    }
}

// Byte loops with an empty asm in each turn: not memcpy, memset or memcmp to any compiler.
void fill(std::uint8_t* p,
          std::size_t   n,
          std::uint32_t seed) {
    for(std::size_t i = 0; i != n; ++i) {
        seed = seed * 1'664'525U + 1'013'904'223U;
        p[i] = static_cast<std::uint8_t>(seed >> 24U);
        asm volatile("");
    }
}

void copy(std::uint8_t*       to,
          std::uint8_t const* from,
          std::size_t         n) {
    for(std::size_t i = 0; i != n; ++i) {
        to[i] = from[i];
        asm volatile("");
    }
}

bool same(std::uint8_t const* a,
          std::uint8_t const* b,
          std::size_t         n) {
    bool equal = true;
    for(std::size_t i = 0; i != n; ++i) {
        if(a[i] != b[i]) { equal = false; }
        asm volatile("");
    }
    return equal;
}

enum class Entry : std::uint8_t { std, aeabi, aeabi4, aeabi8 };

constexpr std::array<std::string_view, 4> copyNames{"memcpy",
                                                    "__aeabi_memcpy",
                                                    "__aeabi_memcpy4",
                                                    "__aeabi_memcpy8"};
constexpr std::array<std::string_view, 4> moveNames{"memmove",
                                                    "__aeabi_memmove",
                                                    "__aeabi_memmove4",
                                                    "__aeabi_memmove8"};
constexpr std::array<std::string_view, 4> setNames{"memset",
                                                   "__aeabi_memset",
                                                   "__aeabi_memset4",
                                                   "__aeabi_memset8"};
constexpr std::array<std::string_view, 3> clearNames{"__aeabi_memclr",
                                                     "__aeabi_memclr4",
                                                     "__aeabi_memclr8"};

// the 4 and 8 entries promise aligned pointers
bool applies(Entry       entry,
             std::size_t toOffset,
             std::size_t fromOffset) {
    return entry == Entry::std || entry == Entry::aeabi || (toOffset == 0 && fromOffset == 0);
}

void checkCopy(Entry entry) {
    for(std::size_t const n : lengths) {
        for(std::size_t toOffset = 0; toOffset != 4; ++toOffset) {
            for(std::size_t fromOffset = 0; fromOffset != 4; ++fromOffset) {
                if(!applies(entry, toOffset, fromOffset)) { continue; }
                fill(source.data(),
                     room,
                     static_cast<std::uint32_t>(n * 16 + toOffset * 4 + fromOffset));
                fill(destination.data(), room, 0xC0FFEEU);
                copy(model.data(), destination.data(), room);
                std::uint8_t* const       to   = &destination[guard + toOffset];
                std::uint8_t const* const from = &source[guard + fromOffset];
                copy(&model[guard + toOffset], from, n);
                length               = n;
                void const* returned = to;
                switch(entry) {
                case Entry::std:    returned = std::memcpy(to, from, length); break;
                case Entry::aeabi:  __aeabi_memcpy(to, from, length); break;
                case Entry::aeabi4: __aeabi_memcpy4(to, from, length); break;
                case Entry::aeabi8: __aeabi_memcpy8(to, from, length); break;
                }
                count(returned == to && same(destination.data(), model.data(), room),
                      copyNames[static_cast<std::size_t>(entry)],
                      n,
                      toOffset,
                      fromOffset);
            }
        }
    }
}

// The destination `distance` bytes above (positive) or below the source, inside one buffer.
constexpr std::array<int, 19>
  distances{-33, -17, -16, -8, -5, -4, -3, -2, -1, 0, 1, 2, 3, 4, 5, 8, 16, 17, 33};

void checkMove(Entry entry) {
    for(std::size_t const n : lengths) {
        for(int const distance : distances) {
            for(std::size_t fromOffset = 0; fromOffset != 4; ++fromOffset) {
                std::size_t const toOffset
                  = static_cast<std::size_t>(static_cast<int>(guard + fromOffset) + distance);
                if(!applies(entry, toOffset % 4, fromOffset)) { continue; }
                fill(destination.data(), room, static_cast<std::uint32_t>(n * 64 + fromOffset));
                // what it has to look like afterwards: through a copy that does not overlap
                copy(model.data(), destination.data(), room);
                copy(source.data(), &destination[guard + fromOffset], n);
                copy(&model[toOffset], source.data(), n);
                std::uint8_t* const       to   = &destination[toOffset];
                std::uint8_t const* const from = &destination[guard + fromOffset];
                length                         = n;
                void const* returned           = to;
                switch(entry) {
                case Entry::std:    returned = std::memmove(to, from, length); break;
                case Entry::aeabi:  __aeabi_memmove(to, from, length); break;
                case Entry::aeabi4: __aeabi_memmove4(to, from, length); break;
                case Entry::aeabi8: __aeabi_memmove8(to, from, length); break;
                }
                count(returned == to && same(destination.data(), model.data(), room),
                      moveNames[static_cast<std::size_t>(entry)],
                      n,
                      toOffset,
                      guard + fromOffset);
            }
        }
    }
}

void checkSet(Entry entry) {
    for(std::size_t const n : lengths) {
        for(std::size_t toOffset = 0; toOffset != 4; ++toOffset) {
            if(!applies(entry, toOffset, 0)) { continue; }
            // 0x1234: only the low byte counts
            for(int const value : {0, 0x5A, 0xFF, 0x1234}) {
                fill(destination.data(), room, static_cast<std::uint32_t>(n * 4 + toOffset));
                copy(model.data(), destination.data(), room);
                for(std::size_t i = 0; i != n; ++i) {
                    model[guard + toOffset + i] = static_cast<std::uint8_t>(value);
                    asm volatile("");
                }
                std::uint8_t* const to = &destination[guard + toOffset];
                length                 = n;
                void const* returned   = to;
                switch(entry) {
                case Entry::std:    returned = std::memset(to, value, length); break;
                case Entry::aeabi:  __aeabi_memset(to, length, value); break;
                case Entry::aeabi4: __aeabi_memset4(to, length, value); break;
                case Entry::aeabi8: __aeabi_memset8(to, length, value); break;
                }
                count(returned == to && same(destination.data(), model.data(), room),
                      setNames[static_cast<std::size_t>(entry)],
                      n,
                      toOffset,
                      static_cast<std::size_t>(value));
            }
        }
    }
}

void checkClear(std::size_t which) {
    for(std::size_t const n : lengths) {
        for(std::size_t toOffset = 0; toOffset != 4; ++toOffset) {
            if(which != 0 && toOffset != 0) { continue; }
            fill(destination.data(), room, static_cast<std::uint32_t>(n * 4 + toOffset + 7));
            copy(model.data(), destination.data(), room);
            for(std::size_t i = 0; i != n; ++i) {
                model[guard + toOffset + i] = 0;
                asm volatile("");
            }
            std::uint8_t* const to = &destination[guard + toOffset];
            length                 = n;
            switch(which) {
            case 0:  __aeabi_memclr(to, length); break;
            case 1:  __aeabi_memclr4(to, length); break;
            default: __aeabi_memclr8(to, length); break;
            }
            count(same(destination.data(), model.data(), room), clearNames[which], n, toOffset, 0);
        }
    }
}
}   // namespace

int main() {
    HW::logBoardBanner();
    UC_LOG_I(
      "110_memory_check: {} lengths up to {}, every pair of alignments, {} overlap distances",
      lengths.size(),
      longest,
      distances.size());

    for(Entry const entry : {Entry::std, Entry::aeabi, Entry::aeabi4, Entry::aeabi8}) {
        checkCopy(entry);
        checkMove(entry);
        checkSet(entry);
    }
    for(std::size_t which = 0; which != clearNames.size(); ++which) { checkClear(which); }

    UC_LOG_I("MEM|DONE|ok={}|fail={}", ok, failed);

    HW::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
