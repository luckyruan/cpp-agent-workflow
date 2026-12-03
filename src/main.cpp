#include "workflow.hpp"

#include <array>
#include <charconv>
#include <iostream>
#include <stdexcept>
#include <string_view>

namespace {

std::size_t worker_count(int argc, char* argv[]) {
    if (argc == 1) {
        return 4;
    }
    if (argc != 3 || std::string_view(argv[1]) != "--workers") {
        throw std::invalid_argument("usage: cpp-agent-workflow [--workers 1..32]");
    }
    const std::string_view value = argv[2];
    std::size_t workers = 0;
    const auto end = value.data() + value.size();
    const auto parsed = std::from_chars(value.data(), end, workers);
    if (parsed.ec != std::errc{} || parsed.ptr != end ||
        workers == 0 || workers > workflow::max_workers) {
        throw std::invalid_argument("workers must be between 1 and 32");
    }
    return workers;
}

workflow::Json read_plan() {
    constexpr std::size_t limit = 1024 * 1024;
    std::array<char, 4096> buffer{};
    std::string input;
    while (std::cin) {
        std::cin.read(buffer.data(), buffer.size());
        const auto count = static_cast<std::size_t>(std::cin.gcount());
        if (count > limit - input.size()) {
            throw std::invalid_argument("plan exceeds 1 MiB");
        }
        input.append(buffer.data(), count);
    }
    if (!std::cin.eof() || std::cin.bad()) {
        throw std::runtime_error("could not read the plan");
    }
    const auto limit_depth = [](int depth, workflow::Json::parse_event_t, workflow::Json&) {
        if (depth > 64) {
            throw std::invalid_argument("JSON nesting exceeds 64 levels");
        }
        return true;
    };
    return workflow::Json::parse(input, limit_depth);
}

}  // namespace

int main(int argc, char* argv[]) {
    try {
        const auto workers = worker_count(argc, argv);
        const auto result = workflow::run(read_plan(), workers, workflow::builtin_tools());
        std::cout << result.dump(2) << '\n';
        return result.at("ok").get<bool>() ? 0 : 1;
    } catch (const std::exception& e) {
        const workflow::Json error = {{"ok", false}, {"error", e.what()}};
        std::cout << error.dump(-1, ' ', false, workflow::Json::error_handler_t::replace) << '\n';
        return 2;
    }
}
