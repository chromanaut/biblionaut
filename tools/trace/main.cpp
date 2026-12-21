#include <array>
#include <charconv>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "trace/decoder.h"
#include "trace/input.h"
#include "trace/memory_summary.h"
#include "trace/output.h"
#include "trace/slow_turns.h"
#include "trace/summary.h"

namespace {

volatile std::sig_atomic_t interrupted = 0;

void OnInterrupt(int /*signal*/) { interrupted = 1; }

void PrintUsage(const char* program) {
  std::fprintf(stderr,
               "usage: %s [options] [INPUT]\n"
               "\n"
               "Decodes a Biblionaut diagnostic stream: prints its events and, with --out,\n"
               "writes a timeline to open at ui.perfetto.dev or chrome://tracing.\n"
               "\n"
               "INPUT is a capture file, '-' for standard input, or a serial device such\n"
               "as /dev/cu.usbmodem101. With no INPUT, bn-trace finds the USB serial\n"
               "device itself. It restarts a serial device first, so that the capture\n"
               "begins with the device's boot, and then reads the device until Ctrl-C.\n"
               "\n"
               "  -o, --out FILE    write the timeline (trace-event JSON) to FILE\n"
               "  -s, --save FILE   also write the bytes it reads, unchanged, to FILE\n"
               "  -q, --quiet       do not print the events\n"
               "      --summary     print a timing table per boot in place of events\n"
               "      --memory-summary  report page memory changes and heap minima per boot\n"
               "      --slow-turns[=US]  report turns longer than US microseconds (default 5000)\n"
               "      --seconds N   stop after N seconds\n"
               "      --no-reset    do not restart a serial device before reading it\n",
               program);
}

struct Options {
  std::string input;
  std::string out;
  std::string save;
  bool quiet = false;
  bool summary = false;
  bool memorySummary = false;
  std::optional<std::uint32_t> slowTurns;
  bool reset = true;
  double seconds = 0;  // 0: no limit.
};

// Returns false if the arguments are wrong.
bool ParseOptions(int argc, char** argv, Options& options) {
  for (int i = 1; i < argc; ++i) {
    const std::string argument = argv[i];
    const bool hasValue = i + 1 < argc;
    if ((argument == "-o" || argument == "--out") && hasValue) {
      options.out = argv[++i];
    } else if ((argument == "-s" || argument == "--save") && hasValue) {
      options.save = argv[++i];
    } else if (argument == "-q" || argument == "--quiet") {
      options.quiet = true;
    } else if (argument == "--summary") {
      options.summary = true;
    } else if (argument == "--memory-summary") {
      options.memorySummary = true;
    } else if (argument == "--slow-turns") {
      options.slowTurns = 5000;
    } else if (argument.starts_with("--slow-turns=")) {
      std::string_view number = argument;
      number.remove_prefix(std::string_view("--slow-turns=").size());
      std::uint32_t threshold = 0;
      const auto result = std::from_chars(number.data(), number.data() + number.size(), threshold);
      if (result.ec != std::errc{} || result.ptr != number.data() + number.size()) {
        return false;
      }
      options.slowTurns = threshold;
    } else if (argument == "--no-reset") {
      options.reset = false;
    } else if (argument == "--seconds" && hasValue) {
      char* end = nullptr;
      options.seconds = std::strtod(argv[++i], &end);
      if (end == nullptr || *end != '\0' || options.seconds <= 0) {
        return false;
      }
    } else if (argument == "-" || argument.empty() || argument[0] != '-') {
      if (!options.input.empty()) {
        return false;
      }
      options.input = argument;
    } else {
      return false;
    }
  }
  return true;
}

}  // namespace

