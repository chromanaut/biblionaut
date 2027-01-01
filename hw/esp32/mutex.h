#pragma once

#include <freertos/FreeRTOS.h>  // IWYU pragma: keep (FreeRTOS requires it before its other headers.)
#include <freertos/semphr.h>

// A FreeRTOS mutex, and a lock that holds it for a scope.
//
// The mutex contains its own storage, so its constructor never allocates or
// fails, and a global mutex is ready before any task runs. The mutex is not
// recursive. Do not lock it in an interrupt handler.

namespace bn::hw {

class Mutex {
 public:
  Mutex() noexcept = default;
  ~Mutex() = default;
  Mutex(const Mutex&) = delete;
  Mutex& operator=(const Mutex&) = delete;

  // Blocks until the calling task holds the mutex.
  void Lock() noexcept { static_cast<void>(xSemaphoreTake(handle_, portMAX_DELAY)); }
  void Unlock() noexcept { static_cast<void>(xSemaphoreGive(handle_)); }

 private:
  StaticSemaphore_t storage_{};
  SemaphoreHandle_t handle_ = xSemaphoreCreateMutexStatic(&storage_);
};

// Locks a mutex on construction, and unlocks it on destruction.
class MutexLock {
 public:
  explicit MutexLock(Mutex& mutex) noexcept : mutex_(mutex) { mutex_.Lock(); }
  ~MutexLock() { mutex_.Unlock(); }
  MutexLock(const MutexLock&) = delete;
  MutexLock& operator=(const MutexLock&) = delete;

 private:
  Mutex& mutex_;
};

}  // namespace bn::hw
