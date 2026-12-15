#include "epub/import_reason.h"

namespace bn::epub {

const char* ImportReasonName(ImportReason reason) noexcept {
  switch (reason) {
    case ImportReason::kNone:
      return "none";
    case ImportReason::kNoFile:
      return "no file";
    case ImportReason::kUnreadable:
      return "unreadable";
    case ImportReason::kNotXml:
      return "not XML";
    case ImportReason::kNoMemory:
      return "no memory";
  }
  return "?";
}

}  // namespace bn::epub
