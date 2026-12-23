// The built-in bot's window in the game (S. 23.12): Ctrl+B. bot/BotWindow does the work.
#include "app/Application.hpp"
#include "bot/BotWindow.hpp"
#include "bot/EmbeddedSkills.hpp"
#include "game/GameScene.hpp"
#include "net/SkillNames.hpp"
#include "platform/FileSystem.hpp"
#include "resource/EmbeddedReference.hpp"

#include <algorithm>

namespace uaro {

namespace {
const ref::Item* itemRow(u32 id) {
    std::size_t n = 0;
    const ref::Item* it = ref::items(n);
    for (std::size_t i = 0; i < n; ++i)
        if (it[i].id == id) return &it[i];
    return nullptr;
}
// An item as uOK210 calls it (Misc.pm itemName): "+7 Buckler [Hydra*2:Mummy] [1]".
std::string koreItemName(const net::InvItem& it) {
    const ref::Item* row = itemRow(it.nameid);
    if (!row) return {};
    std::string s = it.refine > 0 ? "+" + std::to_string(it.refine) + " " : "";
    s += row->name;
    std::vector<std::string> cards;
    if (it.cards[0] != 254 && it.cards[0] != 255 && it.cards[0] != 1 && it.cards[0] != 65280)  // made by a player, pet egg
        for (const u16 c : it.cards)
            if (const ref::Item* cr = c != 0 ? itemRow(c) : nullptr) {
                std::string n = cr->name;
                if (n.ends_with(" Card")) n.resize(n.size() - 5);
                cards.push_back(std::move(n));
            }
    std::sort(cards.begin(), cards.end());
    std::string list;
    for (usize i = 0; i < cards.size();) {
        usize same = i;
        while (same < cards.size() && cards[same] == cards[i]) ++same;
        list += (list.empty() ? "" : ":") + cards[i] + (same - i > 1 ? "*" + std::to_string(same - i) : "");
        i = same;
    }
    if (!list.empty()) s += " [" + list + "]";
    if (row->slots > 0) s += " [" + std::to_string(row->slots) + "]";
    return s;
}
}  // namespace

// The bot runs beside the game and plays through bProxy: a port of 127.0.0.1 that the system picks, a password that
// only the two of them know.
void GameScene::startBot(Application& app) {
    net::BProxy& bp = app.bproxy();
    bot::BotCore& core = app.botCore();
    if (core.state() != bot::BotCore::State::Off) return;
    const bool ru = app.language() == "ru" || app.language() == "uk" || app.language() == "be";
    if (bp.active()) {
        core.say('e', ru ? "Включён bProxy: через него играет другой бот. Выключите bProxy и нажмите «Старт» ещё раз."
                         : "bProxy is on for another bot. Switch bProxy off and press Start again.");
        return;
    }
    bot::BotCore::Setup s;
    s.dataDir = fs::data_dir();
    s.charDir = bot_.charDir();
    s.pluginsDir = s.dataDir + "/bot/plugins";
    s.lang = app.language();
    s.charId = app.session().charId;
    s.login = bot::BotCore::secret();
    s.password = bot::BotCore::secret();
    bproxyPaused_ = false;
    bp.setHold(net::BProxy::Hold::Free);
    if (!bp.start("127.0.0.1", 0, s.login, s.password)) {
        core.say('e', ru ? "Не удалось открыть порт для бота." : "Could not open a port for the bot.");
        return;
    }
    s.port = bp.port();
    core.say('i', ru ? "Бот запускается..." : "The bot is starting...");
    core.start(std::move(s));
}

void GameScene::stopBot(Application& app) {
    bot::BotCore& core = app.botCore();
    if (core.state() == bot::BotCore::State::Off || core.stopping()) return;
    if (app.bproxy().sendLine("quit")) core.stopSoon(3.0);
    else core.stop();
}

void GameScene::updateBot(Application& app) {
    using State = bot::BotCore::State;
    bot::BotCore& core = app.botCore();
    const State was = core.state();
    core.poll();
    if (core.state() != State::Off && core.charId() != app.session().charId) core.stop();  // settings are per character
    if (core.state() != State::Off) {
        botRuns_ = true;
    } else if (botRuns_ || was != State::Off) {
        botRuns_ = false;
        app.bproxy().stop();
        bproxyPaused_ = false;
        const bool ru = app.language() == "ru" || app.language() == "uk" || app.language() == "be";
        core.say('i', ru ? "Бот остановлен." : "The bot has stopped.");
    }
}

void GameScene::toggleBotWindow(Application& app) {
    if (bot_.isOpen()) bot_.close();
    else bot_.open(fs::data_dir(), app.session().charName, app.session().charId);
}

void GameScene::drawBotWindow(Application& app, InputState& uin, float x, float y, float w, float h) {
    bot_.open(fs::data_dir(), app.session().charName, app.session().charId);  // the character may have changed
    std::string folder;
    if (fs::take_folder(folder)) bot_.folderPicked(folder);
    if (fs::has_folder_dialog()) bot_.askFolder = [] { fs::ask_folder(); };
    bot_.knownSkills = [this] {
        std::vector<bot::BotWindow::Known> out;
        std::size_t nItem = 0;
        const bot::ItemSkill* give = bot::itemSkills(nItem);
        for (const net::SkillInfo& s : skills_) {
            if (s.level == 0 || s.inf == 0) continue;
            bot::BotWindow::Known k;
            k.id = s.id, k.level = s.level, k.range = s.range;
            const bot::SkillRow* row = bot::skillRow(s.id);
            k.name = net::skillName(!s.name.empty() || !row ? s.name : row->handle);
            // A worn item (or its card) gives it: the server marks such a skill as not raisable.
            if (!s.up)
                for (const auto& [idx, it] : inventory_) {
                    if (it.equipPos == 0 || !k.item.empty()) continue;
                    for (std::size_t i = 0; i < nItem && k.item.empty(); ++i) {
                        if (!give[i].worn || give[i].skill != s.id || give[i].lv != s.level) continue;
                        const bool card = std::find(std::begin(it.cards), std::end(it.cards), give[i].item) != std::end(it.cards);
                        if (give[i].item != it.nameid && !card) continue;
                        if (const ref::Item* r = itemRow(give[i].item)) k.item = r->name;
                    }
                }
            out.push_back(std::move(k));
        }
        for (const auto& [idx, it] : inventory_)  // scrolls: using one casts the skill
            for (std::size_t i = 0; i < nItem; ++i) {
                if (give[i].worn || give[i].item != it.nameid || it.equipPos != 0) continue;
                const bot::SkillRow* row = bot::skillRow(give[i].skill);
                const ref::Item* r = itemRow(it.nameid);
                if (!row || !r) continue;
                bot::BotWindow::Known k;
                k.id = give[i].skill, k.level = give[i].lv, k.range = 9, k.amount = std::max<int>(1, it.amount);
                k.name = net::skillName(row->handle), k.item = r->name, k.itemKore = r->name;
                out.push_back(std::move(k));
            }
        return out;
    };
    bot_.haveItems = [this] {
        std::vector<bot::BotWindow::Have> out;
        const auto add = [&out](const net::InvItem& it, bool cart) {
            const std::string n = koreItemName(it);
            if (n.empty()) return;
            for (auto& o : out)
                if (o.cart == cart && o.name == n) {
                    o.amount += std::max<int>(1, it.amount);
                    return;
                }
            out.push_back({it.nameid, std::max<int>(1, it.amount), it.equipMask, n, cart});
        };
        for (const auto& [idx, it] : inventory_) add(it, false);
        for (const auto& [idx, it] : cart_) add(it, true);
        return out;
    };
    bot_.core = &app.botCore();
    bot_.start = [this, &app] { startBot(app); };
    bot_.stop = [this, &app] { stopBot(app); };
    bot_.send = [&app](const std::string& line) { return app.bproxy().sendLine(line); };
    bot_.draw({app.sprites(), app.font(), uin, time_, app.language()}, x, y, w, h);
}

}  // namespace uaro
