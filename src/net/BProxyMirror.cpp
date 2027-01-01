#include "net/BProxyMirror.hpp"

namespace uaro::net {
namespace {
enum Group : u8 { kStat = 1, kSkill, kParty, kMisc, kStatus, kUnit, kGround, kCell, kRoom, kOwn };
u32 r16(const u8* p) { return static_cast<u32>(p[0] | p[1] << 8); }
u32 r32(const u8* p) { return r16(p) | r16(p + 2) << 16; }
void w16(u8* p, u32 v) {
    p[0] = static_cast<u8>(v);
    p[1] = static_cast<u8>(v >> 8);
}
void append(std::vector<u8>& v, const u8* p, usize n) { v.insert(v.end(), p, p + n); }
}  // namespace

void BProxyMirror::reset() {
    last_.clear();
    inventory_.clear();
    cart_.clear();
    storage_.clear();
    lastInv_ = 0;
    storageOpen_ = false;
}

void BProxyMirror::put(u8 group, u64 sub, const u8* p, usize n) {
    last_[static_cast<u64>(group) << 56 | sub].assign(p, p + n);
}

void BProxyMirror::drop(u8 group, u64 from, u64 to) {
    const u64 g = static_cast<u64>(group) << 56;
    last_.erase(last_.lower_bound(g | from), last_.upper_bound(g | to));
}

void BProxyMirror::onPacket(const u8* p, usize n) {
    if (n < 2) return;
    const u32 op = r16(p);
    const u64 id = n >= 6 ? r32(p + 2) : 0;  // the unit / item id of most packets below
    // a unit's own keys: id << 8 | slot (0 the spawn, 1 the last step, 2 option, 3 name, 4 element mark, 16.. look by type)
    auto unit = [&](u64 slot) { put(kUnit, id << 8 | slot, p, n); };
    switch (op) {
        // --- a new map: units and items on the ground go; the server sends the inventory and the cart again
        case 0x91: case 0x92:
            for (u8 g : {kUnit, kGround, kCell, kRoom}) dropGroup(g);
            inventory_.clear();
            cart_.clear();
            storage_.clear();
            lastInv_ = 0;
            storageOpen_ = false;
            break;
        // --- stats
        case 0xb0: case 0xb1: case 0xbe:
            if (n >= 4) put(kStat, static_cast<u64>(op) << 32 | r16(p + 2), p, n);
            break;
        case 0x141:
            put(kStat, static_cast<u64>(op) << 32 | id, p, n);
            break;
        case 0xbd: case 0x13a: case 0x121:
            put(kStat, op, p, n);  // 0xbd (the whole block) sorts before the single values
            break;
        // --- skills: the list, then the ones changed since
        case 0x10f:
            dropGroup(kSkill);
            put(kSkill, 0, p, n);
            break;
        case 0x10e: case 0x111:
            if (n >= 4) put(kSkill, static_cast<u64>(op == 0x111 ? 1 : 2) << 32 | r16(p + 2), p, n);
            break;
        case 0x2b9:
            put(kSkill, 3ull << 32, p, n);
            break;
        // --- party, guild, friends
        case 0xfb:
            dropGroup(kParty);
            put(kParty, 0, p, n);
            break;
        case 0x101:
            put(kParty, 1, p, n);
            break;
        case 0x104: case 0x106: case 0x107:
            put(kParty, static_cast<u64>(op) << 32 | id, p, n);
            break;
        case 0x105:
            for (u64 o : {0x104ull, 0x106ull, 0x107ull}) drop(kParty, o << 32 | id, o << 32 | id);
            break;
        // --- guild, friends, pet (not in kParty: a party list drops that group)
        case 0x16c: case 0x1b6: case 0x14c: case 0x154: case 0x166: case 0x201: case 0x1a2:
            put(kMisc, static_cast<u64>(op) << 32, p, n);
            break;
        case 0x1a4:
            if (n >= 4) put(kMisc, static_cast<u64>(op) << 32 | p[2] << 8 | p[3], p, n);
            break;
        // --- homunculus and mercenary. After the units in view: the bot takes one of those for its own. The
        //     homunculus is named by 0x230, only then do its stats mean something
        case 0x230:
            if (n >= 4) put(kOwn, static_cast<u64>(p[2]) << 8 | p[3], p, n);
            break;
        case 0x22e: case 0x235:
            put(kOwn, static_cast<u64>(op) << 32, p, n);
            break;
        case 0x239: case 0x2a2:
            if (n >= 4) put(kOwn, static_cast<u64>(op) << 32 | r16(p + 2), p, n);
            break;
        case 0x29b:
            drop(kOwn, 0x2a2ull << 32, 0x2a2ull << 32 | 0xffff);  // it has all the values
            put(kOwn, static_cast<u64>(op) << 32, p, n);
            break;
        case 0x29d:
            put(kOwn, static_cast<u64>(op) << 32, p, n);
            break;
        case 0x291:  // the mercenary's time is over, it died, was dismissed or ran away
            if (n >= 4 && r16(p + 2) >= 1266 && r16(p + 2) <= 1269) drop(kOwn, 0x29bull << 32, 0x2a2ull << 32 | 0xffff);
            break;
        // --- status icons: on until told off
        case 0x196:
            if (n >= 9) {
                const u64 k = static_cast<u64>(r32(p + 4)) << 16 | r16(p + 2);
                if (p[8]) put(kStatus, k, p, n);
                else drop(kStatus, k, k);
            }
            break;
        // --- units in view
        case 0x78: case 0x7b: case 0x7c: case 0x1d8: case 0x1d9: case 0x1da: case 0x22a: case 0x22b: case 0x22c:
            if (op == 0x1d8 || op == 0x22a || op == 0x78) drop(kUnit, id << 8 | 1, id << 8 | 1);  // it stands now
            unit(0);
            if (op == 0x7b || op == 0x1da || op == 0x22c) drop(kUnit, id << 8 | 1, id << 8 | 2);
            break;
        case 0x86: case 0x88:
            if (id != self_) unit(1);
            break;
        case 0x119: case 0x229:
            unit(2);
            break;
        case 0x95: case 0x194: case 0x195:
            unit(3);
            break;
        case 0x7b03:
            if (n >= 7 && p[6]) unit(4);
            else drop(kUnit, id << 8 | 4, id << 8 | 4);
            break;
        case 0x1d7:
            if (n >= 7) unit(16ull + p[6]);
            break;
        case 0x80:
            if (id != self_) {
                drop(kUnit, id << 8, id << 8 | 0xff);
                drop(kStatus, id << 16, id << 16 | 0xffff);
            }
            break;
        // --- items on the ground, skill cells, chat rooms, shop boards
        case 0x9d: case 0x9e:
            put(kGround, id, p, n);
            break;
        case 0xa1:
            drop(kGround, id, id);
            break;
        case 0x11f: case 0x1c9:
            put(kCell, id, p, n);
            break;
        case 0x120:
            drop(kCell, id, id);
            break;
        case 0xd7:
            if (n >= 12) put(kRoom, r32(p + 8), p, n);
            break;
        case 0xd8:
            drop(kRoom, id, id);
            break;
        case 0x131:
            put(kRoom, 1ull << 32 | id, p, n);
            break;
        case 0x132:
            drop(kRoom, 1ull << 32 | id, 1ull << 32 | id);
            break;
        // --- inventory: the lists, then every change
        case 0xaf:  // N gone from a slot; every arrow shot is one, so a run on one slot becomes one packet
            if (n >= 6 && inventory_.size() >= lastInv_ + 6 && r16(&inventory_[lastInv_]) == 0xaf &&
                r16(&inventory_[lastInv_ + 2]) == r16(p + 2)) {
                const u32 sum = r16(&inventory_[lastInv_ + 4]) + r16(p + 4);
                if (sum <= 0x7fff) {
                    w16(&inventory_[lastInv_ + 4], sum);
                    break;
                }
            }
            [[fallthrough]];
        case 0xa3: case 0x1ee: case 0x2e8: case 0xa4: case 0x2d0: case 0xa0: case 0xaa: case 0xac: case 0xa8:
        case 0x1c8: case 0x13c:
            if (op == 0x1c8 && n >= 10 && r32(p + 6) != self_) break;  // somebody else's potion
            lastInv_ = inventory_.size();
            append(inventory_, p, n);
            break;
        // --- cart
        case 0x122: case 0x123: case 0x1ef: case 0x2e9: case 0x2d2: case 0x124: case 0x125:
            append(cart_, p, n);
            break;
        case 0x12b:
            cart_.clear();
            break;
        // --- storage, while it is open
        case 0xa5: case 0xa6: case 0x1f0: case 0x2ea: case 0x2d1: case 0xf2: case 0xf4: case 0xf6:
            storageOpen_ = true;
            append(storage_, p, n);
            break;
        case 0xf8:
            storageOpen_ = false;
            storage_.clear();
            break;
        default:
            break;
    }
}

std::vector<u8> BProxyMirror::replay(bool marks) const {
    std::vector<u8> out;
    bool items = false;
    for (const auto& [key, pkt] : last_) {
        if (!items && (key >> 56) > kSkill) {  // the character first, then what it carries, then the world
            append(out, inventory_.data(), inventory_.size());
            append(out, cart_.data(), cart_.size());
            items = true;
        }
        if (!marks && r16(pkt.data()) == 0x7b03) continue;
        append(out, pkt.data(), pkt.size());
    }
    if (!items) {
        append(out, inventory_.data(), inventory_.size());
        append(out, cart_.data(), cart_.size());
    }
    append(out, storage_.data(), storage_.size());
    return out;
}

}  // namespace uaro::net
