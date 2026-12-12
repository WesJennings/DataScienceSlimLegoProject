#pragma once

#include "json.hpp"

#include <string>

namespace lego {
namespace bench {

/**
 * Serializes without throwing on text that is not valid UTF-8. Input ids come
 * from file names and error strings from the OS, so either can hold arbitrary
 * bytes; those become U+FFFD instead of ending the run.
 */
template <typename Json>
std::string dumpJson(const Json& value, int indent = -1) {
  return value.dump(indent, ' ', false, nlohmann::json::error_handler_t::replace);
}

}  // namespace bench
}  // namespace lego