int main(int argc, char** argv) {
  Options options;
  if (!ParseOptions(argc, argv, options)) {
    PrintUsage(argv[0]);
    return 2;
  }

  std::string error;
  if (options.input.empty()) {
    options.input = bn::trace_tool::ChooseDevice(bn::trace_tool::FindSerialDevices(), error);
    if (options.input.empty()) {
      std::fprintf(stderr, "error: %s\n", error.c_str());
      return 1;
    }
    std::fprintf(stderr, "Found %s.\n", options.input.c_str());
  }

  bn::trace_tool::Input input;
  if (!input.Open(options.input, error)) {
    std::fprintf(stderr, "error: %s\n", error.c_str());
    return 1;
  }

  std::ofstream saved;
  if (!options.save.empty()) {
    saved.open(options.save, std::ios::binary);
    if (!saved) {
      std::fprintf(stderr, "error: cannot write %s\n", options.save.c_str());
      return 1;
    }
  }

  std::signal(SIGINT, OnInterrupt);
  // Only a device the tool restarted has leftovers to filter out.
  bn::trace_tool::BootFilter bootFilter;
  bootFilter.GiveUp();
  if (input.IsLive()) {
    if (options.reset) {
      // Without this the capture starts wherever the device happens to be,
      // and misses the boot messages and the hello that names the firmware.
      if (input.ResetDevice()) {
        std::fprintf(stderr, "Restarted the device.\n");
        bootFilter = bn::trace_tool::BootFilter();
      } else {
        std::fprintf(stderr, "Could not restart the device, so the capture starts wherever the device is now.\n");
      }
    }
    std::fprintf(stderr, "Reading %s; press Ctrl-C to stop.\n", options.input.c_str());
  }

  bn::trace_tool::StreamDecoder decoder;
  bn::trace_tool::PerfettoWriter timeline;
  bn::trace_tool::TimingSummary summary;
  bn::trace_tool::MemorySummary memory;
  bn::trace_tool::SlowTurns slow(options.slowTurns.value_or(0));
  const auto show = [&](const std::vector<bn::trace_tool::Event>& events) {
    for (const bn::trace_tool::Event& event : events) {
      if (options.summary) {
        summary.Add(event, std::cout);
      }
      if (options.memorySummary) {
        memory.Add(event, std::cout);
      }
      if (options.slowTurns) {
        slow.Add(event, std::cout);
      }
      if (!options.quiet && !options.summary && !options.memorySummary && !options.slowTurns) {
        std::puts(bn::trace_tool::FormatEvent(event).c_str());
      }
      if (!options.out.empty()) {
        timeline.Add(event);
      }
    }
    std::fflush(stdout);
  };
  const auto handleEvents = [&] {
    std::vector<bn::trace_tool::Event> shown;
    for (bn::trace_tool::Event& event : decoder.TakeEvents()) {
      bootFilter.Push(std::move(event), shown);
    }
    show(shown);
  };

  // How long to wait for a restarted device to show its boot before showing
  // whatever arrives.
  constexpr double kBootWaitSeconds = 3.0;

  const auto started = std::chrono::steady_clock::now();
  std::array<std::uint8_t, 4096> buffer{};
  while (interrupted == 0) {
    const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    if (options.seconds > 0 && elapsed >= options.seconds) {
      break;
    }
    if (bootFilter.Waiting() && elapsed >= kBootWaitSeconds) {
      std::fprintf(stderr, "The device sent no boot messages after the restart; showing everything it sends.\n");
      show(bootFilter.GiveUp());
    }
    std::size_t count = 0;
    const auto result = input.Read(buffer, 100, count);
    if (result == bn::trace_tool::Input::Result::kEnd) {
      break;
    }
    if (result == bn::trace_tool::Input::Result::kData) {
      const std::span<const std::uint8_t> bytes = std::span(buffer).first(count);
      if (saved.is_open()) {
        saved.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
      }
      decoder.Feed(bytes);
      handleEvents();
    }
  }
  decoder.Finish();
  handleEvents();
  // If the input ended while events were still being held, they are all
  // there is.
  show(bootFilter.GiveUp());
  summary.Finish(std::cout);
  if (options.slowTurns && !slow.Seen()) {
    std::fprintf(stderr, "No application turns. Use a level 3 capture.\n");
  }
  if (options.memorySummary) {
    memory.Finish(std::cout);
    if (!memory.Seen()) {
      std::fprintf(stderr, "No page memory samples. Use a level 3 capture from a device with a heap probe.\n");
    }
  }

  if (!options.out.empty()) {
    std::ofstream out(options.out);
    if (!out) {
      std::fprintf(stderr, "error: cannot write %s\n", options.out.c_str());
      return 1;
    }
    timeline.Write(out);
  }

  if (bootFilter.Skipped() > 0) {
    std::fprintf(stderr, "Skipped %zu events that the device had buffered before the restart.\n", bootFilter.Skipped());
  }
  const bn::trace_tool::DecoderStats& stats = decoder.Stats();
  std::fprintf(stderr, "%zu bytes read. Frames: %zu. Trace records: %zu. Plain-text lines: %zu. Boots: %d.\n",
               stats.bytes, stats.frames, stats.records, stats.rawTextLines, stats.boots - bootFilter.SkippedBoots());
  if (stats.droppedRecords > 0) {
    std::fprintf(stderr, "warning: the device lost %zu trace records because its buffer was full\n",
                 stats.droppedRecords);
  }
  if (stats.damagedCrashReports > 0) {
    std::fprintf(stderr, "warning: skipped %zu crash reports that arrived incomplete or damaged\n",
                 stats.damagedCrashReports);
  }
  if (stats.unsupportedFrames > 0) {
    std::fprintf(stderr, "warning: skipped %zu frames of an unknown type or stream protocol\n",
                 stats.unsupportedFrames);
  }
  if (!options.out.empty()) {
    std::fprintf(stderr, "Wrote the timeline to %s\n", options.out.c_str());
  }
  return 0;
}
