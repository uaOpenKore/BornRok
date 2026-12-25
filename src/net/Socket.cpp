#include "net/Socket.hpp"

#include <cstring>
#include <mutex>
#include <string>
#include <thread>

#include "core/Log.hpp"

#if defined(_WIN32)
#  include <winsock2.h>
#  include <ws2tcpip.h>
#  include <mstcpip.h>  // TCP_MAXRT
#  include <iphlpapi.h>  // GetAdaptersAddresses
#  pragma comment(lib, "ws2_32.lib")
#  pragma comment(lib, "iphlpapi.lib")
#else
#  include <arpa/inet.h>
#  include <fcntl.h>
#  include <ifaddrs.h>
#  include <net/if.h>
#  include <netdb.h>
#  include <netinet/in.h>
#  include <netinet/tcp.h>
#  include <poll.h>
#  include <sys/socket.h>
#  include <sys/types.h>
#  include <unistd.h>
#  include <cerrno>
#endif

namespace uaro::net {

namespace {
#if defined(_WIN32)
int g_wsa_refs = 0;
int os_err() { return WSAGetLastError(); }
bool would_block() {
    int e = WSAGetLastError();
    return e == WSAEWOULDBLOCK || e == WSAEINPROGRESS;
}
// A non-blocking connect() that has not completed yet.
bool connect_in_progress() {
    int e = WSAGetLastError();
    return e == WSAEWOULDBLOCK || e == WSAEINPROGRESS || e == WSAEALREADY;
}
void set_nonblocking(SOCKET fd) {
    u_long mode = 1;
    ioctlsocket(fd, FIONBIO, &mode);
}
void close_fd(SOCKET fd) { closesocket(fd); }
#else
int os_err() { return errno; }
bool would_block() { return errno == EWOULDBLOCK || errno == EAGAIN; }
// A non-blocking connect() reports EINPROGRESS (not EWOULDBLOCK) while pending.
bool connect_in_progress() { return errno == EINPROGRESS || errno == EALREADY; }
void set_nonblocking(int fd) {
    int fl = fcntl(fd, F_GETFL, 0);
    if (fl >= 0) fcntl(fd, F_SETFL, fl | O_NONBLOCK);
}
void close_fd(int fd) { ::close(fd); }
#endif
} // namespace

void Socket::globalInit() {
#if defined(_WIN32)
    if (g_wsa_refs++ == 0) {
        WSADATA d;
        WSAStartup(MAKEWORD(2, 2), &d);
    }
#endif
}

void Socket::globalShutdown() {
#if defined(_WIN32)
    if (g_wsa_refs > 0 && --g_wsa_refs == 0) WSACleanup();
#endif
}

Socket::~Socket() { close(); }

Socket::Socket(Socket&& o) noexcept : fd_(o.fd_), state_(o.state_), resolving_(std::move(o.resolving_)) {
    o.fd_ = kInvalid;
    o.state_ = State::Idle;
}

Socket& Socket::operator=(Socket&& o) noexcept {
    if (this != &o) {
        close();
        fd_ = o.fd_;
        state_ = o.state_;
        resolving_ = std::move(o.resolving_);
        o.fd_ = kInvalid;
        o.state_ = State::Idle;
    }
    return *this;
}

struct Socket::Resolve {
    std::mutex mu;
    bool done = false, ok = false;
    sockaddr_in addr{};
    std::string host;
};

bool Socket::connect(const std::string& host, u16 port) {
    close();
    state_ = State::Idle;
    resolving_.reset();

    sockaddr_in sa{};
    sa.sin_family = AF_INET;  // IPv4 (RO servers are v4)
    sa.sin_port = htons(port);
    if (inet_pton(AF_INET, host.c_str(), &sa.sin_addr) == 1)  // an address: nothing to resolve
        return startConnect(&sa, static_cast<int>(sizeof sa));

    // a name: getaddrinfo can take hundreds of ms (or seconds), never on the caller's thread
    auto r = std::make_shared<Resolve>();
    r->host = host;
    std::thread([r, port] {
        addrinfo hints;
        std::memset(&hints, 0, sizeof(hints));
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        addrinfo* res = nullptr;
        const std::string portStr = std::to_string(port);
        const bool ok = getaddrinfo(r->host.c_str(), portStr.c_str(), &hints, &res) == 0 && res &&
                        res->ai_addrlen >= static_cast<socklen_t>(sizeof(sockaddr_in));
        std::lock_guard lk(r->mu);
        if (ok) std::memcpy(&r->addr, res->ai_addr, sizeof(sockaddr_in));
        if (res) freeaddrinfo(res);
        r->ok = ok;
        r->done = true;
    }).detach();
    resolving_ = std::move(r);
    state_ = State::Connecting;  // the resolve, then the connect: both seen through poll()
    return true;
}

bool Socket::startConnect(const void* addr, int addrLen) {
    fd_t fd = static_cast<fd_t>(socket(AF_INET, SOCK_STREAM, IPPROTO_TCP));
    if (fd == kInvalid) {
        state_ = State::Failed;
        return false;
    }
    set_nonblocking(fd);
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&one), sizeof(one));
#if defined(_WIN32) && defined(TCP_MAXRT)
    // Windows gives up on a silent peer after ~21 s of retransmissions (TcpMaxDataRetransmissions 5): a short Internet
    // drop ended the game. Wait up to 45 s instead (uaRO HD 3.0.27-beta.9: «игра ждёт сервер до 45 секунд»).
    DWORD maxRt = 45;
    setsockopt(fd, IPPROTO_TCP, TCP_MAXRT, reinterpret_cast<const char*>(&maxRt), sizeof(maxRt));
