// Phase 11: the command-line tool, driven through runCommand() with a
// temporary session file (same code path as the real binary).

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <sstream>

#include "commands.hpp"
#include "session.hpp"

using namespace sched::cli;
namespace fs = std::filesystem;

namespace {

class Cli : public ::testing::Test {
protected:
    void SetUp() override {
        dir_ = fs::temp_directory_path() / ("sched-cli-" + std::to_string(::getpid()) + "-" +
                                            ::testing::UnitTest::GetInstance()->current_test_info()->name());
        fs::create_directories(dir_);
        session_ = dir_ / "session.txt";
        Style plain;
        plain.color = false;
        setStyle(plain);
    }
    void TearDown() override { fs::remove_all(dir_); }

    /// Run "scheduler <words...>" and return its output; throws on errors.
    std::string run(std::vector<std::string> words) {
        std::vector<std::string> argvStore{"scheduler"};
        argvStore.insert(argvStore.end(), words.begin(), words.end());
        std::vector<char*> argv;
        for (auto& s : argvStore) argv.push_back(s.data());
        Args args(static_cast<int>(argv.size()), argv.data(), 2);
        std::ostringstream out;
        EXPECT_EQ(runCommand(argvStore[1], args, session_, out), 0);
        return out.str();
    }

    fs::path dir_;
    fs::path session_;
};

}  // namespace

TEST_F(Cli, SpecExampleWorkflow) {
    run({"create", "--name", "P1", "--arrival", "0", "--burst", "10", "--priority", "2"});
    run({"create", "--name", "P2", "--arrival", "1", "--bursts", "4,3,2"});
    run({"algorithm", "--type", "rr", "--quantum", "4"});
    run({"cores", "--count", "2"});
    const std::string out = run({"run"});
    EXPECT_NE(out.find("Gantt chart"), std::string::npos);
    EXPECT_NE(out.find("Event history"), std::string::npos);
    EXPECT_NE(out.find("RR(q=4)"), std::string::npos);
    EXPECT_NE(out.find("2 of 2 finished"), std::string::npos);
    EXPECT_NE(out.find("CPU utilization"), std::string::npos);
    EXPECT_EQ(out.find("\x1b["), std::string::npos);  // no escape codes when color is off
    const std::string metrics = run({"metrics"});
    EXPECT_NE(metrics.find("Avg waiting time"), std::string::npos);
}

TEST_F(Cli, SessionRoundTripsEverySetting) {
    run({"resource", "--name", "disk", "--instances", "2"});
    run({"create", "--name", "A", "--arrival", "3", "--bursts", "5,2,1", "--priority", "7", "--category", "batch",
         "--memory", "64", "--affinity", "0,2", "--lock", "disk@1-4x2"});
    run({"algorithm", "--spec", "mlfq:2/4:boost=50"});
    run({"cores", "--count", "3", "--per-core", "--steal", "--balance", "9"});
    run({"config", "--switch-cost", "2", "--initial-switch", "off", "--memory", "512", "--deadlock", "avoid",
         "--inheritance", "on", "--starvation", "77"});
    const Session s = Session::load(session_);
    EXPECT_EQ(s.cores, 3);
    EXPECT_TRUE(s.perCore && s.steal);
    EXPECT_EQ(s.balance, 9);
    EXPECT_EQ(s.switchCost, 2);
    EXPECT_FALSE(s.chargeInitialDispatch);
    EXPECT_EQ(s.memory, 512);
    EXPECT_EQ(s.deadlock, sched::DeadlockHandling::Avoid);
    EXPECT_TRUE(s.inheritance);
    EXPECT_EQ(s.starvation, 77);
    EXPECT_EQ(s.algorithm, "mlfq:2/4:boost=50");
    EXPECT_EQ(s.effectivePolicy(), "percore:3:mlfq:2/4:boost=50:steal:balance=9");
    ASSERT_EQ(s.processes.size(), 1u);
    const auto& p = s.processes[0];
    EXPECT_EQ(p.arrivalTime, 3);
    EXPECT_EQ(p.priority, 7);
    EXPECT_EQ(p.category, "batch");
    EXPECT_EQ(p.memoryKb, 64);
    EXPECT_EQ(p.affinityMask, 0b101u);
    EXPECT_EQ(p.bursts.toString(), "CPU5 IO2 CPU1");
    ASSERT_EQ(p.resources.size(), 2u);
    EXPECT_EQ(p.resources[0], (sched::ResourceAction{sched::ResourceAction::Kind::Acquire, 1, 0, 2}));
    EXPECT_EQ(p.resources[1], (sched::ResourceAction{sched::ResourceAction::Kind::Release, 4, 0, 2}));
    // And it runs.
    EXPECT_NE(run({"metrics"}).find("1 of 1 finished"), std::string::npos);
}

