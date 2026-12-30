#pragma once
// A line of the game with the buttons it names in the words of what the player holds: "Press the (square) button" is "Press the X button" with an
// Xbox controller and "Press the R key" on the keyboard. Both languages; never longer than it was, or it stays as it is.
#include <cstring>
#include <string>

namespace afrika::prompts {
inline bool swap(std::string &s, const char *from, const std::string &to) {
    bool any = false;
    for (std::size_t p = 0; (p = s.find(from, p)) != std::string::npos; p += to.size()) s.replace(p, std::strlen(from), to), any = true;
    return any;
}
inline std::string say(const std::string &was, int kind) {               // 1 PlayStation, 2 Xbox, 3 keyboard
    static const char *const kNames[] = {"\u25A1", "\u25CB", "\u25B3", "\u00D7", "L1", "R1", "L2", "R2", "L3", "R3", "SELECT", "START"};
    static const char *const kXboxNames[] = {"X", "B", "Y", "A", "LB", "RB", "LT", "RT", "LS", "RS", "View", "Menu"};
    static const char *const kKeys[] = {"R", "Q", "F", "E", "Z", "C", "1", "2", "V", "B", "Tab", "Enter"};
    static const char *const kMouse[][2] = {                             // the shutter is the left mouse button, half of it is Shift
        {"half-pressing the \u25CB button] ~[or the R1 button", "holding the Shift key"},
        {"\u25CB button/R1 button", "Q key/Left click"}, {"\u25CB button or R1 button", "Q key or left mouse button"},
        {"\u25CB button or the R1 button", "Q key or left mouse button"}, {"left stick", "mouse"}, {"Left stick", "Mouse"}, {"Right stick up/down", "Mouse wheel"},
        {"directional buttons", "arrow keys"},
        {"[\u25CB tu\u015Funa]~[ya da R1'e yar\u0131m] [basarak]", "[Shift tu\u015Funu]~[bas\u0131l\u0131 tutarak]"}, {"\u25CB ya da R1 tu\u015Fuyla \u00E7ek", "Q ya da sol t\u0131kla \u00E7ek"},
        {"\u25CB tu\u015Fu / R1:", "Q / sol t\u0131k:"}, {"\u25CB tu\u015Funu ya da~R1'i bas\u0131l\u0131", "~sol t\u0131k\u0131 bas\u0131l\u0131"},
        {"Sol \u00E7ubuk", "Fare"}, {"Sa\u011F \u00E7ubuk", "Tekerlek"}, {"sol \u00E7ubu\u011Fu", "fareyi"}};
    if ((kind != 2 && kind != 3) || was.size() < 4) return was;            // a short one is a name ("L1")
    std::string s = was;
    if (kind == 3) for (const auto &m : kMouse) swap(s, m[0], m[1]);
    const auto letter = [](char c) { return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c & 0x80); };
    for (int i = 0; i < 12; ++i) for (std::size_t p = 0; (p = s.find(kNames[i], p)) != std::string::npos;) {
        const std::size_t n = std::strlen(kNames[i]), end = p + n;
        const auto next = [&](const char *t) { return !s.compare(end, std::strlen(t), t); };
        const bool button = next(" button"), tus = next(" tu\u015F"), dugme = next(" d\u00FC\u011Fme");
        if (i > 3 && ((p && letter(s[p - 1])) || (end < s.size() && letter(s[end])))) { p = end; continue; }
        if ((i == 3 || i > 9) && !button && !tus && !dugme) { p = end; continue; }     // a number of times; a word
        const std::string to = kind == 2 ? kXboxNames[i] : kKeys[i];
        if (kind == 3 && button) s.replace(end, 7, " key");
        if (kind == 3 && dugme) for (const auto &[a, b] : {std::pair<const char *, const char *>{"d\u00FC\u011Fmesiyle", "tu\u015Fuyla"}, {"d\u00FC\u011Fmesine", "tu\u015Funa"}})
            if (!s.compare(end + 1, std::strlen(a), a)) s.replace(end + 1, std::strlen(a), b);
        s.replace(p, n, to);
        p += to.size();
    }
    return s.size() <= was.size() ? s : was;
}
}  // namespace afrika::prompts
