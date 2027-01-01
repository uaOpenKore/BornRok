#pragma once
#include <map>
#include <vector>

#include "core/Types.hpp"

namespace uaro::net {

// bProxy: what a bot must know when it attaches in the middle of the game. The server sends the inventory, the
// skills, the stats and the units in view once, on map entry, and never again, so the client keeps the packets that
// make up the CURRENT state: the last one per stat / skill / unit, and the inventory, cart and storage as the list
// plus the changes since. replay() is that state as a plain packet stream, for the bot to read like a map entry.
// Chat, damage, effects and dialogs are events, not state: they are never kept, so a bot does not answer old chat.
class BProxyMirror {
public:
    void reset();
    void setSelf(u32 accountId) { self_ = accountId; }
    // Every packet from the map-server, one at a time (whole, already framed).
    void onPacket(const u8* p, usize n);
    std::vector<u8> replay(bool marks = true) const;  // marks: with the element marks (0x7b03)
    bool storageOpen() const { return storageOpen_; }

private:
    void put(u8 group, u64 sub, const u8* p, usize n);
    void drop(u8 group, u64 from, u64 to);
    void dropGroup(u8 group) { drop(group, 0, 0x00ffffffffffffffull); }

    std::map<u64, std::vector<u8>> last_;  // group << 56 | sub -> the newest packet; walked in this order
    std::vector<u8> inventory_, cart_, storage_;
    usize lastInv_ = 0;  // offset of the newest inventory_ packet: a run of the same item is folded into it
    bool storageOpen_ = false;
    u32 self_ = 0;
};

}  // namespace uaro::net
