// Implements the desktop's window with SDL (third_party/sdl). The build compiles
// this file only when BN_DESKTOP_WINDOW is on.
#include <SDL3/SDL.h>  // IWYU pragma: keep (SDL's one header, which includes all the others)

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>
#include <utility>

#include "core/clock.h"
#include "core/input.h"
#include "desktop/device_layout.h"
#include "desktop/panel_view.h"
#include "desktop/sim_display.h"
#include "desktop/sim_power.h"
#include "desktop/window_input.h"
#include "hw/desktop.h"
#include "hw/platform.h"
#include "hw/touch_turns.h"

namespace bn::hw {

namespace {

constexpr std::array<std::pair<SDL_Keycode, core::Button>, 10> kKeys = {{
    {SDLK_LEFT, core::Button::kLeft},
    {SDLK_RIGHT, core::Button::kRight},
    {SDLK_UP, core::Button::kUp},
    {SDLK_DOWN, core::Button::kDown},
    {SDLK_PAGEUP, core::Button::kUp},
    {SDLK_PAGEDOWN, core::Button::kDown},
    {SDLK_RETURN, core::Button::kConfirm},
    {SDLK_ESCAPE, core::Button::kBack},
    {SDLK_BACKSPACE, core::Button::kBack},
    {SDLK_P, core::Button::kPower},
}};

std::optional<core::Button> ButtonFor(SDL_Keycode key) {
  for (const auto& [code, button] : kKeys) {
    if (code == key) {
      return button;
    }
  }
  return std::nullopt;
}

struct Colour {
  std::uint8_t r;
  std::uint8_t g;
  std::uint8_t b;
};

constexpr Colour kOutside{.r = 0x20, .g = 0x20, .b = 0x20};  // Around the device, if the aspect ratios differ.
constexpr Colour kBody{.r = 0x3C, .g = 0x3C, .b = 0x3E};
constexpr Colour kButton{.r = 0x6A, .g = 0x6A, .b = 0x6E};
constexpr Colour kButtonDown{.r = 0xE4, .g = 0xE4, .b = 0xE4};
constexpr Colour kLabel{.r = 0xF0, .g = 0xF0, .b = 0xF0};
constexpr Colour kLabelDown{.r = 0x20, .g = 0x20, .b = 0x20};

// Converts an event's timestamp to the application's clock. SDL timestamps an
// event in nanoseconds since SDL started. `ticksNs` and `nowUs` are the times
// of SDL's clock and the application's clock at one moment. The event happened
// equally long before that moment on both clocks.
std::uint64_t OnClock(std::uint64_t eventNs, std::uint64_t ticksNs, std::uint64_t nowUs) {
  const std::uint64_t agoUs = ticksNs > eventNs ? (ticksNs - eventNs) / 1000 : 0;
  return nowUs > agoUs ? nowUs - agoUs : 0;
}

SDL_FRect ToFRect(const Rect& rect) {
  return SDL_FRect{.x = static_cast<float>(rect.x),
                   .y = static_cast<float>(rect.y),
                   .w = static_cast<float>(rect.width),
                   .h = static_cast<float>(rect.height)};
}

class SdlWindow final : public PanelWindow {
 public:
  SdlWindow(core::Clock& clock, SimDisplay& display, const SimPower& power, core::Input& script)
      : clock_(clock),
        display_(display),
        power_(power),
        input_(clock, script),
        view_(display.Device().panel, display.Device().turn),
        layout_(display.Device(), view_.Turn()) {
    display_.KeepGhosts();
  }

  ~SdlWindow() override {
    if (texture_ != nullptr) {
      SDL_DestroyTexture(texture_);
    }
    if (renderer_ != nullptr) {
      SDL_DestroyRenderer(renderer_);
    }
    if (window_ != nullptr) {
      SDL_DestroyWindow(window_);
    }
    SDL_Quit();
  }

  SdlWindow(const SdlWindow&) = delete;
  SdlWindow& operator=(const SdlWindow&) = delete;

  bool OpenWindow() {
    SDL_SetAppMetadata("Biblionaut", nullptr, nullptr);
    if (!SDL_Init(SDL_INIT_VIDEO)) {
      std::fprintf(stderr, "cannot open a window: %s\n", SDL_GetError());
      return false;
    }
    const core::DisplaySize size = layout_.Size();
    if (!SDL_CreateWindowAndRenderer(TitleFor(RefreshStage::kAfter, SimDisplay::Refresh{}, false), size.width,
                                     size.height, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY, &window_,
                                     &renderer_)) {
      std::fprintf(stderr, "cannot open a window: %s\n", SDL_GetError());
      return false;
    }
    return MakeTexture();
  }

  core::Input& Buttons() noexcept override { return input_; }

