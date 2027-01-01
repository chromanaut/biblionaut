#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>

// Counters and gauges, such as the number of card reads and the free heap. They
// cost little enough to be in every build.
//
// A metric is an object with a name. The constructor of a metric adds it to a
// registry, so a part can declare a metric next to the code that updates it:
//
//   core::Counter sdReads{"sd_reads"};
//   ...
//   sdReads.Add();
//
// The registry formats all of its metrics as text, which the application sends
// on the diagnostic stream (docs/diagnostics.md).

namespace bn::core {

class Counter;
class Gauge;

// A set of metrics that are reported together. Construct every metric on one
// thread before another thread reads the registry. A metric at namespace scope
// meets this rule, because its constructor runs before main().
class MetricRegistry {
 public:
  constexpr MetricRegistry() noexcept = default;

  MetricRegistry(const MetricRegistry&) = delete;
  MetricRegistry& operator=(const MetricRegistry&) = delete;
  ~MetricRegistry() = default;

  std::size_t CounterCount() const noexcept { return counterCount_; }
  std::size_t GaugeCount() const noexcept { return gaugeCount_; }

  // Writes the metrics into `out` as one line, without a line ending:
  //
  //   sd_reads=12 sd_bytes=48000 heap_free=91000[76000..130000]
  //
  // The counters come first, and then the gauges as last[min..max], each group
  // in the order of registration. A gauge that was never set is name=-. The
  // text ends with a zero byte. The line stops before the first metric that
  // does not fit. Returns the length without the zero byte.
  std::size_t FormatLine(std::span<char> out) const noexcept;

  struct Formatted {
    std::size_t length = 0;  // Characters written, without the zero byte.
    std::size_t count = 0;   // Metrics written.
  };

  // Like FormatLine(), but starts at metric number `first`, counted from 0 over
  // the counters and then the gauges. To write a long list as several lines,
  // call it again with `first` raised by the returned count. A count of 0 while
  // metrics remain means that the next metric does not fit in `out` at all.
  Formatted FormatItems(std::span<char> out, std::size_t first) const noexcept;

 private:
  friend class Counter;
  friend class Gauge;

  Counter* firstCounter_ = nullptr;
  Counter* lastCounter_ = nullptr;
  Gauge* firstGauge_ = nullptr;
  Gauge* lastGauge_ = nullptr;
  std::size_t counterCount_ = 0;
  std::size_t gaugeCount_ = 0;
};

// Returns the registry that a metric joins by default.
MetricRegistry& DefaultMetrics() noexcept;

// A total that only increases. Any task may add to it or read it at any time.
class Counter {
 public:
  // `name` must outlive the counter, as a string literal does.
  explicit Counter(const char* name, MetricRegistry& registry = DefaultMetrics()) noexcept;

  Counter(const Counter&) = delete;
  Counter& operator=(const Counter&) = delete;
  ~Counter() = default;

  void Add(std::uint32_t amount = 1) noexcept { value_.fetch_add(amount, std::memory_order_relaxed); }

  std::uint32_t Value() const noexcept { return value_.load(std::memory_order_relaxed); }
  const char* Name() const noexcept { return name_; }

 private:
  friend class MetricRegistry;

  const char* name_;
  Counter* next_ = nullptr;
  std::atomic<std::uint32_t> value_{0};
};

// A value sampled from time to time, with the lowest and the highest value set
// so far. Any task may set or read it at any time. Set() updates the lowest and
// highest values before it stores the value. So a task that reads Last() first,
// and then Min() and Max(), finds the value between them.
class Gauge {
 public:
  // `name` must outlive the gauge, as a string literal does.
  explicit Gauge(const char* name, MetricRegistry& registry = DefaultMetrics()) noexcept;

  Gauge(const Gauge&) = delete;
  Gauge& operator=(const Gauge&) = delete;
  ~Gauge() = default;

  void Set(std::uint32_t value) noexcept;

  // Returns whether Set() has been called. Until then, the functions below
  // return 0.
  bool HasValue() const noexcept { return hasValue_.load(std::memory_order_acquire); }
  std::uint32_t Last() const noexcept { return last_.load(std::memory_order_acquire); }
  std::uint32_t Min() const noexcept { return HasValue() ? min_.load(std::memory_order_relaxed) : 0; }
  std::uint32_t Max() const noexcept { return max_.load(std::memory_order_relaxed); }
  const char* Name() const noexcept { return name_; }

 private:
  friend class MetricRegistry;

  const char* name_;
  Gauge* next_ = nullptr;
  std::atomic<std::uint32_t> last_{0};
  std::atomic<std::uint32_t> min_{UINT32_MAX};
  std::atomic<std::uint32_t> max_{0};
  std::atomic<bool> hasValue_{false};
};

}  // namespace bn::core
