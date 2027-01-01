// Reads the stream on Windows (trace/input.h).

#ifndef NOMINMAX
#define NOMINMAX  // The min and max macros would hide std::min and std::max.
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
// The order matters: initguid.h makes devguid.h define the GUIDs it names.
#include <initguid.h>
//
#include <devguid.h>
#include <setupapi.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cwctype>
#include <memory>
#include <system_error>

#include "trace/input.h"

namespace bn::trace_tool {

namespace {

// Returns Windows' message for an error code.
std::string MessageOf(DWORD error) { return std::system_category().message(static_cast<int>(error)); }

// Returns whether `path` is the name of a COM port: "COM" in either case, and a
// number.
bool IsComPort(std::string_view path) {
  if (path.size() < 4 || (path[0] != 'C' && path[0] != 'c') || (path[1] != 'O' && path[1] != 'o') ||
      (path[2] != 'M' && path[2] != 'm')) {
    return false;
  }
  return std::all_of(path.begin() + 3, path.end(), [](char c) { return c >= '0' && c <= '9'; });
}

// Converts `path` to UTF-16. Returns false if it is not valid UTF-8.
bool Wide(const std::string& path, std::wstring& wide) {
  const int size = static_cast<int>(path.size());
  const int length = ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path.data(), size, nullptr, 0);
  if (length <= 0) {
    return false;
  }
  wide.resize(static_cast<std::size_t>(length));
  ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path.data(), size, wide.data(), length);
  return true;
}

// Returns the name of a COM port, which is ASCII, as a std::string.
std::string AsciiOf(const wchar_t* name) {
  std::string ascii;
  for (; *name != L'\0'; ++name) {
    ascii.push_back(static_cast<char>(*name));
  }
  return ascii;
}

}  // namespace

std::vector<std::string> FindSerialDevices() {
  std::vector<std::string> found;
  const HDEVINFO devices = ::SetupDiGetClassDevsW(&GUID_DEVCLASS_PORTS, nullptr, nullptr, DIGCF_PRESENT);
  if (devices == INVALID_HANDLE_VALUE) {
    return found;
  }
  SP_DEVINFO_DATA device = {};
  device.cbSize = sizeof(device);
  for (DWORD i = 0; ::SetupDiEnumDeviceInfo(devices, i, &device) != 0; ++i) {
    // Windows uses its own driver, usbser, for a USB device of class CDC ACM,
    // such as the ESP32-C3's own USB port.
    std::array<wchar_t, 64> service{};
    if (::SetupDiGetDeviceRegistryPropertyW(devices, &device, SPDRP_SERVICE, nullptr,
                                            reinterpret_cast<BYTE*>(service.data()),
                                            static_cast<DWORD>(sizeof(service) - sizeof(wchar_t)), nullptr) == 0 ||
        ::_wcsicmp(service.data(), L"usbser") != 0) {
      continue;
    }
    const HKEY key = ::SetupDiOpenDevRegKey(devices, &device, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_READ);
    if (key == INVALID_HANDLE_VALUE) {
      continue;
    }
    std::array<wchar_t, 32> port{};
    DWORD size = sizeof(port) - sizeof(wchar_t);
    DWORD type = 0;
    const LSTATUS status =
        ::RegQueryValueExW(key, L"PortName", nullptr, &type, reinterpret_cast<BYTE*>(port.data()), &size);
    ::RegCloseKey(key);
    if (status == ERROR_SUCCESS && type == REG_SZ) {
      found.push_back(AsciiOf(port.data()));
    }
  }
  ::SetupDiDestroyDeviceInfoList(devices);
  std::sort(found.begin(), found.end());
  return found;
}

struct Input::Source {
  enum class Kind : std::uint8_t {
    kFile,     // Ends at the end of the file.
    kPipe,     // Ends when the other end closes it.
    kConsole,  // A terminal, which has no end.
    kSerial,   // A COM port. It ends if the device is unplugged.
  };
  HANDLE handle = INVALID_HANDLE_VALUE;
  bool owned = false;
  Kind kind = Kind::kFile;
  int timeoutMs = -1;  // The timeout that Read() last set on the COM port.
};

Input::Input() = default;

Input::~Input() {
  if (source_ != nullptr && source_->owned && source_->handle != INVALID_HANDLE_VALUE) {
    ::CloseHandle(source_->handle);
  }
}

