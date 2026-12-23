#pragma once
// The settings files of the bot (uOK210 / OpenKore control/*.txt), edited in place (S. 23.12): what the window does not
// know - comments, unknown keys, !include, the order of the lines - goes back to the file exactly as it was read.
// The parsing rules are those of src/FileParsers.pm, so the bot reads what the window shows.
#include <string>
#include <string_view>
#include <vector>

#include "core/Types.hpp"

namespace uaro::bot {

// The lines of a text file with its own line ending and BOM.
class KoreText {
public:
    void parse(std::string_view text);
    std::string str() const;
    const std::vector<std::string>& lines() const { return lines_; }

protected:
    std::vector<std::string> lines_;
    bool crlf_ = false, bom_ = false, lastEol_ = true;
};

// config.txt: "key value" lines and "name value { ... }" blocks.
class KoreConfig : public KoreText {
public:
    struct Option { std::string key, value; };
    struct Block {
        std::string name, value;
        int open = -1, close = -1;  // line numbers, valid until the next change
    };
    void parse(std::string_view text);

    // Top-level options. A key written twice counts with its last value, as in the bot.
    bool has(const std::string& key) const;
    std::string get(const std::string& key) const;
    void set(const std::string& key, const std::string& value);
    std::vector<Option> options() const;

    // The blocks called name ("" = all), in the order of the file.
    std::vector<Block> blocks(const std::string& name = {}) const;
    std::string blockGet(const Block& b, const std::string& key) const;
    std::vector<Option> blockOptions(const Block& b) const;
    void blockSet(int open, const std::string& key, const std::string& value);
    void blockValue(int open, const std::string& value);
    int blockAdd(const std::string& name, const std::string& value);  // after the last one of its kind; its line
    void blockRemove(int open);
    int blockMove(int open, int dir);  // swap with the previous / next one of the same name; its new line

private:
    enum class Kind { Raw, Option, Open, Close };
    struct Info { Kind kind = Kind::Raw; std::string key, value; bool inBlock = false; };
    std::vector<Info> info_;
    void index();
    int blockEnd(int open) const;
};

// mon_control, items_control, pickupitems, priority: one name a line, then numbers.
class KoreTable : public KoreText {
public:
    enum class Kind { Monsters, Items, Pickup, Priority };
    struct Row { std::string name; std::vector<std::string> args; int line = -1; };
    explicit KoreTable(Kind k) : kind_(k) {}
    void parse(std::string_view text);
    const std::vector<Row>& rows() const { return rows_; }
    const Row* find(std::string_view name) const;  // case does not matter; the last line wins, as in the bot
    void set(const std::string& name, const std::vector<std::string>& args);  // changes the row or adds one
    void remove(std::string_view name);  // every line of that name
    void move(std::string_view name, int dir);  // Priority: the upper one goes first

private:
    Kind kind_;
    std::vector<Row> rows_;
    void index();
    std::string format(const std::string& name, const std::vector<std::string>& args, const std::string& old) const;
};

}  // namespace uaro::bot
