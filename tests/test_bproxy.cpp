// bProxy: the login, the state a bot gets when it attaches mid-game, and what of its commands goes out.
#include <chrono>
#include <string>
#include <thread>
#include <vector>

#include "microtest.hpp"
#include "net/BProxy.hpp"
#include "net/BProxyPriority.hpp"
#include "net/Connection.hpp"
#include "net/Md5.hpp"
#include "net/PacketTable.hpp"

using namespace uaro;
using namespace uaro::net;
using B = std::vector<u8>;

namespace {
constexpr u32 kMe = 2000001;
void w16(B& v, usize o, u32 x) { v[o] = static_cast<u8>(x), v[o + 1] = static_cast<u8>(x >> 8); }
void w32(B& v, usize o, u32 x) { w16(v, o, x), w16(v, o + 2, x >> 16); }
B pkt(u16 op, usize n) {
    B b(n, 0);
    w16(b, 0, op);
    return b;
}
B withId(u16 op, u32 id) {
    const int len = packetDbLength(op);
    B b = pkt(op, len > 0 ? static_cast<usize>(len) : 8);
    w32(b, 2, id);
    return b;
}
B delItem(u16 index, u16 amount) {
    B b = pkt(0xaf, 6);
    w16(b, 2, index), w16(b, 4, amount);
    return b;
}
B stat(u16 type, u32 value) {
    B b = pkt(0xb0, 8);
    w16(b, 2, type), w32(b, 4, value);
    return b;
}
// the opcodes of a replay, framed with the client's own packet table
std::vector<B> split(const B& s) {
    std::vector<B> out;
    for (usize o = 0; o + 2 <= s.size();) {
        const u16 op = static_cast<u16>(s[o] | s[o + 1] << 8);
        int len = packetDbLength(op);
        if (len < 0) len = s[o + 2] | s[o + 3] << 8;
        if (len <= 0 || o + static_cast<usize>(len) > s.size()) return {};
        out.emplace_back(s.begin() + static_cast<long>(o), s.begin() + static_cast<long>(o) + len);
        o += static_cast<usize>(len);
    }
    return out;
}
int count(const std::vector<B>& v, u16 op) {
    int n = 0;
    for (const B& b : v) n += (b[0] | b[1] << 8) == op;
    return n;
}
void feed(BProxyMirror& m, const B& b) { m.onPacket(b.data(), b.size()); }

struct Bot {  // a minimal bot end
    Connection c;
    struct Frame { char type; B data; };
    std::vector<Frame> frames;
    void pump() {
        c.update();
        while (c.rx().size() >= 5) {
            const B& r = c.rx();
            const usize n = r[1] | r[2] << 8 | r[3] << 16 | static_cast<usize>(r[4]) << 24;
            if (r.size() < 5 + n) break;
            frames.push_back({static_cast<char>(r[0]), B(r.begin() + 5, r.begin() + 5 + static_cast<long>(n))});
            c.consume(5 + n);
        }
    }
    void send(char t, const B& d) {
        B f{static_cast<u8>(t), static_cast<u8>(d.size()), static_cast<u8>(d.size() >> 8), 0, 0};
        f.insert(f.end(), d.begin(), d.end());
        c.send(f);
    }
    const Frame* last(char t) const {
        for (usize i = frames.size(); i-- > 0;)
            if (frames[i].type == t) return &frames[i];
        return nullptr;
    }
    void login(const std::string& who, const std::string& pass) {
        const Frame* h = last('H');
        if (!h) return;
        const auto d = md5(std::string(h->data.begin() + 1, h->data.end()) + who + "\n" + pass);
        send('L', B(d.begin(), d.end()));
    }
};
template <class F>
bool until(BProxy& p, Bot& b, double& now, F done) {
    for (int i = 0; i < 1000; ++i) {
        p.update(now);
        b.pump();
        if (done()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
}
}  // namespace

TEST_CASE(md5_rfc_vectors) {
    auto hex = [](const std::string& s) {
        std::string o;
        for (u8 b : md5(s)) o += "0123456789abcdef"[b >> 4], o += "0123456789abcdef"[b & 15];
        return o;
    };
    CHECK(hex("") == "d41d8cd98f00b204e9800998ecf8427e");
    CHECK(hex("abc") == "900150983cd24fb0d6963f7d28e17f72");
    CHECK(hex("12345678901234567890123456789012345678901234567890123456789012345678901234567890") ==
          "57edf4a22be3c955ac49da2e2107b67a");
}

TEST_CASE(bproxy_mirror_keeps_only_the_current_state) {
    BProxyMirror m;
    m.setSelf(kMe);
    feed(m, stat(5, 100));
    feed(m, stat(5, 80));  // HP twice: the last one counts
    feed(m, stat(7, 50));
    feed(m, withId(0x22a, 500));
    feed(m, withId(0x86, 500));
    feed(m, withId(0x22a, 501));
    feed(m, withId(0x95, 501));
    feed(m, withId(0x80, 501));  // left the view
    feed(m, withId(0x9e, 900));
    feed(m, withId(0x9e, 901));
    feed(m, withId(0xa1, 900));
    B chat = pkt(0x8d, 12);
    w16(chat, 2, 12);
    feed(m, chat);  // an event, not a state
    const auto r = split(m.replay());
    CHECK(count(r, 0xb0) == 2);
    CHECK(r.at(0) == stat(5, 80));
    CHECK(count(r, 0x22a) == 1 && count(r, 0x86) == 1 && count(r, 0x95) == 0 && count(r, 0x80) == 0);
    CHECK(count(r, 0x9e) == 1);
    CHECK(count(r, 0x8d) == 0);
}

TEST_CASE(bproxy_mirror_items_and_map_change) {
    BProxyMirror m;
    m.setSelf(kMe);
    B list = pkt(0x1ee, 22);
    w16(list, 2, 22);
    feed(m, list);
    for (int i = 0; i < 1000; ++i) feed(m, delItem(3, 1));  // a thousand arrows
    feed(m, delItem(4, 2));
    auto r = split(m.replay());
    CHECK(count(r, 0x1ee) == 1);
    CHECK(count(r, 0xaf) == 2);
    CHECK(r.at(1) == delItem(3, 1000));
    // storage is part of the state only while it is open
    feed(m, pkt(0xf2, 6));
    CHECK(m.storageOpen() && count(split(m.replay()), 0xf2) == 1);
    feed(m, pkt(0xf8, 2));
    CHECK(!m.storageOpen() && count(split(m.replay()), 0xf2) == 0);
    // our own death does not remove what is known about us; a map change drops the items and the units
    feed(m, stat(5, 80));
    feed(m, withId(0x119, kMe));
    feed(m, withId(0x80, kMe));
    CHECK(count(split(m.replay()), 0x119) == 1);
    feed(m, pkt(0x91, 22));
    r = split(m.replay());
    CHECK(r.size() == 1 && count(r, 0xb0) == 1);
}

TEST_CASE(bproxy_mirror_element_mark) {
    const auto mark = [](u32 id, u8 element) {
        B b = withId(0x7b03, id);
        b[6] = element;
        return b;
    };
    BProxyMirror m;
    m.setSelf(kMe);
    feed(m, withId(0x7c, 110));
    feed(m, mark(110, 4));
    feed(m, mark(110, 3));
    auto r = split(m.replay());
    CHECK(r.size() == 2 && r.at(1) == mark(110, 3));  // after the monster itself, the newest
    CHECK(count(split(m.replay(false)), 0x7b03) == 0 && split(m.replay(false)).size() == 1);
    feed(m, mark(110, 0));
    CHECK(count(split(m.replay()), 0x7b03) == 0);
    feed(m, mark(110, 4));
    feed(m, withId(0x80, 110));
    CHECK(m.replay().empty());
}

TEST_CASE(bproxy_passes_the_element_mark_to_a_bot_that_knows_it) {
    Socket::globalInit();
    for (const bool knows : {false, true}) {
        double now = 100.0;
        BProxy p;
        CHECK(p.start("127.0.0.1", 0, "bLogin", "bPassword"));
        p.enterGame(kMe);
        Bot bot;
        bot.c.connect("127.0.0.1", p.port());
        CHECK(until(p, bot, now, [&] { return bot.last('H') != nullptr; }));
        if (knows) bot.send('F', B{1});
        bot.login("bLogin", "bPassword");
        CHECK(until(p, bot, now, [&] { return p.wantsSnapshot(); }));
        p.sendSnapshot("name=Test\n");
        B mark = withId(0x7b03, 110);
        mark[6] = 4;
        const B after = stat(5, 80);
        p.onServerPacket(mark.data(), mark.size());
        p.onServerPacket(after.data(), after.size());
        CHECK(until(p, bot, now, [&] { return bot.last('R') && bot.last('R')->data == after; }));
        int marks = 0;
        for (const auto& f : bot.frames) marks += f.type == 'R' && f.data == mark;
        CHECK(marks == (knows ? 1 : 0));
        p.stop();
    }
    Socket::globalShutdown();
}

TEST_CASE(bproxy_attach_and_commands) {
    Socket::globalInit();
    double now = 100.0;
    BProxy p;
    CHECK(p.start("127.0.0.1", 0, "bLogin", "bPassword"));
    p.enterGame(kMe);
    const B hp = stat(5, 80), walk = pkt(0xa7, 8);
    p.onServerPacket(hp.data(), hp.size());

    Bot bad;
    bad.c.connect("127.0.0.1", p.port());
    CHECK(until(p, bad, now, [&] { return bad.last('H') != nullptr; }));
    bad.login("bLogin", "nope");
    CHECK(until(p, bad, now, [&] { return bad.c.closed(); }));
    CHECK(bad.last('A') && bad.last('A')->data == B{0});
    CHECK(!p.attached());

    now += 5.0;  // the wait after a wrong password is over
    Bot bot;
    bot.c.connect("127.0.0.1", p.port());
    CHECK(until(p, bot, now, [&] { return bot.last('H') != nullptr; }));
    bot.login("bLogin", "bPassword");
    CHECK(until(p, bot, now, [&] { return p.wantsSnapshot(); }));
    p.sendSnapshot("name=Test\n");
    CHECK(until(p, bot, now, [&] { return bot.last('E') != nullptr; }));
    CHECK(bot.last('S') && std::string(bot.last('S')->data.begin(), bot.last('S')->data.end()) == "name=Test\n");
    CHECK(bot.last('R') && bot.last('R')->data == hp);

    // live packets; another map-server is a plain map change for the bot; our private packets stay here
    B hop = pkt(0x92, 28);
    hop[2] = 'x';
    p.onServerPacket(hop.data(), hop.size());
    CHECK(until(p, bot, now, [&] { return bot.last('R')->data.size() == 22; }));
    CHECK(bot.last('R')->data[0] == 0x91 && bot.last('R')->data[2] == 'x');
    const usize before = bot.frames.size();
    const B own = pkt(0x7b00, 8);
    p.onServerPacket(own.data(), own.size());
    p.update(now);
    bot.pump();
    CHECK(bot.frames.size() == before);

    // commands: out when free, dropped on hold, and the ones that would break our session never
    std::vector<B> got;
    auto take = [&] {
        for (auto& c : p.takeCommands()) got.push_back(c);
        return !got.empty();
    };
    bot.send('R', walk);
    CHECK(until(p, bot, now, take));
    CHECK(got.size() == 1 && got[0] == walk);
    got.clear();
    p.setHold(BProxy::Hold::Player);
    bot.send('R', walk);
    CHECK(until(p, bot, now, [&] { take(); return bot.last('P') && bot.last('P')->data == B{1}; }));
    for (int i = 0; i < 20; ++i) p.update(now), bot.pump(), take(), std::this_thread::sleep_for(std::chrono::milliseconds(1));
    CHECK(got.empty());
    p.setHold(BProxy::Hold::Free);
    for (const B& c : {pkt(0x9b, 26), pkt(0x7d, 2), pkt(0x89, 8), pkt(0x18a, 4), walk}) bot.send('R', c);
    CHECK(until(p, bot, now, take));
    CHECK(got.size() == 1 && got[0] == walk);
    CHECK(!BProxy::allowed({0xb2, 0, 1}) && BProxy::allowed({0xb2, 0, 0}));

    p.leaveGame();
    CHECK(until(p, bot, now, [&] { return bot.last('X') != nullptr; }));
    CHECK(p.attached() && !p.wantsSnapshot());
    p.stop();
    CHECK(!p.active());
    Socket::globalShutdown();
}

namespace {
using P = BProxyPriority;
void did(P& p, u16 op, usize n, double t, u8 act = 0) {
    B b = pkt(op, n);
    if (op == 0x190) b[18] = act;
    p.onPlayerPacket(b.data(), b.size(), t);
}
}  // namespace

TEST_CASE(bproxy_priority_walk_attack_skill) {
    P p;
    P::State s;
    CHECK(!p.busy(s, 10.0));
    s.moving = true;  // the bot walks: not the player's action
    CHECK(!p.busy(s, 11.0));
    did(p, 0xa7, 8, 12.0);
    CHECK(p.busy(s, 12.1));
    CHECK(p.busy(s, 16.0));
    s.moving = false;
    CHECK(p.busy(s, 16.1));   // the pause between two clicks
    CHECK(!p.busy(s, 16.5));  // arrived
    s.target = 500;           // the player hits a monster
    CHECK(p.busy(s, 20.0));
    s.lastHit = 24.0;
    CHECK(p.busy(s, 29.0));
    s.target = 0;  // it died
    CHECK(!p.busy(s, 30.0));
    did(p, 0x72, 25, 40.0);
    CHECK(p.busy(s, 40.1));
    s.skillUntil = 43.0;
    CHECK(p.busy(s, 42.9));
    CHECK(!p.busy(s, 43.5));
}

TEST_CASE(bproxy_priority_unreachable_target_gives_up) {
    P p;
    P::State s;
    s.pickup = 900;
    CHECK(p.busy(s, 10.0));
    CHECK(p.busy(s, 15.0) && !p.stuck());
    CHECK(!p.busy(s, 17.0));
    CHECK(p.stuck());
}

TEST_CASE(bproxy_priority_sit_until_hit) {
    P p;
    P::State s;
    s.sitting = true;  // the bot rests
    CHECK(!p.busy(s, 5.0));
    did(p, 0x190, 19, 10.0, 2);
    CHECK(p.busy(s, 10.1));
    CHECK(p.busy(s, 5000.0));
    s.sitting = false;  // a monster hit us: the server stood the character up
    CHECK(p.busy(s, 5000.1));
    CHECK(!p.busy(s, 5000.4));
}

TEST_CASE(bproxy_priority_whose_window) {
    P p;
    P::State s;
    const B talk = pkt(0x90, 7), sell = pkt(0xc5, 7);
    p.onBotPacket(talk.data(), talk.size());
    s.window = true;
    CHECK(!p.busy(s, 1.0));  // the bot talks to its Kafra
    p.onBotPacket(sell.data(), sell.size());
    CHECK(!p.busy(s, 2.0));
    did(p, 0xf7, 22, 3.0);  // the player takes an item out of the storage the bot opened
    CHECK(p.busy(s, 3.1));
    s.window = false;
    CHECK(!p.busy(s, 4.0));
    did(p, 0x90, 7, 5.0);  // the player opens the storage and leaves it open
    s.window = true;
    CHECK(p.busy(s, 6.0));
    CHECK(p.busy(s, 900.0));
}

// The server's answer comes several frames after the request (@gstorage, a Kafra).
TEST_CASE(bproxy_priority_bots_window_comes_later) {
    P p;
    P::State s;
    const B chat = pkt(0xf3, 27);
    CHECK(!p.busy(s, 1.0));
    p.onBotPacket(chat.data(), chat.size());
    CHECK(!p.busy(s, 1.02));
    CHECK(!p.busy(s, 1.5));
    s.window = true;  // the storage the bot asked for
    CHECK(!p.busy(s, 1.52));
    CHECK(!p.busy(s, 60.0));
    s.window = false;  // the dialog closes, then the storage opens
    CHECK(!p.busy(s, 60.1));
    s.window = true;
    CHECK(!p.busy(s, 60.3));
    s.window = false;
    CHECK(!p.busy(s, 60.5));
    s.window = true;  // long after: not the bot's
    CHECK(!p.busy(s, 60.6));
    s.window = false;
    CHECK(!p.busy(s, 61.0));
    CHECK(!p.busy(s, 70.0));
    s.window = true;
    CHECK(p.busy(s, 70.1));
    s.window = false;
    CHECK(!p.busy(s, 80.0));
    p.onBotPacket(chat.data(), chat.size());
    did(p, 0x90, 7, 80.1);  // the player clicks an NPC right after the bot's request
    s.window = true;
    CHECK(p.busy(s, 80.3));
}
