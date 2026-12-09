#include "trace/input.h"

namespace bn::trace_tool {

std::string ChooseDevice(const std::vector<std::string>& candidates, std::string& error) {
  if (candidates.size() == 1) {
    return candidates.front();
  }
  if (candidates.empty()) {
    error = "there is no USB serial device; plug the device in, or name a capture file or a port";
    return {};
  }
  error = "there is more than one USB serial device; name the one to read:";
  for (const std::string& candidate : candidates) {
    error += "\n  " + candidate;
  }
  return {};
}

}  // namespace bn::trace_tool
