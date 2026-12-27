#pragma once
// The network a radio board joins. It is no build setting: its name and passphrase are in two sectors of the board's
// flash and are read at every boot, so no build file, compile line or image holds them.
//
// The cell is kvasir_devices' (Cyw43StoredNetworks.hpp: its layout and its sectors), the same for every firmware that
// uses it. What is written once stays through a flash of the next example, and through one of another firmware that
// keeps its networks there. It is written through the board's probe, from a file only you can read:
//
//   cmake --build <tree> --target flash_wifi_settings          (just board=pico2w wifi-settings)
//
// scripts/flash_wifi_settings.py; README.md "The radio's network". A chip erase and 72_ram_only_nuke take it with the
// rest of the flash.
#include <kvasir/Net/drivers/Cyw43/Cyw43StoredNetworks.hpp>
#include <uc_log/uc_log.hpp>

namespace HW {
/// The radio joins the station network the store `Networks` holds (Net.hpp's WifiNetworks). Without one the example
/// goes on without a link, and the log says how to store it: the flash that does so resets the board, and the boot
/// behind it joins. No line names a value.
template<typename Networks,
         typename EthT>
[[gnu::noinline,
  gnu::cold]] void
joinStoredNetwork(EthT& eth) {
    Kvasir::CYW43::StoredNetworks stored{};
    if(!Networks::load(stored) || !stored.station.present()) {
        UC_LOG_W(
          "wifi: no network stored on this board, it joins none - `cmake --build <tree> --target "
          "flash_wifi_settings` stores yours");
        return;
    }
    if(auto const r = eth.connect(stored.station.ssidView(), stored.station.passphraseView()); !r) {
        UC_LOG_C("wifi: the stored network was refused: {}", EthT::describe(r.error()));
        return;
    }
    UC_LOG_I("wifi: joining the stored network");
}
}   // namespace HW
