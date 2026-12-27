// thebigs2 - the console's own pop-ups (the on-screen keyboard for names, message boxes), drawn
// like the game's menus and usable with a controller, a keyboard or a mouse. The SDK's stand-ins
// can't be used with a controller.
#pragma once

namespace rex::ui {
class IUISystem;
}

namespace tb2 {

// Makes the UI system draw its prompts with ours. From the app's OnInit.
void InstallPrompts(rex::ui::IUISystem& ui);

// Whether one is open. UI thread.
bool PromptOpen();

}  // namespace tb2
