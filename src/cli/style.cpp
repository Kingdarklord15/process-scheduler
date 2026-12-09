#include "style.hpp"

#include <array>
#include <cstdlib>
#include <cstring>

#include <sys/ioctl.h>
#include <unistd.h>

namespace sched::cli {

namespace {
// Pleasant, distinguishable 256-color palette (blue, orange, green, pink,
// purple, teal, gold, red, sky, lime, rose, slate).
constexpr std::array<int, 12> kPalette{33, 208, 41, 205, 135, 37, 178, 167, 75, 113, 211, 103};
}  // namespace

Style Style::detect() {
    Style s;
    const bool tty = ::isatty(STDOUT_FILENO) != 0;
    const char* term = std::getenv("TERM");
    s.color = tty && std::getenv("NO_COLOR") == nullptr && !(term && std::strcmp(term, "dumb") == 0);
    winsize ws{};
    if (tty && ::ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 40) {
        s.width = ws.ws_col;
    } else if (const char* cols = std::getenv("COLUMNS")) {
        const int c = std::atoi(cols);
        if (c > 40) s.width = c;
    }
    return s;
}

std::string Style::paint(std::string_view text, std::string_view sgr) const {
    if (!color || text.empty()) return std::string(text);
    std::string out = "\x1b[";
    out += sgr;
    out += 'm';
    out += text;
    out += "\x1b[0m";
    return out;
}

std::string Style::processBg(Pid pid) const {
    const int c = kPalette[static_cast<std::size_t>(pid > 0 ? pid - 1 : 0) % kPalette.size()];
    return "48;5;" + std::to_string(c) + ";38;5;16";  // black text on the color
}

std::string Style::processFg(Pid pid) const {
    const int c = kPalette[static_cast<std::size_t>(pid > 0 ? pid - 1 : 0) % kPalette.size()];
    return "1;38;5;" + std::to_string(c);
}

std::size_t displayWidth(std::string_view s) {
    std::size_t w = 0;
    for (std::size_t i = 0; i < s.size(); ++i) {
        const auto c = static_cast<unsigned char>(s[i]);
        if (c == 0x1b) {  // skip "ESC [ ... m"
            while (i < s.size() && s[i] != 'm') ++i;
            continue;
        }
        if ((c & 0xC0) != 0x80) ++w;  // count code points, not continuation bytes
    }
    return w;
}

std::string pad(std::string_view s, std::size_t width, bool right) {
    const std::size_t w = displayWidth(s);
    if (w >= width) return std::string(s);
    const std::string fill(width - w, ' ');
    return right ? fill + std::string(s) : std::string(s) + fill;
}

}  // namespace sched::cli
