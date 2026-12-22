#pragma once

#include "core/net/Transport.hpp"

#include <cstdint>
#include <memory>
#include <string>

namespace Supersonic::Net {

// THE OWNER OF THE SOCKET LIBRARY (S26, round 3, step 5): `WSAStartup` on Windows and `WSACleanup` on the way out, and nothing elsewhere. ONE object does it so that no other file of the engine
// names Winsock; Windows counts the pairs, so any number of these may be alive at once. On the platforms where sockets need no start (POSIX, Android, Apple) it does nothing and is Ok.
class SocketRuntime {
public:
    SocketRuntime();
    ~SocketRuntime();
    SocketRuntime(const SocketRuntime&) = delete;
    SocketRuntime& operator=(const SocketRuntime&) = delete;

    bool Ok() const { return m_ok; }
    // What went wrong when it is not Ok; empty when it is.
    const std::string& Error() const { return m_error; }

private:
    bool m_ok{false};
    std::string m_error;
};

// A DATAGRAM SOCKET AS A Transport (S26, round 3, step 5): non-blocking IPv4 UDP, drained once per frame from the main thread. THERE IS NO THREAD, so no thread's timing reaches a simulation and
// nothing is added to the tsan list; Receive never waits and Send never blocks (a datagram the system will not take now is counted and lost, as UDP loses it).
//
// WHERE IT BINDS. `Open` takes the address, and the engine's own tests and the two-process run bind 127.0.0.1 only and port 0 (the system's choice). Binding another address is a game's
// decision (the Windows Firewall may ask the player about it: recalled, not checked, and the owner's to look at), and so is the Android INTERNET permission, which the engine does NOT add: a
// game whose manifest lacks it gets a null transport and the system's sentence from Open, never a crash.
//
// WHAT IT DROPS. An empty datagram or one over kMaxDatagramBytes is dropped and counted (droppedInvalid): this engine sends neither. An ICMP "port unreachable" that comes back after a send to a
// port nobody listens on (a reset on Windows, a refusal on others) is not an error of the transport and is skipped; the datagram it names was lost, which is all UDP says. Anything else the
// system fails is counted in `errors` and the last sentence kept (LastError()).
class UdpTransport final : public Transport {
public:
    // A transport bound to `bindHost` (a host-order IPv4 address; 0 is every interface) and `port` (0: the system picks, LocalAddress() says which). Null, and a sentence in `*error`, for
    // what could not be done: the socket library, the socket (no permission, no network), a bind (an address in use, an address that is not this machine's).
    static std::unique_ptr<UdpTransport> Open(uint32_t bindHost, uint16_t port, std::string* error = nullptr);

    ~UdpTransport() override;
    UdpTransport(const UdpTransport&) = delete;
    UdpTransport& operator=(const UdpTransport&) = delete;

    Address LocalAddress() const override { return m_local; }
    bool Send(const Address& to, const uint8_t* data, size_t size) override;
    bool Receive(Datagram& out) override;
    const TransportCounters& Counters() const override { return m_counters; }

    // The sentence of the last send or receive the system failed ("" if none did).
    const std::string& LastError() const { return m_lastError; }

private:
    UdpTransport() = default;

    SocketRuntime m_runtime;   // first, so it is the last to go
    int64_t m_socket{-1};
    Address m_local;
    TransportCounters m_counters;
    std::string m_lastError;
};

} // namespace Supersonic::Net
