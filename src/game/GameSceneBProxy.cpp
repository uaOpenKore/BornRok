// bProxy (S. 23.12): a bot (uOK210) attached to the character this client plays. net/BProxy talks to the bot, this file
// is the game's side: whose turn it is, the bot's commands on their way out, the window and the Play / Pause button.
#include <algorithm>
#include <string>

#include "app/Application.hpp"
#include "core/Lang.hpp"
#include "core/Log.hpp"
#include "game/GameScene.hpp"
#include "ui/Widgets.hpp"

namespace uaro {

namespace {
constexpr float kRow = 22.0f;
bool localOnly(const std::string& ip) { return ip.rfind("127.", 0) == 0; }
}  // namespace

void GameScene::updateBProxy(Application& app) {
    net::BProxy& bp = app.bproxy();
    if (phase_ == Phase::Failed) bp.leaveGame();
    updateBot(app);
    if (!bp.active()) {
        bproxyPaused_ = false;
        return;
    }
    if (bp.wantsSnapshot() && phase_ == Phase::InGame) bp.sendSnapshot(bproxyWho(app));

    // The bot's commands first, under the hold it was told last: a click made in this frame comes after them.
    for (const std::vector<u8>& c : bp.takeCommands()) {
        bproxyPrio_.onBotPacket(c.data(), c.size());
        bproxySyncUi(c);
        conn_.sendForBot(c);
    }

    using Hold = net::BProxy::Hold;
    if (phase_ != Phase::InGame) {
        bp.setHold(Hold::Loading);
        return;
    }
    net::BProxyPriority::State s;
    s.moving = playerMove_.active;
    s.target = attackTarget_;
    s.pickup = pendingPickup_;
    s.sitting = sitting_;
    s.window = dialogOpen_ || shopMode_ != ShopMode::None || storageOpen_ || tradeOpen_ || vendingOpen_ ||
               vendSetupOpen_ || myVendOpen_ || buyStoreOpen_;
    s.lastHit = bproxyLastHit_;
    if (const auto it = castBars_.find(app.session().accountId); it != castBars_.end()) s.skillUntil = it->second.end;
    for (const auto& [id, until] : skillCooldownUntil_)  // the delay after the cast; a long one does not stop the bot
        if (until > time_ && until < time_ + 3.0) s.skillUntil = std::max(s.skillUntil, until);
    const bool busy = bproxyPrio_.busy(s, time_);
    if (bproxyPrio_.stuck()) {  // out of reach: the click is given up, or it would hold the bot again and again
        attackTarget_ = 0;
        pendingPickup_ = 0;
    }
    bp.setHold(bproxyPaused_ ? Hold::Paused : busy ? Hold::Player : Hold::Free);
}

// The server does not repeat an answer to a dialog or a shop, so what the bot answered is closed here too.
void GameScene::bproxySyncUi(const std::vector<u8>& c) {
    auto page = [this] {  // answered: the next page comes from the server
        dialogText_.clear();
        dialogMenu_.clear();
        dialogMode_ = DialogMode::None;
    };
    auto closeDialog = [&] {
        page();
        dialogOpen_ = false;
        cutinImage_.clear();
        cutinType_ = 255;
    };
    switch (c[0] | c[1] << 8) {
        case 0xb8:
            if (c.size() >= 7 && c[6] == 0xff) closeDialog();
            else page();
            break;
        case 0xb9: case 0x143: case 0x1d5: page(); break;
        case 0x146: closeDialog(); break;
        case 0xc5: case 0xc8: case 0xc9: shopMode_ = ShopMode::None; break;  // a new list opens it again
        default: break;
    }
}

// Who and where the character is: what the server sent before the map (login, character select) or never repeats.
std::string GameScene::bproxyWho(Application& app) const {
    const net::Session& s = app.session();
    u16 x = auth_.x, y = auth_.y;
    if (u16 cx = 0, cy = 0; worldToCell(playerPos_, cx, cy)) x = cx, y = cy;
    std::string out;
    auto add = [&out](const char* key, const std::string& v) { out += std::string(key) + "=" + v + "\n"; };
    auto num = [&add](const char* key, long long v) { add(key, std::to_string(v)); };
    num("account", s.accountId);
    num("char", s.charId);
    num("sex", s.sex);
    add("name", s.charName);
    num("job", s.charClass);
    num("hair", s.charHair);
    num("haircolor", s.charHairColor);
    num("clothescolor", s.charClothColor);
    num("lv", baseLevel_);
    num("joblv", jobLevel_);
    num("exp", baseExp_);
    num("jobexp", jobExp_);
    num("nextexp", nextBaseExp_);
    num("nextjobexp", nextJobExp_);
    num("zeny", zeny_);
    num("hp", playerHp_);
    num("maxhp", playerMaxHp_);
    num("sp", playerSp_);
    num("maxsp", playerMaxSp_);
    num("weight", weight_);
    num("maxweight", maxWeight_);
    num("speed", playerSpeed_);
    num("sitting", sitting_ ? 1 : 0);
    num("dead", dead_ ? 1 : 0);
    add("map", s.mapName);
    num("x", x);
    num("y", y);
    num("dir", (8 - auth_.dir) & 7);  // ours is mirrored
    return out;
}

void GameScene::toggleBProxyWindow(Application& app) {
    bproxyOpen_ = !bproxyOpen_;
    bproxyFocus_ = -1;
    if (!bproxyOpen_) return;
    const auto& cfg = app.bproxySettings();
    auto set = [](ui::TextField& f, const std::string& v, usize max) {
        f.value = v;
        f.caret = v.size();
        f.maxLen = max;
        f.asciiOnly = true;
        f.fontScale = 1.25f;
    };
    set(bproxyPort_, std::to_string(cfg.port), 5);
    set(bproxyLogin_, cfg.login, 23);
    set(bproxyPass_, cfg.password, 23);
    bproxyAddrs_ = net::localAddresses();
    if (bproxyAddrs_.size() > 1) bproxyAddrs_.push_back({"0.0.0.0", tr("bproxy.all")});
    if (std::none_of(bproxyAddrs_.begin(), bproxyAddrs_.end(), [&](const auto& a) { return a.ip == cfg.ip; })) {
        auto back = cfg;  // the network this address belonged to is gone
        back.ip = "127.0.0.1";
        app.setBProxySettings(back);
    }
    bproxyError_.clear();
}

float GameScene::bproxyWindowH() const { return 17.0f + 176.0f + kRow * static_cast<float>(bproxyAddrs_.size()); }

void GameScene::drawBProxyWindow(Application& app, InputState& uin, float bx, float by, float w, float cy) {
    SpriteBatch& sb = app.sprites();
    Font& font = app.font();
    net::BProxy& bp = app.bproxy();
    const bool on = bp.active();
    const float lx = bx + 12.0f, fx = bx + 110.0f, fw = w - 122.0f;
    auto cfg = app.bproxySettings();
    auto fit = [&](const std::string& t, float scale, float room) {
        return std::min(scale, scale * room / std::max(1.0f, font.width(t, scale)));
    };
    auto label = [&](float x, float y, const std::string& t, float room, u32 col) {
        font.draw(sb, x, y, fit(t, 0.95f, room), col, t);
    };

    float y = cy + 8.0f;
    label(lx, y + 4.0f, tr("bproxy.interface"), fx - lx - 6.0f, ui::color::kWinText);
    for (const net::LocalAddress& a : bproxyAddrs_) {
        const bool sel = a.ip == cfg.ip;
        if (sel) sb.draw(fx, y, fw, kRow - 2.0f, ui::color::kWinSelect);
        label(fx + 6.0f, y + 4.0f, a.ip + "   " + a.name, fw - 12.0f, ui::color::kWinText);
        if (!on && uin.mousePressed && uin.hit(fx, y, fw, kRow - 2.0f)) {
            cfg.ip = a.ip;
            app.setBProxySettings(cfg);
            bproxyError_.clear();
        }
        y += kRow;
    }
    y += 4.0f;
    if (uin.mousePressed) bproxyFocus_ = -1;
    auto field = [&](ui::TextField& f, int slot, const std::string& name, float width) {
        label(lx, y + 3.0f, name, fx - lx - 6.0f, ui::color::kWinText);
        if (!on && uin.mousePressed && uin.hit(fx, y, width, 18.0f)) bproxyFocus_ = slot;
        const bool foc = !on && bproxyFocus_ == slot;
        f.draw(sb, font, fx, y, width, 18.0f, foc, time_);
        f.update(uin, foc);
        // one word each: game.cfg keeps them by whitespace, and the bot's config.txt does too
        std::erase_if(f.value, [slot](char c) { return slot == 0 ? c < '0' || c > '9' : c <= ' ' || c > '~'; });
        f.caret = std::min(f.caret, f.value.size());
        y += 24.0f;
    };
    if (!on && uin.keyTab && bproxyFocus_ >= 0) bproxyFocus_ = (bproxyFocus_ + 1) % 3;
    field(bproxyPort_, 0, tr("bproxy.port"), 70.0f);
    field(bproxyLogin_, 1, tr("bproxy.login"), fw);
    field(bproxyPass_, 2, tr("bproxy.password"), fw);

    std::string state;
    u32 col = ui::color::kWinTextDim;
    if (!bproxyError_.empty()) state = bproxyError_, col = ui::rgba(200, 40, 40, 255);
    else if (bp.attached()) state = trf("bproxy.attached", {bp.peer()}), col = ui::rgba(30, 130, 50, 255);
    else state = tr(on ? "bproxy.waiting" : "bproxy.inactive");
    label(lx, y + 4.0f, state, w - 24.0f, col);
    y += 24.0f;

    const std::string act = tr(on ? "bproxy.off" : "bproxy.on");
    if (ui::button(sb, font, uin, bx + (w - 180.0f) * 0.5f, y, 180.0f, 24.0f, act, fit(act, 1.1f, 168.0f))) {
        bproxyError_.clear();
        if (on) {
            bp.stop();
            bproxyPaused_ = false;
        } else {
            int port = 0;
            for (char c : bproxyPort_.value) port = port * 10 + (c - '0');
            cfg.port = port;
            cfg.login = bproxyLogin_.value;
            cfg.password = bproxyPass_.value;
            if (port < 1 || port > 65535) {
                bproxyError_ = tr("bproxy.bad_port");
            } else if (cfg.login.empty() || cfg.password.empty()) {
                bproxyError_ = tr("bproxy.empty");
            } else if (!localOnly(cfg.ip) && cfg.password == "bPassword") {
                bproxyError_ = tr("bproxy.need_password");  // anyone in the network knows the default one
            } else {
                app.setBProxySettings(cfg);
                bproxyFocus_ = -1;
                bproxyPaused_ = false;
                bp.setHold(net::BProxy::Hold::Free);
                if (!bp.start(cfg.ip, static_cast<u16>(port), cfg.login, cfg.password))
                    bproxyError_ = trf("bproxy.port_busy", {std::to_string(port)});
            }
        }
    }
    (void)by;
}

void GameScene::drawBProxyPlayPause(Application& app, float x, float y) {
    net::BProxy& bp = app.bproxy();
    if (!bp.active()) return;
    SpriteBatch& sb = app.sprites();
    Font& font = app.font();
    const std::string b = tr(bproxyPaused_ ? "bproxy.play" : "bproxy.pause");
    const std::string s = !bp.attached()                                 ? tr("bproxy.waiting")
                          : bproxyPaused_                                ? tr("bproxy.paused")
                          : bp.hold() == net::BProxy::Hold::Player       ? tr("bproxy.you")
                                                                         : tr("bproxy.works");
    const float bw = std::max(90.0f, font.width(b, 0.9f) + 16.0f), h = 22.0f;
    const float tw = font.width(s, 0.9f) + 12.0f;
    if (ui::button(sb, font, app.input(), x, y, bw, h, b, 0.9f)) bproxyPaused_ = !bproxyPaused_;
    ui::panel(sb, x + bw + 3.0f, y, tw, h, ui::rgba(0, 0, 0, 150));
    font.draw(sb, x + bw + 9.0f, y + 7.0f, 0.9f, ui::color::kText, s);
    uiBlockRects_.push_back({x, y, bw + 3.0f + tw, h});
}

}  // namespace uaro
