#include "workflow.hpp"

#include <algorithm>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <vector>

namespace workflow {
namespace {

constexpr std::size_t max_tasks = 128;
constexpr std::size_t max_dependencies = 32;
constexpr std::size_t max_items = 64;
constexpr std::size_t max_text = 16384;
constexpr std::int64_t max_integer = 1'000'000;

struct Task {
    std::string id;
    std::string tool;
    Json args;
    std::vector<std::size_t> dependencies;
    std::vector<std::size_t> dependents;
};

enum class Status { pending, succeeded, failed, skipped };

struct Result {
    Status status = Status::pending;
    Json value;
    std::string error;
};

const Json& field(const Json& obj, const char* name) {
    if (!obj.is_object() || !obj.contains(name)) {
        throw std::invalid_argument(std::string("missing field: ") + name);
    }
    return obj.at(name);
}

std::string text_field(const Json& obj, const char* name) {
    const auto& value = field(obj, name);
    if (!value.is_string()) {
        throw std::invalid_argument(std::string("expected string: ") + name);
    }
    return value.get<std::string>();
}

bool valid_id(std::string_view id) {
    return !id.empty() && id.size() <= 64 && std::all_of(id.begin(), id.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
               (c >= '0' && c <= '9') || c == '-' || c == '_';
    });
}

std::vector<Task> parse_tasks(const Json& plan, const Registry& tools) {
    const auto& entries = field(plan, "tasks");
    if (!entries.is_array() || entries.empty() || entries.size() > max_tasks) {
        throw std::invalid_argument("tasks must be an array of 1 to 128 entries");
    }

    std::map<std::string, std::size_t, std::less<>> ids;
    std::vector<Task> tasks;
    tasks.reserve(entries.size());
    for (const auto& entry : entries) {
        auto id = text_field(entry, "id");
        auto tool = text_field(entry, "tool");
        if (!valid_id(id) || !ids.emplace(id, tasks.size()).second) {
            throw std::invalid_argument("invalid or duplicate task id: " + id);
        }
        if (!tools.contains(tool)) {
            throw std::invalid_argument("unknown tool for task " + id + ": " + tool);
        }
        const auto& args = field(entry, "args");
        if (!args.is_object()) {
            throw std::invalid_argument("args must be an object for task " + id);
        }
        tasks.push_back({std::move(id), std::move(tool), args, {}, {}});
    }

    for (std::size_t i = 0; i < tasks.size(); ++i) {
        if (!entries[i].contains("depends_on")) {
            continue;
        }
        const auto& dependencies = entries[i].at("depends_on");
        if (!dependencies.is_array() || dependencies.size() > max_dependencies) {
            throw std::invalid_argument("invalid depends_on for task " + tasks[i].id);
        }
        std::set<std::size_t> seen;
        for (const auto& dependency : dependencies) {
            if (!dependency.is_string()) {
                throw std::invalid_argument("dependency ids must be strings");
            }
            const auto match = ids.find(dependency.get_ref<const std::string&>());
            if (match == ids.end() || !seen.insert(match->second).second) {
                throw std::invalid_argument("missing or duplicate dependency for task " + tasks[i].id);
            }
            const auto parent = match->second;
            tasks[i].dependencies.push_back(parent);
            tasks[parent].dependents.push_back(i);
        }
    }
    return tasks;
}

void validate_acyclic(const std::vector<Task>& tasks,
                      std::vector<std::size_t> remaining,
                      std::vector<std::size_t> ready) {
    for (std::size_t head = 0; head < ready.size(); ++head) {
        for (const auto child : tasks[ready[head]].dependents) {
            if (--remaining[child] == 0) {
                ready.push_back(child);
            }
        }
    }
    if (ready.size() != tasks.size()) {
        throw std::invalid_argument("dependency cycle");
    }
}

const Json& resolve(const Json& item, const Inputs& inputs) {
    if (!item.is_object()) {
        return item;
    }
    if (item.size() != 1) {
        throw std::invalid_argument("reference must contain only from");
    }
    const auto from = text_field(item, "from");
    const auto match = inputs.find(from);
    if (match == inputs.end()) {
        throw std::invalid_argument("reference must name a declared dependency: " + from);
    }
    return *match->second;
}

const Json& items_arg(const Json& args) {
    const auto& items = field(args, "items");
    if (!items.is_array() || items.size() > max_items) {
        throw std::invalid_argument("items must be an array with at most 64 entries");
    }
    return items;
}

Json concat(const Json& args, const Inputs& inputs) {
    std::string out;
    for (const auto& item : items_arg(args)) {
        const auto& value = resolve(item, inputs);
        if (!value.is_string()) {
            throw std::invalid_argument("concat accepts only string values");
        }
        const auto& text = value.get_ref<const std::string&>();
        if (text.size() > max_text - out.size()) {
            throw std::invalid_argument("concat output exceeds 16384 bytes");
        }
        out += text;
    }
    return out;
}

Json sum(const Json& args, const Inputs& inputs) {
    std::int64_t total = 0;
    for (const auto& item : items_arg(args)) {
        const auto& value = resolve(item, inputs);
        if (!value.is_number_integer() ||
            (value.is_number_unsigned() && value.get<std::uint64_t>() > max_integer)) {
            throw std::invalid_argument("sum accepts only integers between -1000000 and 1000000");
        }
        const auto number = value.get<std::int64_t>();
        if (number < -max_integer || number > max_integer) {
            throw std::invalid_argument("sum accepts only integers between -1000000 and 1000000");
        }
        total += number;
    }
    return total;
}

}  // namespace