  bool Pump() override {
    // Read the two clocks together, after SDL has gathered the pending events,
    // so that the timestamp of every gathered event is before this moment.
    SDL_PumpEvents();
    const std::uint64_t nowUs = clock_.NowUs();
    const std::uint64_t ticksNs = SDL_GetTicksNS();
    SDL_Event event{};
    while (SDL_PollEvent(&event)) {
      switch (event.type) {
        case SDL_EVENT_QUIT:
        case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
          return false;
        case SDL_EVENT_KEY_DOWN:
        case SDL_EVENT_KEY_UP:
          if (!OnKey(event.key, OnClock(event.key.timestamp, ticksNs, nowUs))) {
            return false;
          }
          break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP:
          // Convert to the units of the DeviceLayout.
          SDL_ConvertEventToRenderCoordinates(renderer_, &event);
          OnClick(event.button, OnClock(event.button.timestamp, ticksNs, nowUs));
          break;
        case SDL_EVENT_MOUSE_MOTION:
          SDL_ConvertEventToRenderCoordinates(renderer_, &event);
          OnDrag(event.motion, OnClock(event.motion.timestamp, ticksNs, nowUs));
          break;
        case SDL_EVENT_WINDOW_FOCUS_LOST:
          // The window does not receive a key's release while another window
          // has the focus.
          keys_ = 0;
          mouse_ = 0;
          input_.Hold(0, nowUs);
          if (const std::optional<core::InputEvent> lift = finger_.Lift(nowUs)) {
            input_.Finger(*lift);
          }
          break;
        case SDL_EVENT_WINDOW_EXPOSED:
        case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
          stale_ = true;
          break;
        default:
          break;
      }
    }

    if (view_.Update(display_, clock_.NowUs())) {
      const core::DisplaySize size = view_.Size();
      if (!SDL_UpdateTexture(texture_, nullptr, view_.Pixels().data(),
                             static_cast<int>(size.width * sizeof(std::uint32_t)))) {
        std::fprintf(stderr, "warning: cannot update the window: %s\n", SDL_GetError());
      }
      stale_ = true;
    }
    const char* title = TitleFor(view_.Stage(), display_.LastRefresh(), power_.Asleep());
    if (title_ == nullptr || std::strcmp(title, title_) != 0) {
      SDL_SetWindowTitle(window_, title);
      title_ = title;
    }
    if (input_.Told() != drawnDown_) {
      stale_ = true;
    }
    if (stale_) {
      stale_ = false;
      Draw();
    }
    return true;
  }

 private:
  // Creates a texture of the picture's size, and sets the window's units to the
  // layout's. The device keeps its aspect ratio at every size of the window.
  bool MakeTexture() {
    if (texture_ != nullptr) {
      SDL_DestroyTexture(texture_);
    }
    const core::DisplaySize picture = view_.Size();
    const core::DisplaySize size = layout_.Size();
    texture_ = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, picture.width,
                                 picture.height);
    if (texture_ == nullptr || !SDL_SetTextureScaleMode(texture_, SDL_SCALEMODE_NEAREST) ||
        !SDL_SetRenderLogicalPresentation(renderer_, size.width, size.height, SDL_LOGICAL_PRESENTATION_LETTERBOX)) {
      std::fprintf(stderr, "cannot show the panel in the window: %s\n", SDL_GetError());
      return false;
    }
    stale_ = true;
    return true;
  }

  void SetColour(const Colour& colour) { SDL_SetRenderDrawColor(renderer_, colour.r, colour.g, colour.b, 0xFF); }

  void Draw() {
    SetColour(kOutside);
    SDL_RenderClear(renderer_);
    SetColour(kBody);
    const core::DisplaySize size = layout_.Size();
    const SDL_FRect body = ToFRect(Rect{.x = 0, .y = 0, .width = size.width, .height = size.height});
    SDL_RenderFillRect(renderer_, &body);
    const SDL_FRect panel = ToFRect(layout_.Panel());
    SDL_RenderTexture(renderer_, texture_, nullptr, &panel);

    drawnDown_ = input_.Told();
    // All places of a button show the same state.
    for (const ButtonPlace& place : layout_.Places()) {
      const bool down = (drawnDown_ & core::ButtonBit(place.button)) != 0;
      SetColour(down ? kButtonDown : kButton);
      const SDL_FRect button = ToFRect(place.rect);
      SDL_RenderFillRect(renderer_, &button);
      // Center the label, in SDL's 8 by 8 letters.
      const auto across = static_cast<float>(std::strlen(place.label) * SDL_DEBUG_TEXT_FONT_CHARACTER_SIZE);
      constexpr auto kHigh = static_cast<float>(SDL_DEBUG_TEXT_FONT_CHARACTER_SIZE);
      SetColour(down ? kLabelDown : kLabel);
      SDL_RenderDebugText(renderer_, button.x + ((button.w - across) / 2), button.y + ((button.h - kHigh) / 2),
                          place.label);
    }
    SDL_RenderPresent(renderer_);
  }

