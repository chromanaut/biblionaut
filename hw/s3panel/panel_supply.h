#pragma once

namespace bn::hw {

// The power of a panel without a controller, which each board implements
// (t5/panel_power.h, papers3/panel.cpp, metalio4plus/panel.cpp).
//
// DrivePanel() and PanelDown() (s3panel/drive_panel.h) call these functions in
// this order, with the panel's lines driven only in the middle:
//
//   Up(), start the bus, Drive(), send the frames, StopDriving(), stop the bus,
//   Down()
//
// An implementation does each of its steps before or after the bus starts or
// stops, as its circuit needs. The refresh task hands the refresh back to the
// loop before it calls Down(), so put slow steps there if the circuit allows
// it.
//
// Only one task at a time may use it.
class PanelSupply {
 public:
  // Switches on the power that the panel needs before its lines are driven. If
  // a step fails, switches everything off again as Down() does, and returns
  // false. The caller must then still call Down(), which returns whether
  // everything is off.
  [[nodiscard]] virtual bool Up() noexcept = 0;
  // Finishes the preparation for the frames, after the bus has begun to drive
  // the lines. Returns false if a step fails. The caller must then still call
  // StopDriving() and Down().
  [[nodiscard]] virtual bool Drive() noexcept = 0;
  // Undoes Drive(), while the lines are still driven.
  virtual void StopDriving() noexcept = 0;
  // Returns whether StopDriving() or Down() has switched the panel's drivers
  // off. While this is false, the lines must stay driven. Override it on a
  // board that switches the drivers through a part that may not accept the
  // change (t5/panel_power.h). The processor's own pins always change.
  [[nodiscard]] virtual bool DriversOff() const noexcept { return true; }
  // Switches off everything that is still on. Returns false if that fails. The
  // panel's voltages may then still be up, and the caller must call it again
  // until it returns true.
  [[nodiscard]] virtual bool Down() noexcept = 0;

 protected:
  ~PanelSupply() = default;  // Never destroyed through the interface.
};

}  // namespace bn::hw