TEST_F(Cli, CompareRunsEveryStandardPolicy) {
    run({"generate", "--preset", "mixed", "--count", "15", "--seed", "4"});
    const std::string out = run({"compare"});
    for (const char* name : {"FCFS", "SJF", "SRTF", "RR(q=4)", "MLFQ", "MLQ", "Priority(preemptive, aging=20)"}) {
        EXPECT_NE(out.find(name), std::string::npos) << name;
    }
    EXPECT_NE(out.find("Lowest average waiting time"), std::string::npos);
    const std::string some = run({"compare", "--policies", "fcfs,rr:2"});
    EXPECT_NE(some.find("RR(q=2)"), std::string::npos);
    EXPECT_EQ(some.find("SRTF"), std::string::npos);
}

TEST_F(Cli, ExportWritesCsvAndJson) {
    run({"create", "--name", "A", "--burst", "3"});
    const std::string prefix = (dir_ / "out").string();
    run({"export", "--format", "csv", "--out", prefix});
    run({"export", "--format", "json", "--out", prefix});
    std::ifstream gantt(prefix + "-gantt.csv");
    std::string header;
    std::getline(gantt, header);
    EXPECT_EQ(header, "algorithm,core,kind,pid,name,start,end");
    run({"export", "--format", "html", "--out", prefix});
    std::ifstream html(prefix + ".html");
    const std::string page((std::istreambuf_iterator<char>(html)), {});
    EXPECT_EQ(page.rfind("<!DOCTYPE html>", 0), 0u);
    EXPECT_NE(page.find("const DATA = {"), std::string::npos);
    EXPECT_NE(page.find("\"comparison\":[{"), std::string::npos);  // other policies included
    EXPECT_EQ(page.find("http://") == std::string::npos || page.find("http://www.w3.org/2000/svg") != std::string::npos, true);
    std::ifstream json(prefix + ".json");
    const std::string body((std::istreambuf_iterator<char>(json)), {});
    EXPECT_NE(body.find("\"makespan\":3"), std::string::npos);
}

TEST_F(Cli, DemosRun) {
    const std::string d = run({"deadlock-demo"});
    EXPECT_NE(d.find("DEADLOCK at t=2"), std::string::npos);
    EXPECT_NE(d.find("SAFE, sequence: P1 P3 P0 P2 P4"), std::string::npos);
    const std::string i = run({"inversion-demo"});
    EXPECT_NE(i.find("H completes at t=14"), std::string::npos);
    EXPECT_NE(i.find("H completes at t=8"), std::string::npos);
}

TEST_F(Cli, ErrorsAreReportedAndDoNotCorruptTheSession) {
    run({"create", "--name", "A", "--burst", "3"});
    std::vector<std::vector<std::string>> bad{
        {"create", "--nme", "B"},       {"create", "--name", "A"},          {"create", "--name", "B", "--burst", "0"},
        {"algorithm", "--type", "xyz"}, {"cores", "--count", "0"},          {"create", "--name", "C", "--lock", "R@1-2"},
        {"frobnicate"},                 {"config", "--deadlock", "maybe"},
    };
    for (auto& words : bad) {
        std::vector<std::string> store{"scheduler"};
        store.insert(store.end(), words.begin(), words.end());
        std::vector<char*> argv;
        for (auto& s : store) argv.push_back(s.data());
        std::ostringstream out;
        EXPECT_ANY_THROW({
            Args args(static_cast<int>(argv.size()), argv.data(), 2);
            (void)runCommand(store[1], args, session_, out);
        }) << words[0];
    }
    const Session s = Session::load(session_);
    ASSERT_EQ(s.processes.size(), 1u);
    EXPECT_EQ(s.cores, 1);
}

TEST_F(Cli, ResetClearsTheSession) {
    run({"create", "--name", "A", "--burst", "3"});
    run({"reset"});
    EXPECT_TRUE(Session::load(session_).processes.empty());
}

TEST_F(Cli, ColorModeEmitsEscapesAndAlignsTables) {
    Style colored;
    colored.color = true;
    setStyle(colored);
    run({"create", "--name", "A", "--burst", "3"});
    const std::string out = run({"run"});
    EXPECT_NE(out.find("\x1b[48;5;"), std::string::npos);  // colored Gantt blocks
    // Every table row has the same visible width despite the color codes.
    std::istringstream lines(out);
    std::string line;
    std::size_t rowWidth = 0;
    while (std::getline(lines, line)) {
        if (line.find("PID") == std::string::npos || line.find("Arrive") == std::string::npos) continue;
        rowWidth = displayWidth(line);
        std::getline(lines, line);  // separator
        EXPECT_EQ(displayWidth(line), rowWidth);
        std::getline(lines, line);  // first data row
        EXPECT_EQ(displayWidth(line), rowWidth);
        break;
    }
    EXPECT_GT(rowWidth, 0u);
}
