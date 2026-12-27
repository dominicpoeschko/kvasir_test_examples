// A host test of common/WifiNetwork.hpp: a radio example joins the network stored on the board and nothing else, says
// so when there is none, and no line of its log holds a value. The store is the SDK's CellStore with kvasir_devices'
// cell over a NOR flash in RAM; the radio takes what the driver's own check takes and remembers it. The networks are
// made up.
#include "WifiNetwork.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <expected>
#include <initializer_list>
#include <kvasir/Net/drivers/Cyw43/Cyw43Credentials.hpp>
#include <kvasir/Net/drivers/Cyw43/Cyw43StoredNetworks.hpp>
#include <kvasir/Runtime/CellStore.hpp>
#include <string>
#include <string_view>
#include <support/FakeNorFlash.hpp>
#include <uc_log/uc_log.hpp>

namespace {

using Kvasir::CYW43::StoredNetworks;

int failures = 0;

void check(bool             ok,
           std::string_view what) {
    if(!ok) {
        ++failures;
        std::printf("FAIL %.*s\n", static_cast<int>(what.size()), what.data());
    }
}

struct Board;
using Flash    = Kvasir::Test::FakeNorFlash<Board, 4096, 256, StoredNetworks::flashSectors>;
using Networks = Kvasir::Flash::CellStore<Flash, StoredNetworks>;

// The driver's part the examples use: connect() refuses what Cyw43Raw refuses.
struct Radio {
    std::string ssid{};
    std::string passphrase{};
    int         joins{0};

    std::expected<void,
                  Kvasir::CYW43::ConfigError>
    connect(std::string_view newSsid,
            std::string_view newPassphrase) {
        if(auto const bad = Kvasir::CYW43::checkCredentials(newSsid, newPassphrase, false)) {
            return std::unexpected{*bad};
        }
        ssid       = newSsid;
        passphrase = newPassphrase;
        ++joins;
        return {};
    }

    static std::string_view describe(Kvasir::CYW43::ConfigError e) {
        return Kvasir::CYW43::describe(e);
    }
};

// A radio whose driver refuses every network (a chip without the station role).
struct RefusingRadio : Radio {
    static std::expected<void,
                         Kvasir::CYW43::ConfigError>
    connect(std::string_view,
            std::string_view) {
        return std::unexpected{Kvasir::CYW43::ConfigError::roleDisabled};
    }
};

constexpr std::string_view ssid       = "example net";
constexpr std::string_view passphrase = "example-passphrase";

void store(std::string_view newSsid,
           std::string_view newPassphrase) {
    StoredNetworks n{};
    n.station.set(newSsid, newPassphrase);
    n.accessPoint.set("example ap", "example-ap-passphrase");
    check(Networks::store(n).has_value(), "the cell is written");
}

// One boot of an example: the flash is read again, the log starts empty.
template<typename R = Radio>
R boot() {
    Networks::forget();
    UcLogShim::lines.clear();
    R radio{};
    HW::joinStoredNetwork<Networks>(radio);
    for(auto const& line : UcLogShim::lines) {
        for(auto const value : {ssid, passphrase, std::string_view{"example"}}) {
            check(!line.contains(value), "no line holds a value");
        }
    }
    check(UcLogShim::lines.size() == 1, "one line says what happened");
    return radio;
}

bool said(std::string_view text) {
    return std::ranges::any_of(UcLogShim::lines,
                               [&](std::string const& line) { return line.contains(text); });
}

void test() {
    Flash::blank();
    check(boot().joins == 0, "an empty flash: nothing is joined");
    check(said("W wifi: no network stored") && said("--target flash_wifi_settings"),
          "and the log says so, with the command that stores one");

    // the same image, the network written meanwhile: the next boot joins
    store(ssid, passphrase);
    auto const joined = boot();
    check(joined.joins == 1 && joined.ssid == ssid && joined.passphrase == passphrase,
          "a stored network is joined, as it was stored");
    check(said("I wifi: joining the stored network"), "and the log says so");

    store(ssid, {});
    auto const open = boot();
    check(open.joins == 1 && open.ssid == ssid && open.passphrase.empty(), "an open network too");

    store(ssid, passphrase);
    check(boot<RefusingRadio>().joins == 0
            && said("C wifi: the stored network was refused: that radio role is not compiled in"),
          "a driver that refuses it: the reason is said");

    // the file held only an access point's network
    store({}, {});
    check(boot().joins == 0 && said("W wifi: no network stored"),
          "a cell without a station network is none");

    store(ssid, passphrase);
    for(auto& b : Flash::mem) { b &= std::byte{0x7F}; }
    check(boot().joins == 0 && said("W wifi: no network stored"), "a damaged cell is none");
}
}   // namespace

int main() {
    test();
    if(failures != 0) {
        std::printf("%d failure(s)\n", failures);
        return 1;
    }
    std::printf("wifi_network_test: all passed\n");
    return 0;
}
