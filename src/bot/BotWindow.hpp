#pragma once
// The bot's settings window (S. 23.12, Ctrl+B): the files of uOK210 (control/*.txt) edited by sections, with search,
// every option of config.txt, a text editor for macros and for any other file. Stage 1 = the window and the files;
// the bot itself (Start, the log, the command line) comes after the interface is approved.
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "bot/KoreFiles.hpp"
#include "platform/Input.hpp"
#include "ui/Widgets.hpp"

namespace uaro {
class SpriteBatch;
class Font;
}  // namespace uaro

namespace uaro::bot {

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

    void open(const std::string& dataDir);  // reads the files the first time
    void close();
    bool isOpen() const { return open_; }
    bool typing() const { return open_ && !focus_.empty(); }
    void draw(const Host& h, float x, float y, float w, float hgt);  // the body under the title bar
    void flush();                                                    // writes what was changed

    // The files of a bot folder (its control/ or the folder itself). The account lines of config.txt never travel:
    // a loaded file does not replace ours, a saved one keeps those of the bot it goes to.
    bool loadFrom(const std::string& folder);
    bool saveTo(const std::string& folder);

    // Native folder dialog; the answer comes a few frames later through folderPicked(). Empty = no dialog here,
    // the Load / Save buttons are not shown.
    std::function<void()> askFolder;
    void folderPicked(const std::string& folder);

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
    };

    bool open_ = false, loaded_ = false;
    std::string dir_;  // <data>/bot/control
    int section_ = 0, tab_ = 0, scroll_ = 0;
    KoreConfig config_, sys_;
    KoreTable mons_{KoreTable::Kind::Monsters}, items_{KoreTable::Kind::Items}, pickup_{KoreTable::Kind::Pickup},
        prio_{KoreTable::Kind::Priority};
    std::vector<FileText> files_;  // every file as text; the parsed ones above are written back into it
    double changedAt_ = -1.0;
    std::string status_;
    double statusAt_ = -100.0;
    bool statusBad_ = false;
    int picking_ = 0;  // 1 load, 2 save

    std::string focus_;  // the field being typed in
    ui::TextField edit_;
    std::string search_, sectionSearch_;
    Menu menu_;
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
    std::string L(const char* en, const char* ru) const;
    void say(const std::string& s, bool bad = false);
    void readAll();
    void parseAll();
    FileText* file(const std::string& name);
    void touch(const std::string& name);  // this file changed
    void touchAll();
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
    void drawMenu(float bottom);

    // the scrolled list: every row is kRow high, a section describes them all, only the visible ones are drawn
    float cx_ = 0, cy_ = 0, cw_ = 0, ch_ = 0;
    int rowN_ = 0;
    template <class F> void row(F&& f);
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
    void drawLog();
};

}  // namespace uaro::bot
