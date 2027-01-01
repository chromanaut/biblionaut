#pragma once

// The power of an ED047TC1 panel (s3panel/panel_bus.h), as a refresh uses
// it (s3panel/panel_controller.h). Each board supplies the panel
// differently: the T5 through a TPS65185 (t5/panel_power.h), the PaperS3
// through two pins and a boost converter (papers3/panel.h).
//
// Whatever drives the panel calls Up(), starts the bus that drives the
// panel's lines, calls Drive(), sends its frames, calls StopDriving(), and
// stops the bus (DrivePanel(), s3panel/drive_panel.h); then it calls Down().
// So the lines are driven from just after Up() until just after
// StopDriving(), and a board's implementation puts each of its steps on the
// side of the bus that its circuit needs. If the panel's drivers may still be
// on after StopDriving() (DriversOff()), the lines are driven low until
// Down() has succeeded, and only then let go. Between stopping the bus and
// Down(), the refresh task copies an image and hands the refresh back to
// the loop. Only one task at a time calls them: the refresh task, or the task
// that drives the panel before the application starts the controller.

namespace bn::hw {

class PanelSupply {
 public:
  // Switches on what the panel needs before its lines are driven. If a step
  // fails, it switches everything off again, as Down() does, and returns
  // false. The caller then calls Down() too, which returns whether
  // everything is off.
  [[nodiscard]] virtual bool Up() noexcept = 0;
  // Readies the panel to be driven, once its lines are driven. Returns false
  // if a step fails; the caller then calls StopDriving() and Down().
  [[nodiscard]] virtual bool Drive() noexcept = 0;
  // Undoes Drive(), while the lines are still driven.
  virtual void StopDriving() noexcept = 0;
  // Whether StopDriving(), or Down() after it, has switched the panel's
  // drivers off. Only a board that switches them through a part that can
  // refuse the change has to say so (t5/panel_power.h): a pin of the processor
  // always changes.
  [[nodiscard]] virtual bool DriversOff() const noexcept { return true; }
  // Switches off everything Up() switched on, unless it is off already.
  // Returns false if it could not: the panel's voltages may still be up, and
  // the caller calls it again until it returns true.
  [[nodiscard]] virtual bool Down() noexcept = 0;

 protected:
  ~PanelSupply() = default;  // Never destroyed through the interface.
};

}  // namespace bn::hw
