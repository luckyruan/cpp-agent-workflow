#pragma once

#include <cstddef>
#include <functional>
#include <map>
#include <string>
#include <nlohmann/json.hpp>

namespace workflow {

using Json = nlohmann::json;
using Inputs = std::map<std::string, const Json*, std::less<>>;
using Tool = std::function<Json(const Json&, const Inputs&)>;
using Registry = std::map<std::string, Tool, std::less<>>;

constexpr std::size_t max_workers = 32;

Registry builtin_tools();

// Tools can be invoked concurrently. The arguments and input values are immutable
// and their references are valid for the duration of the call.
Json run(const Json& plan, std::size_t workers, const Registry& tools);

}  // namespace workflow
