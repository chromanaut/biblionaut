#pragma once

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include "core/trace.h"
#include "esp32/loop.h"
#include "hw/busy_watch.h"

namespace bn::hw {

// What a panel's driver does in the interrupt handler of the panel's BUSY
// line when the line shows that the controller has finished. The drivers of
// the X4, the X3 and the Eegoread A4 all call this one function, so none can
// leave out a step that the others take.
//
// It takes the end of the spell from `watch` in one step, so that only one
// of the two, the handler or the driver, acts on it. If the handler took it,
// the function records the spell's span, gives `idle` to a driver that is
// waiting for the end, and wakes the loop. The loop learns that the
// controller has finished when its wait ends, and only then sends the
// controller the next step of a refresh or any other command. Waking the
// loop makes it send them at once, not after the rest of its pause.
inline void ReportBusyEndFromIsr(BusyWatch& watch, SemaphoreHandle_t idle) noexcept {
  BusySpell spell;
  if (!watch.TakeEnd(spell)) {
    return;
  }
  BN_TRACE_TOP_SPAN_SINCE(spell.span, spell.sinceTrace, spell.argument);
  BaseType_t higherPriorityTaskWoken = pdFALSE;
  xSemaphoreGiveFromISR(idle, &higherPriorityTaskWoken);
  watch.Reported();
  if (higherPriorityTaskWoken == pdTRUE) {
    portYIELD_FROM_ISR();
  }
  WakeLoopFromIsr();
}

}  // namespace bn::hw
