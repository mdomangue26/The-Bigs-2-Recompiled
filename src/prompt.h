// thebigs2 - the console's own pop-ups (the on-screen keyboard for names, message boxes), drawn
// like the game's menus and usable with a controller. The SDK's stand-ins need a keyboard or a
// mouse, which a PlayStation 5 doesn't have here.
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