Registry builtin_tools() {
    return {
        {"value", [](const Json& args, const Inputs&) -> Json { return field(args, "value"); }},
        {"concat", concat},
        {"sum", sum},
    };
}

Json run(const Json& plan, std::size_t workers, const Registry& tools) {
    if (workers == 0 || workers > max_workers) {
        throw std::invalid_argument("workers must be between 1 and 32");
    }
    const auto tasks = parse_tasks(plan, tools);
    std::vector<std::size_t> remaining;
    std::vector<std::size_t> ready;
    remaining.reserve(tasks.size());
    ready.reserve(tasks.size());
    for (std::size_t i = 0; i < tasks.size(); ++i) {
        remaining.push_back(tasks[i].dependencies.size());
        if (remaining.back() == 0) {
            ready.push_back(i);
        }
    }
    validate_acyclic(tasks, remaining, ready);

    std::vector<Result> results(tasks.size());
    std::mutex mutex;
    std::condition_variable changed;
    std::size_t head = 0;
    std::size_t done = 0;
    std::size_t running = 0;
    std::size_t peak_running = 0;
    auto worker = [&] {
        for (;;) {
            std::unique_lock lock(mutex);
            changed.wait(lock, [&] { return head < ready.size() || done == tasks.size(); });
            if (done == tasks.size()) {
                return;
            }

            const auto index = ready[head++];
            const auto& task = tasks[index];
            Result result;
            Inputs inputs;
            for (const auto parent : task.dependencies) {
                if (results[parent].status != Status::succeeded) {
                    result = {Status::skipped, {}, "dependency did not succeed: " + tasks[parent].id};
                    break;
                }
                inputs.emplace(tasks[parent].id, &results[parent].value);
            }
            if (result.status != Status::skipped) {
                peak_running = std::max(peak_running, ++running);
                lock.unlock();
                try {
                    result = {Status::succeeded, tools.at(task.tool)(task.args, inputs), {}};
                } catch (const std::exception& e) {
                    result = {Status::failed, {}, e.what()};
                } catch (...) {
                    result = {Status::failed, {}, "tool threw an unknown exception"};
                }
                lock.lock();
                --running;
            }

            results[index] = std::move(result);
            ++done;
            for (const auto child : task.dependents) {
                if (--remaining[child] == 0) {
                    ready.push_back(child);
                }
            }
            lock.unlock();
            changed.notify_all();
        }
    };

    const auto thread_count = std::min(workers, tasks.size());
    std::vector<std::jthread> pool;
    pool.reserve(thread_count);
    for (std::size_t i = 0; i < thread_count; ++i) {
        pool.emplace_back(worker);
    }
    for (auto& thread : pool) {
        thread.join();
    }

    bool ok = true;
    auto rows = Json::array();
    for (std::size_t i = 0; i < results.size(); ++i) {
        const auto& result = results[i];
        if (result.status == Status::succeeded) {
            rows.push_back({{"id", tasks[i].id}, {"status", "succeeded"}, {"value", result.value}});
        } else {
            ok = false;
            rows.push_back({{"id", tasks[i].id},
                            {"status", result.status == Status::failed ? "failed" : "skipped"},
                            {"error", result.error}});
        }
    }
    return {{"ok", ok}, {"workers", thread_count}, {"peak_running", peak_running}, {"tasks", std::move(rows)}};
}

}  // namespace workflow
