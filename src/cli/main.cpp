// Entry point of the `scheduler` command-line tool.

#include <cstdlib>
#include <iostream>

#include "commands.hpp"
#include "common/errors.hpp"

int main(int argc, char** argv) {
    if (argc < 2) {
        sched::cli::printHelp(std::cout);
        return 0;
    }
    // A global --session FILE may appear anywhere; strip it before parsing.
    std::filesystem::path session = "scheduler-session.txt";
    if (const char* env = std::getenv("SCHEDULER_SESSION")) session = env;
    std::vector<char*> rest;
    for (int i = 0; i < argc; ++i) {
        if (std::string(argv[i]) == "--session" && i + 1 < argc) {
            session = argv[++i];
        } else {
            rest.push_back(argv[i]);
        }
    }
    const std::string command = rest.size() > 1 ? rest[1] : "help";
    try {
        sched::cli::Args args(static_cast<int>(rest.size()), rest.data(), 2);
        return sched::cli::runCommand(command, args, session, std::cout);
    } catch (const sched::SchedulerError& e) {
        std::cerr << "error: " << e.what() << '\n';
        return 2;
    } catch (const std::exception& e) {
        std::cerr << "error: " << e.what() << '\n';
        return 1;
    }
}
