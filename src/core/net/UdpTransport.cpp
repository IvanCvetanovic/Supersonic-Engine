#include "core/net/UdpTransport.hpp"

#include <cerrno>
#include <cstring>
#include <utility>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace Supersonic::Net {

namespace {

#if defined(_WIN32)
using Handle = SOCKET;
using Length = int;   // what sendto and recvfrom take as a buffer's length: Winsock's is an int, POSIX's a size_t
constexpr Handle kInvalid = INVALID_SOCKET;
int SocketErrno() { return WSAGetLastError(); }
bool IsWouldBlock(int e) { return e == WSAEWOULDBLOCK; }
// An ICMP "port unreachable" arriving for an earlier send, which Windows reports on an unconnected UDP socket as a failed receive unless SIO_UDP_CONNRESET is switched off (it is, below; this
// is the belt to that braces), and a datagram larger than the buffer, which Windows reports as an error and not as a short read.
bool IsReset(int e) { return e == WSAECONNRESET || e == WSAECONNREFUSED || e == WSAENETRESET || e == WSAENETUNREACH || e == WSAEHOSTUNREACH; }
bool IsTooBig(int e) { return e == WSAEMSGSIZE; }
void CloseHandle(Handle h) { ::closesocket(h); }
std::string Describe(int e) { return "winsock error " + std::to_string(e); }
#else
using Handle = int;
using Length = size_t;
constexpr Handle kInvalid = -1;
int SocketErrno() { return errno; }
bool IsWouldBlock(int e) { return e == EWOULDBLOCK || e == EAGAIN || e == EINTR; }
bool IsReset(int e) { return e == ECONNREFUSED || e == ECONNRESET || e == ENETUNREACH || e == EHOSTUNREACH; }
bool IsTooBig(int) { return false; }   // POSIX truncates silently: the buffer is one byte over the limit, so an oversize datagram reads as one that is
void CloseHandle(Handle h) { ::close(h); }
std::string Describe(int e) { return std::string(std::strerror(e)) + " (errno " + std::to_string(e) + ")"; }
#endif

Handle AsHandle(int64_t value) { return static_cast<Handle>(value); }

// Reading a socket's own address back: the port the system chose for port 0.
bool LocalOf(Handle h, Address& out) {
    sockaddr_in addr{};
#if defined(_WIN32)
    int length = sizeof(addr);
#else
    socklen_t length = sizeof(addr);
#endif
    if (::getsockname(h, reinterpret_cast<sockaddr*>(&addr), &length) != 0 || addr.sin_family != AF_INET) return false;
    out.host = ntohl(addr.sin_addr.s_addr);
    out.port = ntohs(addr.sin_port);
    return true;
}

bool SetNonBlocking(Handle h) {
#if defined(_WIN32)
    u_long on = 1;
    return ::ioctlsocket(h, FIONBIO, &on) == 0;
#else
    const int flags = ::fcntl(h, F_GETFL, 0);
    return flags >= 0 && ::fcntl(h, F_SETFL, flags | O_NONBLOCK) == 0;
#endif
}

} // namespace

SocketRuntime::SocketRuntime() {
#if defined(_WIN32)
    WSADATA data{};
    const int result = ::WSAStartup(MAKEWORD(2, 2), &data);
    if (result != 0) {
        m_error = "WSAStartup failed: " + Describe(result);
        return;
    }
    if (LOBYTE(data.wVersion) != 2 || HIBYTE(data.wVersion) != 2) {
        ::WSACleanup();
        m_error = "Winsock 2.2 is not available";
        return;
    }
#endif
    m_ok = true;
}

SocketRuntime::~SocketRuntime() {
#if defined(_WIN32)
    if (m_ok) ::WSACleanup();
#endif
}

