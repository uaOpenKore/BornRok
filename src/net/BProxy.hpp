#pragma once
#include <array>
#include <string>
#include <vector>

#include "core/Types.hpp"
#include "net/BProxyMirror.hpp"
#include "net/Socket.hpp"

namespace uaro::net {

// bProxy (S. 23.12): the client keeps the server connection and lets a bot (uOK210, Network/BProxy.pm) attach to the
// character that is already in the game. The bot reads what the server sends and its commands go out over our
// connection. docs/bproxy.md has the protocol; both sides must change together.
//
// A frame is u8 type, u32le length, payload.
//   to the bot:   'H' u8 version, 16 random bytes      'A' u8 accepted
//                 'S' "key=value\n" text: who and where we are; then 'R' the state (BProxyMirror), then 'E'
//                 'R' server packets                   'P' u8 Hold        'X' the character left the game
//                 'C' a command line typed in the bot window (UTF-8; only our own bot takes it)
//   from the bot: 'F' u8 what it knows, before 'L': bit 0 = 0x7b03, the element mark (S. 02.01)
//                 'L' 16 bytes md5(random + login + "\n" + password)      'R' one client packet
class BProxy {
public:
    static constexpr u8 kVersion = 1;
    // Why the bot may not act now. The client enforces it (hold() != Free drops the bot's commands); the bot is told
    // so it does not believe that a dropped command was carried out.
    enum class Hold : u8 { Free = 0, Player = 1, Paused = 2, Loading = 3 };

    bool start(const std::string& ip, u16 port, const std::string& login, const std::string& password);
    void stop();
    bool active() const { return listener_.valid(); }
    bool attached() const { return attached_; }
    const std::string& peer() const { return peer_; }
    u16 port() const { return listener_.port(); }
    int lastError() const { return listener_.lastError(); }

    // Once per frame: a new bot, its login, its commands, our queued bytes.
    void update(double now);
    void flush();  // send now: before something that blocks the frame (a map load)

    // The map-server stream, packet by packet: always recorded, passed on while a bot is attached.
    void onServerPacket(const u8* p, usize n);
    // A character entered the game / left it (back to the character select, connection lost).
    void enterGame(u32 accountId);
    void leaveGame();
    // A bot is attached and does not know the character yet: answer with sendSnapshot().
    bool wantsSnapshot() const { return attached_ && inGame_ && !snapshotSent_; }
    void sendSnapshot(const std::string& who);

    void setHold(Hold h);
    bool sendLine(const std::string& line);  // 'C'; false = no bot is attached
    Hold hold() const { return hold_; }
    // The bot's packets for the server, only those that may go out now.
    std::vector<std::vector<u8>> takeCommands();
    // Packets a bot must never send for us: login, map-loaded, keep-alive, quit, character select, client info.
    static bool allowed(const std::vector<u8>& packet);

private:
    void send(char type, const u8* p, usize n);
    void dropBot(const char* why);
    void onFrame(char type, const u8* p, usize n);

    Listener listener_;
    Socket bot_;
    BProxyMirror mirror_;
    std::string login_, password_, peer_;
    std::array<u8, 16> nonce_{};
    std::vector<u8> rx_, tx_;
    std::vector<std::vector<u8>> commands_;
    double now_ = 0.0, botSince_ = 0.0, refuseUntil_ = 0.0;
    bool attached_ = false, inGame_ = false, snapshotSent_ = false, marks_ = false;
    Hold hold_ = Hold::Free;
};

}  // namespace uaro::net
