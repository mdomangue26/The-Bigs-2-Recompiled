// thebigs2 - ONLINE on the main menu (see online_menu.h).

#include "online_menu.h"

#include <cstdlib>
#include <string>
#include <vector>

#include "game_settings.h"
#include "online.h"
#include "openjam.h"
#include "settings.h"

namespace tb2 {

void InitOnlineMenu(std::filesystem::path config_path) {
  // TB2_OPENJAM_INI: another account file, for a second game on one PC.
  const char* other = std::getenv("TB2_OPENJAM_INI");
  openjam::Init(other && *other ? std::filesystem::path(other)
                                : config_path.parent_path() / "openjam_online.ini");
}

void StartOnline() {
  const std::vector<std::string> addresses = online::LocalAddresses();
  if (!addresses.empty()) openjam::SetLocalAddress(addresses.front());
  openjam::Watch(true);  // for the rest of the run: keeps the friends' games fresh
  // The account names the player; without one, the online_name setting.
  std::string name = openjam::GameName(openjam::Saved().user);
  if (!online::CheckName(name).empty()) name = Settings().online_name.Get();
  if (!online::CheckName(name).empty()) name = online::DefaultName();
  online::Start(online::Role::kHost, name, 0);
}

}  // namespace tb2
