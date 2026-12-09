#pragma once

#include <string>
#include <string_view>

#include "common/types.hpp"

namespace sched::cli {

/// Terminal styling. Colors are ANSI escape codes; they are switched off
/// automatically when stdout is not a terminal or NO_COLOR is set, and can be
/// forced with --color always|never. `unicode` selects box-drawing and block
/// characters (--plain turns both colors and Unicode off).
struct Style {
    bool color = false;
    bool unicode = true;
    int width = 100;  ///< terminal columns available for charts

    /// Detect from the environment (isatty, NO_COLOR, TERM, COLUMNS).
    static Style detect();

    [[nodiscard]] std::string paint(std::string_view text, std::string_view sgr) const;
    [[nodiscard]] std::string bold(std::string_view t) const { return paint(t, "1"); }
    [[nodiscard]] std::string dim(std::string_view t) const { return paint(t, "2"); }
    [[nodiscard]] std::string red(std::string_view t) const { return paint(t, "31"); }
    [[nodiscard]] std::string green(std::string_view t) const { return paint(t, "32"); }
    [[nodiscard]] std::string yellow(std::string_view t) const { return paint(t, "33"); }
    [[nodiscard]] std::string blue(std::string_view t) const { return paint(t, "34"); }
    [[nodiscard]] std::string magenta(std::string_view t) const { return paint(t, "35"); }
    [[nodiscard]] std::string cyan(std::string_view t) const { return paint(t, "36"); }

    /// A distinct 256-color background for each process (cycled).
    [[nodiscard]] std::string processBg(Pid pid) const;
    /// Foreground version of the same color (legends, names).
    [[nodiscard]] std::string processFg(Pid pid) const;

    // glyphs
    [[nodiscard]] const char* hline() const { return unicode ? "─" : "-"; }
    [[nodiscard]] const char* vline() const { return unicode ? "│" : "|"; }
    [[nodiscard]] const char* heavy() const { return unicode ? "━" : "="; }
    [[nodiscard]] const char* check() const { return unicode ? "✔" : "OK"; }
    [[nodiscard]] const char* cross() const { return unicode ? "✖" : "x"; }
    [[nodiscard]] const char* arrow() const { return unicode ? "→" : "->"; }
    [[nodiscard]] const char* full() const { return unicode ? "█" : "#"; }
    [[nodiscard]] const char* light() const { return unicode ? "░" : "~"; }
    [[nodiscard]] const char* dot() const { return unicode ? "·" : "."; }
};

/// Number of terminal columns `s` occupies (UTF-8 aware, ignores escapes).
[[nodiscard]] std::size_t displayWidth(std::string_view s);

/// `s` padded with spaces to `width` columns (left or right aligned).
[[nodiscard]] std::string pad(std::string_view s, std::size_t width, bool right = false);

}  // namespace sched::cli