  // Returns false if the window cannot show the panel any longer.
  bool OnKey(const SDL_KeyboardEvent& key, std::uint64_t timeUs) {
    if (key.repeat) {
      return true;
    }
    if (key.key == SDLK_R) {
      return key.down ? Turn() : true;
    }
    if (key.key == SDLK_G) {
      if (key.down) {
        view_.SetGhosts(!view_.Ghosts());
      }
      return true;
    }
    // Ignore the keys of buttons that the device does not have.
    if (const std::optional<core::Button> button = ButtonFor(key.key); button && layout_.Has(*button)) {
      const unsigned bit = core::ButtonBit(*button);
      keys_ = static_cast<core::ButtonSet>(key.down ? (keys_ | bit) : (keys_ & ~bit));
      input_.Hold(static_cast<core::ButtonSet>(keys_ | mouse_), timeUs);
    }
    return true;
  }

  // A click on a button holds it until the mouse button's release, wherever the
  // mouse moves. On a device with a touch panel, a click on the page is a
  // finger that lands there, follows the mouse, and lifts at the release
  // (TouchTrail). If the mouse leaves the panel, the finger stays at the
  // nearest place on it.
  void OnClick(const SDL_MouseButtonEvent& click, std::uint64_t timeUs) {
    if (click.button != SDL_BUTTON_LEFT) {
      return;
    }
    mouse_ = 0;
    if (!click.down) {
      if (const std::optional<core::InputEvent> lift = finger_.Lift(timeUs)) {
        input_.Finger(*lift);
        return;
      }
    } else if (const std::optional<core::Button> button = layout_.ButtonAt(click.x, click.y)) {
      mouse_ = core::ButtonBit(*button);
    } else if (const std::optional<PagePlace> place = layout_.PlaceAt(click.x, click.y);
               place && display_.Device().touch) {
      input_.Hold(static_cast<core::ButtonSet>(keys_ | mouse_), timeUs);
      if (const std::optional<core::InputEvent> touch = finger_.Down(*place, timeUs)) {
        input_.Finger(*touch);
      }
      return;
    }
    input_.Hold(static_cast<core::ButtonSet>(keys_ | mouse_), timeUs);
  }

  void OnDrag(const SDL_MouseMotionEvent& motion, std::uint64_t timeUs) {
    if (!finger_.IsDown()) {
      return;
    }
    if (const std::optional<PagePlace> place = layout_.PlaceAt(motion.x, motion.y, true)) {
      if (const std::optional<core::InputEvent> move = finger_.Down(*place, timeUs)) {
        input_.Finger(*move);
      }
    }
  }

  // Switches the device and the window to the other orientation.
  bool Turn() {
    const ViewTurn turn = view_.Turn() == ViewTurn::kAsRead ? ViewTurn::kAsPanel : ViewTurn::kAsRead;
    view_.SetTurn(turn);
    layout_ = DeviceLayout(display_.Device(), turn);
    int width = 0;
    int height = 0;
    if (SDL_GetWindowSize(window_, &width, &height)) {
      SDL_SetWindowSize(window_, height, width);
    }
    return MakeTexture();
  }

  core::Clock& clock_;
  SimDisplay& display_;
  const SimPower& power_;
  WindowInput input_;
  PanelView view_;
  DeviceLayout layout_;
  SDL_Window* window_ = nullptr;
  SDL_Renderer* renderer_ = nullptr;
  SDL_Texture* texture_ = nullptr;
  core::ButtonSet keys_ = 0;       // The buttons that keys hold down.
  core::ButtonSet mouse_ = 0;      // The button that the mouse holds down.
  TouchTrail finger_;              // The mouse as a finger on the page.
  core::ButtonSet drawnDown_ = 0;  // The buttons that the window draws as held.
  bool stale_ = true;              // Whether the window needs to be drawn again.
  const char* title_ = nullptr;    // The TitleFor() result that the window shows.
};

}  // namespace

const char* PanelWindow::KeysHelp() noexcept {
  return "Click the buttons, or use the keys: the arrows for Left, Right, Up and Down; Page Up and\n"
         "Page Down for Up and Down too; Return for Confirm; Escape or Backspace for Back; P for Power.\n"
         "R rotates the device. G hides the traces that fast refreshes leave, and shows them again.\n"
         "On a device with a touch panel, clicking the page touches it, and dragging slides a finger along it.\n";
}

std::unique_ptr<PanelWindow> PanelWindow::Open() {
  auto window = std::make_unique<SdlWindow>(SystemClock(), SystemSimDisplay(), SystemSimPower(), SystemInput());
  if (!window->OpenWindow()) {
    return nullptr;
  }
  return window;
}

}  // namespace bn::hw