std::unique_ptr<UdpTransport> UdpTransport::Open(uint32_t bindHost, uint16_t port, std::string* error) {
    auto fail = [&](const std::string& what) {
        if (error != nullptr) *error = what;
        return std::unique_ptr<UdpTransport>();
    };
    std::unique_ptr<UdpTransport> transport(new UdpTransport());
    if (!transport->m_runtime.Ok()) return fail(transport->m_runtime.Error());

    const Handle h = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (h == kInvalid) return fail("no UDP socket: " + Describe(SocketErrno()));
    // From here the handle is owned by the transport, so every failure below closes it by the destructor.
    transport->m_socket = static_cast<int64_t>(h);

    if (!SetNonBlocking(h)) return fail("the socket could not be made non-blocking: " + Describe(SocketErrno()));
#if defined(_WIN32)
    // Without this a send to a port nobody holds makes the NEXT receive fail with WSAECONNRESET (the ICMP answer), which is a datagram that never was.
    {
        BOOL off = FALSE;
        DWORD returned = 0;
        constexpr DWORD kSioUdpConnReset = IOC_IN | IOC_VENDOR | 12;
        ::WSAIoctl(h, kSioUdpConnReset, &off, sizeof(off), nullptr, 0, &returned, nullptr, nullptr);
    }
#endif
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(bindHost);
    addr.sin_port = htons(port);
    if (::bind(h, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0) return fail("could not bind " + FormatAddress(Address{bindHost, port}) + ": " + Describe(SocketErrno()));
    if (!LocalOf(h, transport->m_local)) return fail("could not read the socket's own address: " + Describe(SocketErrno()));
    return transport;
}

UdpTransport::~UdpTransport() {
    if (m_socket >= 0) CloseHandle(AsHandle(m_socket));
}

bool UdpTransport::Send(const Address& to, const uint8_t* data, size_t size) {
    if (data == nullptr || size == 0 || size > kMaxDatagramBytes) {
        ++m_counters.refused;
        return false;
    }
    if (m_socket < 0) {
        ++m_counters.errors;
        return true;   // a closed transport loses the datagram as a path does
    }
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(to.host);
    addr.sin_port = htons(to.port);
    const auto sent = ::sendto(AsHandle(m_socket), reinterpret_cast<const char*>(data), static_cast<Length>(size), 0, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr));
    if (sent < 0) {
        // A full send buffer, a refused destination or a network that is down: the datagram is lost, which UDP allows, and the owner can see how many.
        ++m_counters.errors;
        m_lastError = "send: " + Describe(SocketErrno());
        return true;
    }
    ++m_counters.sent;
    m_counters.bytesSent += size;
    return true;
}

bool UdpTransport::Receive(Datagram& out) {
    out = Datagram{};
    if (m_socket < 0) return false;
    uint8_t buffer[kMaxDatagramBytes + 1];
    // A run of datagrams this transport drops (empty, oversize, an ICMP echo of an earlier send) must not end the call at the first, so it reads on; bounded, so a flood of them cannot hold the frame.
    for (int attempt = 0; attempt < 64; ++attempt) {
        sockaddr_in from{};
#if defined(_WIN32)
        int fromLength = sizeof(from);
#else
        socklen_t fromLength = sizeof(from);
#endif
        const auto got = ::recvfrom(AsHandle(m_socket), reinterpret_cast<char*>(buffer), static_cast<Length>(sizeof(buffer)), 0, reinterpret_cast<sockaddr*>(&from), &fromLength);
        if (got < 0) {
            const int e = SocketErrno();
            if (IsWouldBlock(e)) return false;
            if (IsReset(e)) continue;
            if (IsTooBig(e)) {
                ++m_counters.droppedInvalid;
                continue;
            }
            ++m_counters.errors;
            m_lastError = "receive: " + Describe(e);
            return false;
        }
        const size_t size = static_cast<size_t>(got);
        if (size == 0 || size > kMaxDatagramBytes) {
            ++m_counters.droppedInvalid;
            continue;
        }
        out.from = Address{ntohl(from.sin_addr.s_addr), ntohs(from.sin_port)};
        out.bytes.assign(buffer, buffer + size);
        ++m_counters.received;
        m_counters.bytesReceived += size;
        return true;
    }
    return false;
}

} // namespace Supersonic::Net
