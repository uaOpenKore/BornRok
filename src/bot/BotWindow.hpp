#pragma once
// The bot's settings window (S. 23.12, Ctrl+B): the files of uOK210 (control/*.txt) edited by sections, with search,
// every option of config.txt, a text editor for macros and for any other file; Start / Stop, the bot's log and a
// command line. BotCore runs the bot itself.
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "bot/BotCore.hpp"
#include "bot/KoreFiles.hpp"
#include "platform/Input.hpp"
#include "ui/Widgets.hpp"

namespace uaro {
class SpriteBatch;
class Font;
}  // namespace uaro

namespace uaro::bot {

// A text of the window in the client's language; {0} in it is arg.
std::string text(const std::string& en, const std::string& arg = {});

class BotWindow {
public:
    static constexpr float kW = 760.0f, kH = 500.0f;

    // What the window needs from the game.
    struct Host {
        SpriteBatch& sb;
        const Font& font;
        const InputState& in;
        double time = 0.0;
        std::string lang;  // UI language code
    };

    // Every character has settings of its own (S. 23.12): <data>/bot/chars/<name> (<id>)/control. Reads the files the
    // first time and when the character is another one.
    void open(const std::string& dataDir, const std::string& charName, unsigned charId);
    void close();
    bool isOpen() const { return open_; }
    bool typing() const { return open_ && (!focus_.empty() || menu_.find); }
    void draw(const Host& h, float x, float y, float w, float hgt);  // the body under the title bar

    // The files of a bot folder (its control/ or the folder itself). The account lines of config.txt never travel:
    // a loaded file does not replace ours, a saved one keeps those of the bot it goes to.
    bool loadFrom(const std::string& folder);
    bool saveTo(const std::string& folder);

    // Native folder dialog; the answer comes a few frames later through folderPicked(). Empty = no dialog here,
    // the Load / Save buttons are not shown.
    std::function<void()> askFolder;
    void folderPicked(const std::string& folder);

    // What the character can cast now, for the "List" button; asked for when the button is pressed.
    struct Known {
        int id = 0, level = 0, range = 0;
        std::string name;      // as the game shows it
        std::string item;      // given by this item ("" = learned)
        std::string itemKore;  // the item's name in the bot's files
        int amount = 0;        // 0 = the item is worn, else how many are in the bag: using one casts the skill
    };
    std::function<std::vector<Known>()> knownSkills;

    // What lies in the bag and in the cart, for the same button at item fields.
    struct Have {
        int id = 0, amount = 0, wear = 0;  // wear: the EQP_* places it can go to
        std::string name;                  // the full name in the bot's files ("+7 Buckler [Hydra]")
        bool cart = false;
    };
    std::function<std::vector<Have>()> haveItems;

    // The running bot. Without `core` (the picture test, a system without the bot) there is nothing to start.
    BotCore* core = nullptr;
    std::function<void()> start, stop;
    std::function<bool(const std::string&)> send;  // one command line
    std::string charDir() const { return root_ + "/chars/" + who_; }

    void showSection(int s) { goTo(s); }  // for the picture test
    static int sectionCount();

private:
    struct FileText { std::string name, text; bool dirty = false; };
    struct Menu {
        std::string id;
        float x = 0, y = 0, w = 0;
        std::vector<std::string> labels, values;
        int scroll = 0;
        bool fresh = false;
        std::function<void(const std::string&)> pick;
        // a long list: a search line above it; `keys` = what the search looks through ("name\nnote\n#id")
        bool find = false;
        std::vector<std::string> keys{};
        std::string asked{};       // the text `view` was made for
        std::vector<int> view{};   // the lines that fit it
        int sel = -1;             // by the arrow keys
        std::string owner{};       // names offered while this field is typed in: the keyboard stays with the field
    };
    // What a field holds: the "List" button and the names offered while typing follow from it.
    enum class Names { None, Monster, Item, Gear, Skill, Map, Status, Job, Kafra, Shop };
    struct Holds { Names what = Names::None; bool many = false, count = false; int wear = 0; bool use = false; };  // count: "Name > 5"; use: only what can be used

    bool open_ = false, loaded_ = false;
    std::string root_;  // <data>/bot
    std::string who_;   // the character's folder in <data>/bot/chars
    std::string dir_;   // its control/
    int section_ = 0, tab_ = 0, scroll_ = 0;
    KoreConfig config_, sys_;
    KoreTable mons_{KoreTable::Kind::Monsters}, items_{KoreTable::Kind::Items}, pickup_{KoreTable::Kind::Pickup},
        prio_{KoreTable::Kind::Priority};
    std::vector<FileText> files_;  // every file as text; the parsed ones above are written back into it
    std::string status_;
    double statusAt_ = -100.0;
    bool statusBad_ = false;
    int picking_ = 0;  // 1 load, 2 save