#endif

    int rc = ::connect(fd, static_cast<const sockaddr*>(addr), addrLen);
    if (rc == 0) {
        fd_ = fd;
        state_ = State::Connected;  // immediate (common for loopback)
        return true;
    }
    if (connect_in_progress()) {
        fd_ = fd;
        state_ = State::Connecting;  // completion observed via poll()
        return true;
    }
    lastErr_ = os_err();
    close_fd(fd);
    state_ = State::Failed;
    return false;
}

Socket::State Socket::poll() {
    if (state_ != State::Connecting) return state_;
    if (resolving_) {
        sockaddr_in sa{};
        {
            const auto r = resolving_;  // held past the lock: the reset below freed the mutex while it was locked
            std::lock_guard lk(r->mu);
            if (!r->done) return state_;
            if (!r->ok) {
                log::error("net: cannot resolve host '{}'", r->host);
                resolving_.reset();
                state_ = State::Failed;
                return state_;
            }
            sa = r->addr;
        }
        resolving_.reset();
        startConnect(&sa, static_cast<int>(sizeof sa));
        return state_;
    }

#if !defined(_WIN32)
    // Not select(): with 1024 files open (archives, caches) the descriptor no longer fits its fd_set.
    pollfd pfd{static_cast<int>(fd_), POLLOUT, 0};
    if (::poll(&pfd, 1, 0) <= 0) return state_;  // still pending (or transient error)
    int err = 0;
    socklen_t len = sizeof(err);
    if (getsockopt(static_cast<int>(fd_), SOL_SOCKET, SO_ERROR, &err, &len) != 0) err = errno;
    state_ = (err == 0 && !(pfd.revents & POLLNVAL)) ? State::Connected : State::Failed;
#else
    fd_set wset, eset;
    FD_ZERO(&wset);
    FD_ZERO(&eset);
    FD_SET(static_cast<int>(fd_), &wset);
    FD_SET(static_cast<int>(fd_), &eset);
    timeval tv{0, 0};  // non-blocking probe
    int n = select(static_cast<int>(fd_) + 1, nullptr, &wset, &eset, &tv);
    if (n <= 0) return state_;  // still pending (or transient error)

    if (FD_ISSET(static_cast<int>(fd_), &eset)) {
        state_ = State::Failed;
        return state_;
    }
    if (FD_ISSET(static_cast<int>(fd_), &wset)) {
        int err = 0;
        socklen_t len = sizeof(err);
        getsockopt(static_cast<int>(fd_), SOL_SOCKET, SO_ERROR,
                   reinterpret_cast<char*>(&err), &len);
        state_ = (err == 0) ? State::Connected : State::Failed;
    }
#endif
    return state_;
}

int Socket::send(const u8* data, usize len) {
    if (fd_ == kInvalid || state_ != State::Connected) return -1;
#if defined(_WIN32)
    int n = ::send(fd_, reinterpret_cast<const char*>(data), static_cast<int>(len), 0);
#else
    ssize_t n = ::send(fd_, data, len, MSG_NOSIGNAL);
#endif
    if (n > 0) { g_netBytesSent += static_cast<u64>(n); return static_cast<int>(n); }
    if (n == 0) return 0;
    if (would_block()) return 0;
    lastErr_ = os_err();
    state_ = State::Failed;
    return -1;
}

