#include "net/BProxy.hpp"

#include <algorithm>
#include <random>

#include "core/Log.hpp"
#include "net/Md5.hpp"

namespace uaro::net {
namespace {
constexpr usize kMaxFrame = 64 * 1024;          // a bot command is tens of bytes
constexpr usize kMaxQueued = 32 * 1024 * 1024;  // a bot that stopped reading
constexpr double kLoginTime = 10.0;             // seconds to log in
constexpr double kRefuseTime = 2.0;             // after a wrong password: nobody for this long
}  // namespace

bool BProxy::start(const std::string& ip, u16 port, const std::string& login, const std::string& password) {
    stop();
    login_ = login;
    password_ = password;
    if (!listener_.listen(ip, port)) {
        log::warn("bproxy: cannot listen on {}:{} (error {})", ip, port, listener_.lastError());
        return false;
    }
    log::info("bproxy: waiting for a bot on {}:{}", ip, listener_.port());
    return true;
}

void BProxy::stop() {
    if (bot_.valid()) dropBot("turned off");
    if (listener_.valid()) log::info("bproxy: off");
    listener_.close();
}

void BProxy::dropBot(const char* why) {
    log::info("bproxy: bot {} gone: {}", peer_, why);
    if (!tx_.empty()) bot_.send(tx_.data(), tx_.size());  // the last words, as much as fits
    bot_.close();
    rx_.clear();
    tx_.clear();
    commands_.clear();
    peer_.clear();
    attached_ = snapshotSent_ = marks_ = false;
}

void BProxy::send(char type, const u8* p, usize n) {
    if (!bot_.valid()) return;
    tx_.push_back(static_cast<u8>(type));
    for (int i = 0; i < 4; ++i) tx_.push_back(static_cast<u8>((n >> (8 * i)) & 0xff));
    tx_.insert(tx_.end(), p, p + n);
}

void BProxy::update(double now) {
    now_ = now;
    if (!listener_.valid()) return;
    Socket next;
    std::string from;
    if (listener_.accept(next, from)) {
        if (bot_.valid() || now < refuseUntil_) {
            log::info("bproxy: {} refused: {}", from, bot_.valid() ? "a bot is connected already" : "wrong login before");
        } else {
            bot_ = std::move(next);
            peer_ = from;
            botSince_ = now;
            std::random_device rd;
            for (u8& b : nonce_) b = static_cast<u8>(rd());
            std::array<u8, 17> hello{};
            hello[0] = kVersion;
            std::copy(nonce_.begin(), nonce_.end(), hello.begin() + 1);
            send('H', hello.data(), hello.size());
        }
    }
    if (!bot_.valid()) return;

    u8 buf[4096];
    for (int n; (n = bot_.recv(buf, sizeof buf)) > 0;) rx_.insert(rx_.end(), buf, buf + n);
    usize off = 0;
    while (bot_.valid() && rx_.size() - off >= 5) {
        const u8* p = rx_.data() + off;
        const usize len = static_cast<usize>(p[1]) | static_cast<usize>(p[2]) << 8 | static_cast<usize>(p[3]) << 16 |
                          static_cast<usize>(p[4]) << 24;
        if (len > kMaxFrame) return dropBot("a frame too long");
        if (rx_.size() - off < 5 + len) break;
        off += 5 + len;
        onFrame(static_cast<char>(p[0]), p + 5, len);
    }
    if (!bot_.valid()) return;  // dropBot() inside a frame emptied rx_
    rx_.erase(rx_.begin(), rx_.begin() + static_cast<std::ptrdiff_t>(off));

    flush();
    if (bot_.state() != Socket::State::Connected) return dropBot("disconnected");
    if (tx_.size() > kMaxQueued) return dropBot("it stopped reading");
    if (!attached_ && now - botSince_ > kLoginTime) dropBot("no login");
}

void BProxy::flush() {
    usize off = 0;
    while (off < tx_.size()) {
        const int n = bot_.send(tx_.data() + off, tx_.size() - off);
        if (n <= 0) break;
        off += static_cast<usize>(n);
    }
    tx_.erase(tx_.begin(), tx_.begin() + static_cast<std::ptrdiff_t>(off));
}

void BProxy::onFrame(char type, const u8* p, usize n) {
    if (type == 'F' && n >= 1) {
        marks_ = (p[0] & 1) != 0;
    } else if (type == 'L' && !attached_) {
        const std::string salt(nonce_.begin(), nonce_.end());
        const std::array<u8, 16> want = md5(salt + login_ + "\n" + password_);
        const u8 ok = n == want.size() && std::equal(want.begin(), want.end(), p) ? 1 : 0;
        send('A', &ok, 1);
        if (!ok) {
            refuseUntil_ = now_ + kRefuseTime;
            return dropBot("wrong login or password");
        }
        attached_ = true;
        snapshotSent_ = false;
        const u8 h = static_cast<u8>(hold_);
        send('P', &h, 1);
        log::info("bproxy: bot {} attached", peer_);
    } else if (type == 'R' && attached_ && n >= 2) {
        commands_.emplace_back(p, p + n);
    }
}

void BProxy::onServerPacket(const u8* p, usize n) {
    if (n < 2) return;
    mirror_.onPacket(p, n);
    if (!attached_ || !snapshotSent_) return;
    const u16 op = static_cast<u16>(p[0] | p[1] << 8);
    // BornRok's own packets: a bot has no table for them but the element mark's, and that only since 02.01
    if (op >= 0x7b00 && !(op == 0x7b03 && marks_)) return;
    if (op == 0x92 && n >= 22) {
        // Another map-server: we reconnect, the bot does not. For it this is a plain map change (same first fields).
        std::vector<u8> same(p, p + 22);
        same[0] = 0x91;
        send('R', same.data(), same.size());
        return;
    }
    send('R', p, n);
}

void BProxy::enterGame(u32 accountId) {
    if (inGame_) return;  // another map-server of the same game: the state goes on
    mirror_.reset();
    mirror_.setSelf(accountId);
    inGame_ = true;
    snapshotSent_ = false;
}

void BProxy::leaveGame() {
    if (!inGame_) return;
    inGame_ = false;
    mirror_.reset();
    commands_.clear();
    if (attached_ && snapshotSent_) send('X', nullptr, 0);
    snapshotSent_ = false;
}

void BProxy::sendSnapshot(const std::string& who) {
    if (!wantsSnapshot()) return;
    send('S', reinterpret_cast<const u8*>(who.data()), who.size());
    const std::vector<u8> state = mirror_.replay(marks_);
    send('R', state.data(), state.size());
    send('E', nullptr, 0);
    snapshotSent_ = true;
    commands_.clear();
    log::info("bproxy: sent the bot the state, {} bytes", state.size());
}

void BProxy::setHold(Hold h) {
    if (h == hold_) return;
    hold_ = h;
    const u8 b = static_cast<u8>(h);
    if (attached_) send('P', &b, 1);
}

bool BProxy::sendLine(const std::string& line) {
    if (!attached_) return false;
    send('C', reinterpret_cast<const u8*>(line.data()), line.size());
    return true;
}

std::vector<std::vector<u8>> BProxy::takeCommands() {
    std::vector<std::vector<u8>> out;
    out.swap(commands_);
    if (hold_ != Hold::Free || !snapshotSent_) out.clear();
    std::erase_if(out, [](const std::vector<u8>& c) { return !allowed(c); });
    return out;
}

bool BProxy::allowed(const std::vector<u8>& c) {
    if (c.size() < 2) return false;
    switch (c[0] | c[1] << 8) {
        case 0x64: case 0x65: case 0x66: case 0x9b:              // logins (0x72 is a skill on this server)
        case 0x7d:                                               // map loaded: ours to say
        case 0x89:                                               // keep-alive: ours
        case 0x18a:                                              // quit
        case 0x187: case 0x1dd: case 0x2ff:
            return false;
        case 0xb2:
            return c.size() >= 3 && c[2] == 0;  // to the save point when dead; not to the character select
        default:
            return true;
    }
}

}  // namespace uaro::net
