// 219_aglio_usb, the board's end of a run - without the board: bytes in, bytes out, no USB and no log in here, so the
// host tool can run this very code against itself (`aglio_usb_host --loopback`, a ctest) and main.cpp only adds the
// port.
//
// A run: the host says Hello; the board sends case 0; the host checks it and sends its own encoding of the same value
// back; the board checks that and sends case 1; ... after the last case the board sends its Summary.
#pragma once

#include "Wire.hpp"

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <span>
#include <variant>

namespace AglioUsb {

/// C: the container family. CrcCalc: the framing's CRC. Report: what the board says about a run -
/// `started()`, `caseDone(number, name, bytesSent, good)`, `done(summary)`, `aborted(atCase)`, `dropped(bytes)`.
template<typename C, typename CrcCalc, typename Report>
struct Device {
    using W        = Wire<C>;
    using Packager = aglio::Packager<Protocol<CrcCalc>>;
    template<std::size_t N>
    using Bytes = typename C::template Vector<std::byte, N>;

    /// The largest frame either way, and room for one more behind it.
    static constexpr std::size_t frameBytes   = 512;
    static constexpr std::size_t receiveBytes = 2 * frameBytes;

    /// A Hello and a Summary are of fixed size: the frame, the variant's index, the fields.
    static constexpr std::size_t helloBytes
      = Packager::frameOverhead + 1 + aglio::serializedSizeV<typename W::Hello, std::uint16_t>;
    static constexpr std::size_t summaryBytes
      = Packager::frameOverhead + 1 + aglio::serializedSizeV<typename W::Summary, std::uint16_t>;

    [[nodiscard]] bool active() const { return running_; }

    /// Bytes from the host; `out(bytes)` sends what they call for and says whether it went out.
    template<typename Out>
    void feed(std::span<std::byte const> bytes,
              Out&&                      out) {
        if(bytes.size() > receiveBytes - received_.size()) {
            // more than two frames of something that is no frame: start over with what comes now
            Report::dropped(received_.size());
            received_.clear();
        }
        bytesReceived_ += static_cast<std::uint32_t>(bytes.size());
        received_.insert(received_.end(), bytes.begin(), bytes.end());

        while(true) {
            typename W::Frame frame;
            auto const        result = Packager::unpack(received_, frame);
            if(!result) {
                // nothing whole yet: drop what unpack ruled out, keep the rest for the next bytes
                drop(result.error().consumed);
                return;
            }
            drop(result->consumed);

            if(auto const* hello = std::get_if<typename W::Hello>(&frame)) {
                if(hello->magic == helloMagic && hello->cases == caseCount) { start(out); }
            } else if(auto const* echo = std::get_if<typename W::Case>(&frame)) {
                if(running_) { judge(*echo, out); }
            }
            // a Summary is the board's to send: one that arrives is not answered
        }
    }

    /// The host went quiet in the middle of a run.
    void abort() {
        if(running_) {
            running_ = false;
            Report::aborted(next_);
        }
    }

private:
    Bytes<receiveBytes> received_{};
    bool                running_{};
    std::uint16_t       next_{};   // the case whose echo is awaited
    std::uint16_t       ok_{};
    std::uint16_t       fail_{};
    std::uint32_t       bytesReceived_{};
    std::uint32_t       bytesSent_{};
    std::size_t         lastSent_{};

    void drop(std::size_t count) {
        received_.erase(received_.begin(),
                        std::next(received_.begin(), static_cast<std::ptrdiff_t>(count)));
    }

    template<typename Out>
    void start(Out&& out) {
        running_ = true;
        next_    = 0;
        ok_      = 0;
        fail_    = 0;
        // counted from the Hello on: its own bytes and what already came behind it
        bytesReceived_ = static_cast<std::uint32_t>(helloBytes + received_.size());
        bytesSent_     = 0;
        Report::started();
        sendCase(out);
    }

    template<typename Out>
    void sendCase(Out&& out) {
        Bytes<frameBytes>       frame{};
        typename W::Frame const value{
          typename W::Case{next_, W::sample(next_)}
        };
        if(!Packager::pack(frame, value) || !out(std::span<std::byte const>{frame})) {
            abort();
            return;
        }
        lastSent_ = frame.size();
        bytesSent_ += static_cast<std::uint32_t>(frame.size());
    }

    /// The host's encoding of the case just sent: read here, it has to be the value this end built.
    template<typename Out>
    void judge(typename W::Case const& echo,
               Out&&                   out) {
        bool const good = echo.number == next_ && echo.message == W::sample(next_);
        (good ? ok_ : fail_) += 1;
        Report::caseDone(next_, caseNames[next_], lastSent_, good);
        ++next_;
        if(next_ != caseCount) {
            sendCase(out);
            return;
        }

        running_ = false;
        bytesSent_ += static_cast<std::uint32_t>(summaryBytes);
        typename W::Summary const summary{.ok            = ok_,
                                          .fail          = fail_,
                                          .bytesReceived = bytesReceived_,
                                          .bytesSent     = bytesSent_};
        Bytes<frameBytes>         frame{};
        typename W::Frame const   value{summary};
        if(Packager::pack(frame, value) && out(std::span<std::byte const>{frame})) {
            Report::done(summary);
        } else {
            Report::aborted(next_);
        }
    }
};

}   // namespace AglioUsb