    std::string focus_;  // the field being typed in
    ui::TextField edit_;
    std::string search_, sectionSearch_;
    bool ownOnly_ = false;  // monsters: only those with a rule of their own
    Menu menu_;
    ui::TextField find_;       // the search line of menu_
    float mx_ = 0, my_ = 0, mw_ = 0, mh_ = 0;  // where menu_ was drawn
    struct { std::string id, value; } picked_;  // a name chosen for a field; the field takes it when it is drawn
    std::map<std::string, bool> expanded_;
    bool sbDrag_ = false;
    float sbGrab_ = 0.0f;
    std::string hoverKey_;

    // the text editor
    std::string docName_;
    std::vector<std::string> doc_;
    int docLine_ = 0;

    const Host* h_ = nullptr;
    InputState in_;  // this frame's input, without the clicks an open menu takes

    void goTo(int s);
    static std::string L(const std::string& en, const std::string& arg = {}) { return text(en, arg); }
    void say(const std::string& s, bool bad = false);
    void readAll();
    void parseAll();
    FileText* file(const std::string& name);
    void touch(const std::string& name);  // this file changed
    void touchAll();
    void apply();   // writes the changes
    void cancel();  // drops them
    void setOpt(const std::string& key, const std::string& value);

    // drawing helpers
    void label(float x, float y, float w, const std::string& s, u32 col, float scale = 0.95f);
    std::string clip(const std::string& s, float scale, float w) const;
    bool btn(float x, float y, float w, const std::string& s, bool enabled = true);
    bool check(float x, float y, bool on);
    bool field(const std::string& id, float x, float y, float w, std::string& value, const std::string& hint = {},
               bool* enter = nullptr);
    void choice(const std::string& id, float x, float y, float w, const std::string& shown,
                std::vector<std::string> labels, std::vector<std::string> values,
                std::function<void(const std::string&)> pick);
    static Holds holds(const std::string& key);
    static std::string join(const std::string& old, const std::string& name, const Holds& h);
    bool nameField(const std::string& id, float x, float y, float w, std::string& value, const std::string& hint, const Holds& h,
                   const std::string& key = {}, bool button = true);
    void offer(const std::string& id, float x, float y, float w, const Holds& h);
    void nameMenu(const std::string& id, const Holds& h, const std::string& now, float right, float y);
    void otherChars(float right, float y);
    void drawMenu(float bottom);
    void skillMenu(const std::string& block, usize n, const std::string& key, float right, float y);
    enum class For { HealHp, HealSp, Cast, Stock, Any, InCart };
    void itemMenu(const std::string& id, For what, int wear, float right, float y, std::function<void(const std::string&)> pick);

    // the scrolled list: every row is kRow high, a section describes them all, only the visible ones are drawn
    float cx_ = 0, cy_ = 0, cw_ = 0, ch_ = 0;
    int rowN_ = 0;
    template <class F> void row(F&& f);
    template <class F> void pinned(F&& f);
    void endRows();
    void header(const std::string& s);
    void hint(const std::string& s);
    void option(int def);
    void optionsOf(int section, int tab);
    void blocksOf(const std::string& name, const std::string& title, const std::string& valueHint);
    void tabs(const std::vector<std::string>& names);
    void searchBox(const std::string& hintText);

    void drawMonsters();
    void drawPriority();
    void drawPickup();
    void drawItemRules();
    void drawPlugins();
    void drawEverything();
    void drawEditor();
    void openDoc(const std::string& name);
    void storeDoc();
    void storeDocKeep();  // the same, the editor stays on its file
    void drawLog();
    void pushRows(const BotCore::Line& l, float width);
    u32 logColor(const BotCore::Line& l);
    std::string logRules_;                 // consolecolors.txt that logColors_ was made of
    std::map<std::string, u32> logColors_;  // "message/exp" -> its colour, 0 = the usual text
    void follow();  // the bot itself changes config.txt ("conf ...", plugins): show what is there now

    struct LogRow { std::string text; u32 color = 0; };
    std::deque<LogRow> log_;  // the bot's lines, wrapped to the window
    u64 logSeen_ = 0;
    float logW_ = 0.0f;
    int logUp_ = 0;  // rows above the newest one
    std::string command_;
    double followAt_ = 0.0;
};

}  // namespace uaro::bot