int Socket::recv(u8* dst, usize cap) {
    if (fd_ == kInvalid || state_ != State::Connected) return -1;
#if defined(_WIN32)
    int n = ::recv(fd_, reinterpret_cast<char*>(dst), static_cast<int>(cap), 0);
#else
    ssize_t n = ::recv(fd_, dst, cap, 0);
#endif
    if (n > 0) { g_netBytesRecv += static_cast<u64>(n); return static_cast<int>(n); }
    if (n == 0) {  // orderly shutdown by peer (server sent FIN)
        lastErr_ = 0;
        state_ = State::Closed;
        return -1;
    }
    if (would_block()) return 0;
    lastErr_ = os_err();
    state_ = State::Failed;
    return -1;
}

void Socket::close() {
    resolving_.reset();  // a resolve still running finishes alone and is dropped
    if (fd_ != kInvalid) {
        close_fd(fd_);
        fd_ = kInvalid;
    }
}

bool Listener::listen(const std::string& ip, u16 port) {
    close();
    sockaddr_in sa{};
    sa.sin_family = AF_INET;
    sa.sin_port = htons(port);
    if (inet_pton(AF_INET, ip.c_str(), &sa.sin_addr) != 1) return false;
    const auto fd = static_cast<Socket::fd_t>(::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP));
    if (fd == Socket::kInvalid) {
        s_.lastErr_ = os_err();
        return false;
    }
    int one = 1;
#if defined(_WIN32)
    // SO_REUSEADDR on Windows would let another program take the same port over
    setsockopt(fd, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&one), sizeof(one));
#else
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));  // restart at once after a close
#endif
    if (::bind(fd, reinterpret_cast<const sockaddr*>(&sa), static_cast<socklen_t>(sizeof sa)) != 0 ||
        ::listen(fd, 2) != 0) {
        s_.lastErr_ = os_err();
        close_fd(fd);
        return false;
    }
    set_nonblocking(fd);
    s_.fd_ = fd;
    s_.lastErr_ = 0;
    return true;
}

bool Listener::accept(Socket& out, std::string& peer) {
    if (!s_.valid()) return false;
    sockaddr_in from{};
    socklen_t len = sizeof from;
    const auto fd = static_cast<Socket::fd_t>(::accept(s_.fd_, reinterpret_cast<sockaddr*>(&from), &len));
    if (fd == Socket::kInvalid) return false;
    set_nonblocking(fd);
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&one), sizeof(one));
    char text[INET_ADDRSTRLEN] = {};
    inet_ntop(AF_INET, &from.sin_addr, text, sizeof text);
    peer = text;
    out.close();
    out.fd_ = fd;
    out.state_ = Socket::State::Connected;
    out.lastErr_ = 0;
    return true;
}

u16 Listener::port() const {
    sockaddr_in sa{};
    socklen_t len = sizeof sa;
    if (!s_.valid() || getsockname(s_.fd_, reinterpret_cast<sockaddr*>(&sa), &len) != 0) return 0;
    return ntohs(sa.sin_port);
}

std::vector<LocalAddress> localAddresses() {
    std::vector<LocalAddress> out{{"127.0.0.1", "localhost"}};
    char text[INET_ADDRSTRLEN] = {};
#if defined(_WIN32)
    ULONG size = 16 * 1024;
    std::vector<u8> buf;
    ULONG rc = ERROR_BUFFER_OVERFLOW;
    for (int i = 0; i < 3 && rc == ERROR_BUFFER_OVERFLOW; ++i) {
        buf.resize(size);
        rc = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                                  nullptr, reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data()), &size);
    }
    if (rc != NO_ERROR) return out;
    for (auto* a = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data()); a; a = a->Next) {
        if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
        char name[256] = {};
        WideCharToMultiByte(CP_UTF8, 0, a->FriendlyName, -1, name, sizeof(name) - 1, nullptr, nullptr);
        for (auto* u = a->FirstUnicastAddress; u; u = u->Next) {
            const auto* sa = reinterpret_cast<const sockaddr_in*>(u->Address.lpSockaddr);
            if (sa->sin_family == AF_INET && inet_ntop(AF_INET, &sa->sin_addr, text, sizeof text))
                out.push_back({text, name});
        }
    }
#else
    ifaddrs* list = nullptr;
    if (getifaddrs(&list) != 0) return out;
    for (const ifaddrs* a = list; a; a = a->ifa_next) {
        if (!a->ifa_addr || a->ifa_addr->sa_family != AF_INET) continue;
        if (!(a->ifa_flags & IFF_UP) || (a->ifa_flags & IFF_LOOPBACK)) continue;
        sockaddr_in sa{};
        std::memcpy(&sa, a->ifa_addr, sizeof sa);
        if (inet_ntop(AF_INET, &sa.sin_addr, text, sizeof text)) out.push_back({text, a->ifa_name});
    }
    freeifaddrs(list);
#endif
    return out;
}

} // namespace uaro::net
