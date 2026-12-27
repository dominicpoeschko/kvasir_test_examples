// 219_aglio_usb, the board's end of a run - without the board: bytes in, bytes out, no USB and no log in here, so the
// host tool can run this very code against itself (`aglio_usb_host --loopback`, a ctest) and main.cpp only adds the
// port.
//
// A run: the host says Hello; the board sends case 0; the host checks it and sends its own encoding of the same value
// back; the board checks that and sends case 1; ... after the last case the board sends its Summary.
#pragma once

#include "Wire.hpp"

#include <aglio/inbox.hpp>
#include <aglio/packager.hpp>
#include <cstddef>
#include <cstdint>
#include <span>
#include <variant>

namespace AglioUsb {

/// C: the container family. CrcCalc: the framing's CRC. Report: what the board says about a run -
/// `started(shape)`, `otherShape(theirs, own)`, `caseDone(number, name, bytesSent, good)`, `done(summary)`,
/// `aborted(atCase)`, `dropped(bytes)`.
template<typename C, typename CrcCalc, typename Report>
struct Device {
    using W        = Wire<C>;
    using Packager = aglio::Packager<Protocol<CrcCalc>>;
    template<std::size_t N>
    using Bytes = typename C::template Vector<std::byte, N>;

    static_assert(
      W::shape == wireShape,
      "Wire.hpp changed (or aglio's encoding): its shape is no longer the pinned wireShape");

    /// The largest frame either way, and what the receive side holds: one frame of the most the framing allows (an
    /// Inbox that searches has to hold one - aglio checks it).
    static constexpr std::size_t frameBytes   = 512;
    static constexpr std::size_t receiveBytes = Packager::maxFrameSize;

    /// A Hello and a Summary are of fixed size: the frame pack() writes for one.
    static constexpr std::size_t helloBytes
      = Packager::packedSize(typename W::Frame{typename W::Hello{}});
    static constexpr std::size_t summaryBytes
      = Packager::packedSize(typename W::Frame{typename W::Summary{}});
    // start marker, length and header CRC (6), variant index, "AGLI", the u64 shape, body CRC (2)
    static_assert(helloBytes == 6 + 1 + 4 + 8 + 2);

    [[nodiscard]] bool active() const { return running_; }

    /// Bytes from the host; `out(bytes)` sends what they call for and says whether it went out.
    template<typename Out>
    void feed(std::span<std::byte const> bytes,
              Out&&                      out) {
        while(!bytes.empty()) {
            // the inbox takes what fits; once the frames in it are served there is room again
            std::size_t const taken = inbox_.append(bytes);
            bytes                   = bytes.subspan(taken);
            bytesReceived_ += static_cast<std::uint32_t>(taken);
            serve(out);
            if(taken == 0) {
                // full without a frame (cannot happen while it holds the longest frame the framing allows - the
                // header refuses a longer one): give up on its front byte and search on behind it
                Report::dropped(1);
                inbox_.abandonFront();
            }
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
    aglio::Inbox<Packager, Bytes<receiveBytes>> inbox_{};
    bool                                        running_{};
    std::uint16_t                               next_{};   // the case whose echo is awaited
    std::uint16_t                               ok_{};
    std::uint16_t                               fail_{};
    std::uint32_t                               bytesReceived_{};
    std::uint32_t                               bytesSent_{};
    std::size_t                                 lastSent_{};

    /// Every whole frame in the inbox; what is no frame aglio drops on its way.
    template<typename Out>
    void serve(Out&& out) {
        while(true) {
            typename W::Frame frame;
            auto const        result = inbox_.unpack(frame);
            if(!result) { return; }

            if(auto const* hello = std::get_if<typename W::Hello>(&frame)) {
                // its magic is checked by reading it: a frame with other bytes there was no Hello
                if(hello->shape == W::shape) {
                    start(inbox_.pending().size() - result->consumed, out);
                } else {
                    Report::otherShape(hello->shape, W::shape);
                }
            } else if(auto const* echo = std::get_if<typename W::Case>(&frame)) {
                if(running_) { judge(*echo, out); }
            }
            // a Summary is the board's to send: one that arrives is not answered
        }
    }

    /// `behind`: the bytes that came after the Hello already.
    template<typename Out>
    void start(std::size_t behind,
               Out&&       out) {
        running_ = true;
        next_    = 0;
        ok_      = 0;
        fail_    = 0;
        // counted from the Hello on: its own bytes and what already came behind it
        bytesReceived_ = static_cast<std::uint32_t>(helloBytes + behind);
        bytesSent_     = 0;
        Report::started(W::shape);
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
