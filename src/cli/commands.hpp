#pragma once

#include <filesystem>
#include <iosfwd>
#include <string>

#include "args.hpp"

namespace sched::cli {

/// Runs one CLI command against the session file. Returns the exit code.
int runCommand(const std::string& command, Args& args, const std::filesystem::path& sessionFile, std::ostream& out);

void printHelp(std::ostream& out);

}  // namespace sched::cli
