#pragma once

#include <filesystem>
#include <iosfwd>
#include <string>

#include "args.hpp"
#include "style.hpp"

namespace sched::cli {

/// Runs one CLI command against the session file. Returns the exit code.
int runCommand(const std::string& command, Args& args, const std::filesystem::path& sessionFile, std::ostream& out);

void printHelp(std::ostream& out);

/// Output style for all commands (default: detected from the terminal).
void setStyle(const Style& s);

}  // namespace sched::cli
