// The offline part around the port: the settings file and starting the exe by itself.
#pragma once
#include <functional>
#include <string>
#include <vector>

namespace nobk::settings {
struct Value { std::string stored, shown; };
struct Row {
    std::string name;                  // in the settings file
    int tab = 0;                       // 0 general, 1 controller, 2 graphics: the order in the file
    std::string section, label, hint;
    std::vector<Value> values;
    std::string fallback;              // the stored value when the file has none
    std::function<void(const std::string &)> apply;   // now, while the game runs
    std::function<bool()> shown;       // not given: always
    bool child = false;
};
void load(const std::string &file);    // before the engine reads anything
void add_rows(const std::vector<Row> &rows);
void write();                          // the file with every setting and what it can be, for the player to change
void poll();                           // now and then: a file that was changed counts at once
std::string get(const std::string &name, const std::string &fallback = "");
}  // namespace nobk::settings

namespace nobk::panel {
void notice(const std::string &text);  // a line in the log; the release build shows it over the game
}

namespace nobk::boot {
void self_start(const char *title);    // once, before main: with no program on the command line the game is looked for
std::string top();                     // the folder with game\ in it
}
