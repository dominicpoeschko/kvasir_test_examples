// 113_libc_link_check: every C entrypoint the vendored llvm-libc builds, linked into this image, and the
// libc state behind them checked at run time.
//
// What it shows
//   - with CLIB=llvm, a generated table (libc_link_probe.S, from libc.cmake) references all of them: a
//     source switched on in libc.cmake without the object it depends on fails THIS link, in every
//     flavour (debug, release, release_log, sanitize), not the first firmware that calls it
//   - errno is a real variable: strtoimax / strtoumax set ERANGE on overflow and EINVAL for base 1,
//     and leave it alone on success; the errno macro reads what the libc wrote
//   - nan() with a run-time tag returns a NaN without touching errno
//   - strdup(), aligned_alloc() and free() through the heap (HEAP_SIZE 2k) - the allocator's own list
//
// Judged by the device itself: `LIBC|DONE|entrypoints=N|ok=N|fail=0` (entrypoints=0 on a newlib tree,
// where only the run-time checks apply).
#include "Board.hpp"
#include "Periodic.hpp"

#include <cerrno>
#include <chrono>
#include <cinttypes>
#include <cmath>
#include <cstdint>
#include <cstdlib>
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

#ifdef KVASIR_LIBC_LINK_PROBE
extern "C" {
extern std::uint32_t const kvasir_libc_link_probe[];   // libc_link_probe.S: one word per entrypoint
extern char const kvasir_libc_link_probe_count[];   // an absolute symbol: its address is the count
}
#endif

namespace {
std::uint32_t ok{};
std::uint32_t failed{};

void count(bool             pass,
           std::string_view what) {
    if(pass) {
        ++ok;
        return;
    }
    ++failed;
    UC_LOG_E("LIBC|FAIL|{}|errno={}", what, errno);
}

// read through a volatile pointer: the compiler must not fold the calls below at compile time
char const* volatile overflowPositive = "99999999999999999999";
char const* volatile overflowNegative = "-99999999999999999999";
char const* volatile overflowUnsigned = "18446744073709551616";
char const* volatile plain            = "  42xyz";
char const* volatile nanTag           = "123";
#ifdef LIBC_NAMESPACE
char const* volatile text = "kvasir";   // strdup only: see checkHeap()
#endif

void checkStrtoimax() {
    char* end{};
    errno = 0;
    count(strtoimax(overflowPositive, &end, 10) == INTMAX_MAX && errno == ERANGE && *end == '\0',
          "strtoimax +ERANGE");
    errno = 0;
    count(strtoimax(overflowNegative, &end, 10) == INTMAX_MIN && errno == ERANGE,
          "strtoimax -ERANGE");
    errno = 0;
    count(strtoumax(overflowUnsigned, &end, 10) == UINTMAX_MAX && errno == ERANGE,
          "strtoumax ERANGE");
    errno = 0;
    count(strtoimax(plain, &end, 1) == 0 && errno == EINVAL, "strtoimax base 1 EINVAL");
    errno = 0;
    count(strtoimax(plain, &end, 10) == 42 && errno == 0 && std::string_view{end} == "xyz",
          "strtoimax ok");
}

void checkNan() {
    errno = 0;
    count(std::isnan(std::nan(nanTag)) && errno == 0, "nan");
}

// NOLINTBEGIN(cppcoreguidelines-no-malloc,cppcoreguidelines-owning-memory) // the C allocator is what this checks
void checkHeap() {
#ifdef LIBC_NAMESPACE
    // strdup is POSIX: newlib hides it under -std=c++26 (__STRICT_ANSI__), llvm-libc declares it
    char* const copy = strdup(text);
    count(copy != nullptr && std::string_view{copy} == "kvasir", "strdup");
    std::free(copy);
#endif
    // the global one: libstdc++ for arm-none-eabi has no std::aligned_alloc (no _GLIBCXX_HAVE_ALIGNED_ALLOC),
    // newlib's <stdlib.h> declares ::aligned_alloc
    void* const block = ::aligned_alloc(8, 64);
    count(block != nullptr && reinterpret_cast<std::uintptr_t>(block) % 8 == 0, "aligned_alloc");
    std::free(block);
}

// NOLINTEND(cppcoreguidelines-no-malloc,cppcoreguidelines-owning-memory)
}   // namespace

int main() {
    HW::logBoardBanner();
#ifdef KVASIR_LIBC_LINK_PROBE
    // the table must survive --gc-sections; reading one word keeps the whole section
    auto const entrypoints = reinterpret_cast<std::uintptr_t>(kvasir_libc_link_probe_count);
    count(kvasir_libc_link_probe[0] != 0, "probe table");
#else
    std::uintptr_t const entrypoints = 0;
#endif
    UC_LOG_I("113_libc_link_check: {} libc entrypoints linked", entrypoints);

    checkStrtoimax();
    checkNan();
    checkHeap();

    UC_LOG_I("LIBC|DONE|entrypoints={}|ok={}|fail={}", entrypoints, ok, failed);

    HW::Every<Clock> blink{500ms};
    while(true) {
        if(blink.due()) { apply(toggle(HW::Pin::led{})); }
        StackProtector::turn();
        Startup::runChipEntries<Kvasir::Hook::MainLoop>();   // RP: the degraded boot's switch-up
    }
}

template struct Kvasir::Startup::Start<Startup>;