bool Input::Open(const std::string& path, std::string& error) {
  source_ = std::make_unique<Source>();
  Source& source = *source_;
  if (path == "-") {
    source.handle = ::GetStdHandle(STD_INPUT_HANDLE);
  } else {
    // Open a COM port by its name in the device namespace, which is the only
    // way to open COM10 and above. Open it exclusively, so that no other
    // program reads from it at the same time.
    const bool port = IsComPort(path);
    std::wstring wide;
    if (!Wide(port ? "\\\\.\\" + path : path, wide)) {
      error = "cannot open " + path + ": the name is not UTF-8";
      return false;
    }
    source.handle = ::CreateFileW(wide.c_str(), port ? GENERIC_READ | GENERIC_WRITE : GENERIC_READ,
                                  port ? 0 : FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                                  FILE_ATTRIBUTE_NORMAL, nullptr);
    if (source.handle == INVALID_HANDLE_VALUE) {
      error = "cannot open " + path + ": " + MessageOf(::GetLastError());
      return false;
    }
    source.owned = true;
  }

  DCB settings = {};
  settings.DCBlength = sizeof(settings);
  const DWORD type = ::GetFileType(source.handle);
  if (type == FILE_TYPE_CHAR && ::GetCommState(source.handle, &settings) != 0) {
    source.kind = Source::Kind::kSerial;
  } else if (type == FILE_TYPE_CHAR) {
    source.kind = Source::Kind::kConsole;
  } else if (type == FILE_TYPE_PIPE) {
    source.kind = Source::Kind::kPipe;
  }
  live_ = source.kind == Source::Kind::kSerial || source.kind == Source::Kind::kConsole;

  if (source.kind == Source::Kind::kSerial && source.owned) {
    // Raw mode, without flow control. Keep DTR and RTS off: on an ESP32, RTS
    // resets the chip and DTR selects its boot mode. With DTR on, a restart
    // would leave the chip in its download mode (ResetDevice()). A USB port
    // ignores the speed.
    settings.BaudRate = CBR_115200;
    settings.ByteSize = 8;
    settings.Parity = NOPARITY;
    settings.StopBits = ONESTOPBIT;
    settings.fBinary = TRUE;
    settings.fParity = FALSE;
    settings.fOutxCtsFlow = FALSE;
    settings.fOutxDsrFlow = FALSE;
    settings.fDtrControl = DTR_CONTROL_DISABLE;
    settings.fDsrSensitivity = FALSE;
    settings.fOutX = FALSE;
    settings.fInX = FALSE;
    settings.fErrorChar = FALSE;
    settings.fNull = FALSE;
    settings.fRtsControl = RTS_CONTROL_DISABLE;
    settings.fAbortOnError = FALSE;
    if (::SetCommState(source.handle, &settings) == 0) {
      error = "cannot switch " + path + " to raw mode: " + MessageOf(::GetLastError());
      return false;
    }
  }
  return true;
}

// Not const, because it changes the state of the device.
// NOLINTNEXTLINE(readability-make-member-function-const)
bool Input::ResetDevice() {
  if (!live_ || source_ == nullptr || !source_->owned || source_->kind != Source::Kind::kSerial) {
    return false;
  }
  // As in input_posix.cpp: keep DTR off, so that the chip starts the
  // application, and then pulse RTS, which resets it.
  const HANDLE port = source_->handle;
  if (::EscapeCommFunction(port, CLRDTR) == 0 || ::EscapeCommFunction(port, SETRTS) == 0) {
    return false;
  }
  ::Sleep(100);
  return ::EscapeCommFunction(port, CLRRTS) != 0;
}

Input::Result Input::Read(std::span<std::uint8_t> buffer, int timeoutMs, std::size_t& count) {
  count = 0;
  if (source_ == nullptr) {
    return Result::kEnd;
  }
  Source& source = *source_;
  auto ask = static_cast<DWORD>(std::min<std::size_t>(buffer.size(), MAXDWORD));
  DWORD got = 0;
  switch (source.kind) {
    case Source::Kind::kSerial:
      // These values make ReadFile() return the bytes that have arrived. If
      // there are none, it waits for the first bytes, up to the timeout.
      if (source.timeoutMs != timeoutMs) {
        COMMTIMEOUTS timeouts = {};
        timeouts.ReadIntervalTimeout = MAXDWORD;
        timeouts.ReadTotalTimeoutMultiplier = MAXDWORD;
        timeouts.ReadTotalTimeoutConstant = static_cast<DWORD>(std::max(timeoutMs, 1));
        if (::SetCommTimeouts(source.handle, &timeouts) == 0) {
          return Result::kEnd;
        }
        source.timeoutMs = timeoutMs;
      }
      if (::ReadFile(source.handle, buffer.data(), ask, &got, nullptr) == 0) {
        return Result::kEnd;  // Unplugged.
      }
      if (got == 0) {
        return Result::kTimeout;
      }
      break;
    case Source::Kind::kPipe: {
      // Windows cannot wait on a pipe, so check it every few milliseconds. The
      // check fails once the other end has closed the pipe.
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
      DWORD available = 0;
      while (available == 0) {
        if (::PeekNamedPipe(source.handle, nullptr, 0, nullptr, &available, nullptr) == 0) {
          return Result::kEnd;
        }
        if (available == 0) {
          if (std::chrono::steady_clock::now() >= deadline) {
            return Result::kTimeout;
          }
          ::Sleep(5);
        }
      }
      ask = std::min(ask, available);
      if (::ReadFile(source.handle, buffer.data(), ask, &got, nullptr) == 0 || got == 0) {
        return Result::kEnd;
      }
      break;
    }
    case Source::Kind::kConsole:
      if (::WaitForSingleObject(source.handle, static_cast<DWORD>(std::max(timeoutMs, 0))) != WAIT_OBJECT_0) {
        return Result::kTimeout;
      }
      if (::ReadFile(source.handle, buffer.data(), ask, &got, nullptr) == 0 || got == 0) {
        return Result::kEnd;
      }
      break;
    case Source::Kind::kFile:
      if (::ReadFile(source.handle, buffer.data(), ask, &got, nullptr) == 0 || got == 0) {
        return Result::kEnd;  // Zero bytes mean the end of the file.
      }
      break;
  }
  count = got;
  return Result::kData;
}

}  // namespace bn::trace_tool
