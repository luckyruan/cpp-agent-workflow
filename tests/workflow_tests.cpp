#include "workflow.hpp"

#include <array>
#include <barrier>
#include <iostream>
#include <stdexcept>
#include <string_view>

namespace {

using workflow::Json;

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

Json run(std::string_view plan, std::size_t workers = 2) {
    return workflow::run(Json::parse(plan), workers, workflow::builtin_tools());
}

void rejects(std::string_view plan, std::string_view message) {
    try {
        run(plan);
    } catch (const std::invalid_argument& e) {
        require(std::string_view(e.what()).find(message) != std::string_view::npos, "wrong validation error");
        return;
    }
    throw std::runtime_error("invalid plan was accepted");
}

void dependencies_and_order() {
    const auto result = run(R"({"tasks":[
        {"id":"join","tool":"concat","args":{"items":[{"from":"a"},{"from":"b"}]},"depends_on":["a","b"]},
        {"id":"a","tool":"value","args":{"value":"left"}},
        {"id":"b","tool":"value","args":{"value":"right"}}
    ]})");
    require(result["ok"] == true, "valid plan failed");
    require(result["tasks"][0]["id"] == "join", "result order changed");
    require(result["tasks"][0]["value"] == "leftright", "values did not reach the dependent tool");
}

void branch_failure() {
    const auto result = run(R"({"tasks":[
        {"id":"bad","tool":"sum","args":{"items":["x"]}},
        {"id":"blocked","tool":"value","args":{"value":0},"depends_on":["bad"]},
        {"id":"transitive","tool":"value","args":{"value":0},"depends_on":["blocked"]},
        {"id":"free","tool":"sum","args":{"items":[40,2]}}
    ]})");
    require(result["ok"] == false, "failed task must fail the run");
    require(result["tasks"][0]["status"] == "failed", "tool error was lost");
    require(result["tasks"][1]["status"] == "skipped", "child of failed task ran");
    require(result["tasks"][2]["status"] == "skipped", "skip did not propagate");
    require(result["tasks"][3]["value"] == 42, "independent branch was interrupted");
}

void integer_limits() {
    const auto result = run(R"({"tasks":[
        {"id":"big","tool":"sum","args":{"items":[18446744073709551615]}},
        {"id":"good","tool":"sum","args":{"items":[-1000000,1000000,42]}}
    ]})");
    require(result["tasks"][0]["status"] == "failed", "unsigned integer overflow accepted");
    require(result["tasks"][1]["value"] == 42, "valid integer limits failed");
}

void fixed_concurrency() {
    std::barrier ready(2);
    auto tools = workflow::builtin_tools();
    tools.emplace("sync", [&ready](const Json&, const workflow::Inputs&) -> Json {
        ready.arrive_and_wait();
        return true;
    });
    const auto plan = Json::parse(R"({"tasks":[
        {"id":"a","tool":"sync","args":{}},
        {"id":"b","tool":"sync","args":{}},
        {"id":"c","tool":"value","args":{"value":1}}
    ]})");
    const auto result = workflow::run(plan, 2, tools);
    require(result["ok"] == true, "fixed-worker plan failed");
    require(result["workers"] == 2 && result["peak_running"] == 2, "worker limit was not obeyed");
    const auto serial = run(R"({"tasks":[
        {"id":"a","tool":"value","args":{"value":1}},
        {"id":"b","tool":"value","args":{"value":2}}
    ]})", 1);
    require(serial["peak_running"] == 1, "one worker ran multiple tools");
}

}  // namespace

int main() {
    try {
        dependencies_and_order();
        branch_failure();
        integer_limits();
        fixed_concurrency();
        rejects(R"({"tasks":[{"id":"a","tool":"value","args":{},"depends_on":["b"]},
                             {"id":"b","tool":"value","args":{},"depends_on":["a"]}]})", "cycle");
        rejects(R"({"tasks":[{"id":"a","tool":"value","args":{},"depends_on":["missing"]}]})", "dependency");
        rejects(R"({"tasks":[{"id":"a","tool":"value","args":{}},
                             {"id":"a","tool":"value","args":{}}]})", "duplicate task id");
        rejects(R"({"tasks":[{"id":"a","tool":"other","args":{}}]})", "unknown tool");
        std::cout << "8 workflow cases passed\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
