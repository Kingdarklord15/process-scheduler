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
    sched::cli::Style style = sched::cli::Style::detect();
    std::vector<char*> rest;
    for (int i = 0; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--session" && i + 1 < argc) {
            session = argv[++i];
        } else if (a == "--color" && i + 1 < argc) {
            const std::string v = argv[++i];
            if (v == "always") style.color = true;
            else if (v == "never") style.color = false;
        } else if (a == "--plain") {
            style.color = false;
            style.unicode = false;
        } else {
            rest.push_back(argv[i]);
        }
    }
    sched::cli::setStyle(style);
    auto fail = [&](const char* what) {
        std::cerr << style.paint(std::string(style.cross()) + " error:", "1;31") << ' ' << what << '\n';
    };
    const std::string command = rest.size() > 1 ? rest[1] : "help";
    try {
        sched::cli::Args args(static_cast<int>(rest.size()), rest.data(), 2);
        return sched::cli::runCommand(command, args, session, std::cout);
    } catch (const sched::SchedulerError& e) {
        fail(e.what());
        return 2;
    } catch (const std::exception& e) {
        fail(e.what());
        return 1;
    }
}
