// thebigs2 - online play: the Xbox Live stand-in (see online.h).
//
// Ported from MatRanc's online fork (src/online_debug.cpp there, which also
// has the tracing probes used to find all this). Addresses are guest
// addresses in the retail default.xex (sub_XXXXXXXX in generated/). Every
// hook passes straight through until a role has been picked (Active()).

#include "online.h"

#include <algorithm>
#include <atomic>
#include <thread>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <rex/hid/input_system.h>
#include <rex/hid/pad.h>
#include <rex/kernel/object/notification_broadcaster.h>
#include <rex/kernel/title_runtime.h>
#include <rex/logging/log_category.h>
#include <rex/ppc/hook.h>

#include "generated/default/thebigs2_init.h"

#include "app_services.h"
#include "game_settings.h"
#include "guest_memory.h"
#include "openjam.h"
#include "relay.h"
#include "social.h"
#include "trace_hook.h"

namespace tb2::online {
namespace {

std::atomic<Role> g_role{Role::kNone};
std::atomic<uint32_t> g_peer_ip{0};
std::mutex g_name_mutex;
char g_name[16] = "Player";

}  // namespace

Role CurrentRole() { return g_role.load(std::memory_order_acquire); }
bool Active() { return CurrentRole() != Role::kNone; }

void Start(Role role, const std::string& name, uint32_t peer_ip) {
  {
    std::lock_guard lock(g_name_mutex);
    std::memset(g_name, 0, sizeof(g_name));
    name.copy(g_name, kMaxNameLength);
  }
  g_peer_ip.store(peer_ip, std::memory_order_release);
  const bool first = !Active();
  // The SDK's profile: signed in to Xbox Live from now on, under this name.
  ApplySettingText("kernel.user_name", name);
  ApplySettingText("kernel.fake_xbox_live", "true");
  g_role.store(role, std::memory_order_release);
  if (first) {
    // Titles learn about a Live sign-in through these notifications.
    if (rex::kernel::TitleRuntime* title = Title()) {
      auto& notifier = title->GetNotificationBroadcaster();
      // XN_LIVE_CONNECTIONCHANGED: connected; XN_SYS_SIGNINCHANGED.
      notifier.BroadcastNotification(rex::kernel::XNotificationID(0x02000001), 0x001510F0u);
      notifier.BroadcastNotification(rex::kernel::XNotificationID(0x0000000A), 1);
    }
  }
  REXLOG_INFO("Online: {} as '{}'{}", role == Role::kHost ? "hosting" : "joining", name,
              role == Role::kJoin ? " -> " + FormatIp(peer_ip) : std::string());
}

std::string CheckName(const std::string& name) {
  if (name.empty()) return "Enter a player name.";
  if (name.size() > kMaxNameLength) return "Player names can have at most 8 characters.";
  for (char c : name)
    if (!std::isalnum(static_cast<unsigned char>(c)) && c != ' ' && c != '_' && c != '-')
      return "Use only letters, digits, space, _ and - in the player name.";
  if (name.front() == ' ') return "The player name can't start with a space.";
  return {};
}

std::string DefaultName() {
  const char* user = std::getenv("USER");
  if (!user || !*user) user = std::getenv("USERNAME");
  std::string name;
  for (const char* p = user ? user : ""; *p && name.size() < kMaxNameLength; ++p)
    if (std::isalnum(static_cast<unsigned char>(*p)) || *p == '_' || *p == '-') name += *p;
  return name.empty() ? "Player" : name;
}

std::string FormatIp(uint32_t ip) {
  char text[16];
  std::snprintf(text, sizeof(text), "%u.%u.%u.%u", ip >> 24, (ip >> 16) & 0xFF, (ip >> 8) & 0xFF,
                ip & 0xFF);
  return text;
}

std::vector<std::string> LocalAddresses() {
  std::vector<uint32_t> ips;
#ifdef _WIN32
  // The address the default route uses (no packet is sent).
  const SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (s != INVALID_SOCKET) {
    sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_port = htons(9);
    to.sin_addr.s_addr = htonl(0xC0000201);  // 192.0.2.1 (TEST-NET-1)
    sockaddr_in me{};
    int len = sizeof(me);
    if (connect(s, reinterpret_cast<sockaddr*>(&to), sizeof(to)) == 0 &&
        getsockname(s, reinterpret_cast<sockaddr*>(&me), &len) == 0)
      ips.push_back(ntohl(me.sin_addr.s_addr));
    closesocket(s);
  }
#else
  ifaddrs* list = nullptr;
  if (getifaddrs(&list) == 0) {
    for (ifaddrs* i = list; i; i = i->ifa_next) {
      if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET) continue;
      // Container and VM bridges aren't reachable from another machine.
      const std::string_view name = i->ifa_name ? i->ifa_name : "";
      if (name.starts_with("docker") || name.starts_with("br-") || name.starts_with("veth") ||
          name.starts_with("virbr") || name.starts_with("lxc") || name.starts_with("podman"))
        continue;
      const uint32_t ip = ntohl(reinterpret_cast<sockaddr_in*>(i->ifa_addr)->sin_addr.s_addr);
      if (ip && (ip >> 24) != 127) ips.push_back(ip);
    }
    freeifaddrs(list);
  }
#endif
  // Home networks (192.168/16, 10/8, 172.16/12) first, then VPNs like
  // Tailscale (100.64/10), then the rest.
  auto rank = [](uint32_t ip) {
    if ((ip >> 16) == 0xC0A8 || (ip >> 24) == 10 || (ip >> 20) == 0xAC1) return 0;
    if ((ip >> 22) == (0x64400000u >> 22)) return 1;
    return 2;
  };
  std::stable_sort(ips.begin(), ips.end(), [&](uint32_t a, uint32_t b) { return rank(a) < rank(b); });
  std::vector<std::string> out;
  for (uint32_t ip : ips) out.push_back(FormatIp(ip));
  return out;
}

bool ResolvePeer(const std::string& input, uint32_t& ip, std::string& error) {
  std::string text = input;
  text.erase(0, text.find_first_not_of(" \t"));
  text.erase(text.find_last_not_of(" \t") + 1);
  if (text.empty()) {
    error = "Enter the host's IP address.";
    return false;
  }
  unsigned a, b, c, d;
  char extra;
  if (std::sscanf(text.c_str(), "%u.%u.%u.%u%c", &a, &b, &c, &d, &extra) == 4) {
    if (a > 255 || b > 255 || c > 255 || d > 255) {
      error = "That isn't an IP address (each number goes up to 255).";
      return false;
    }
    ip = a << 24 | b << 16 | c << 8 | d;
    return true;
  }
  // A machine name (e.g. a Tailscale name): it has a letter (getaddrinfo
  // would take "1" or "10.1" as an address).
  if (std::none_of(text.begin(), text.end(), [](char c) { return std::isalpha(static_cast<unsigned char>(c)); })) {
    error = "That isn't an IP address: four numbers with dots, like 192.168.1.20.";
    return false;
  }
  addrinfo hints{};
  hints.ai_family = AF_INET;
  addrinfo* result = nullptr;
  if (getaddrinfo(text.c_str(), nullptr, &hints, &result) != 0 || !result) {
    error = "Couldn't find \"" + text + "\". Enter the host's IP address.";
    return false;
  }
  ip = ntohl(reinterpret_cast<sockaddr_in*>(result->ai_addr)->sin_addr.s_addr);
  freeaddrinfo(result);
  return true;
}

}  // namespace tb2::online

using tb2::online::Active;
using tb2::online::CurrentRole;
using tb2::online::Role;

namespace {

uint32_t LoadGuestU32(uint8_t* base, uint32_t addr) {
  uint32_t v = 0;
  std::memcpy(&v, GuestPtr(base, addr), sizeof(v));
  return __builtin_bswap32(v);
}
void StoreGuestU8(uint8_t* base, uint32_t addr, uint8_t v) { *GuestPtr(base, addr) = v; }
void StoreGuestU16(uint8_t* base, uint32_t addr, uint16_t v) {
  v = __builtin_bswap16(v);
  std::memcpy(GuestPtr(base, addr), &v, sizeof(v));
}
void StoreGuestU32(uint8_t* base, uint32_t addr, uint32_t v) {
  v = __builtin_bswap32(v);
  std::memcpy(GuestPtr(base, addr), &v, sizeof(v));
}
void StoreGuestU64(uint8_t* base, uint32_t addr, uint64_t v) {
  v = __builtin_bswap64(v);
  std::memcpy(GuestPtr(base, addr), &v, sizeof(v));
}
void StoreGuestBytes(uint8_t* base, uint32_t addr, const void* src, size_t len) {
  std::memcpy(GuestPtr(base, addr), src, len);
}

// Guest globals of the game's Live layer.
constexpr uint32_t kLiveMode = 0x825f50e0;       // 2 = online
constexpr uint32_t kAccountList = 0x825f50e8;    // signed-in accounts
constexpr uint32_t kPendingSignin = 0x825f50ec;  // sign-in the Live stack fills in
constexpr uint32_t kEventQueue = 0x825f50fc;     // Live event queue
constexpr uint32_t kSession = 0x825f5144;        // the OP session (0 = none)
constexpr uint32_t kSessionLock = 0x825f514c;
constexpr uint32_t kLiveUser = 0x825d4bf8;       // Live user index, 4 = no user
constexpr uint32_t kUIManager = 0x82633548;
constexpr uint32_t kLiveModeOnline = 2;
constexpr uint16_t kGameSessionPort = 1000;      // the game's own port (needs root on Linux)

// The player name as the game's account XUID: the Game Room draws the XUID's
// 8 bytes as the name (a real XUID starts with a zero byte), so the XUID is
// the name, NUL-padded. Two players need names that differ in those 8.
uint64_t XuidFromName(const char* n) {
  uint64_t x = 0;
  for (int i = 0; i < 8 && n[i]; i++) x |= uint64_t(uint8_t(n[i])) << (8 * (7 - i));
  return x;
}

}  // namespace

extern "C" REX_FUNC(__imp__sub_8240A5C0);
extern "C" REX_FUNC(__imp__sub_823EA090);
extern "C" REX_FUNC(__imp__sub_823F81B0);
extern "C" REX_FUNC(__imp__sub_8240F610);
extern "C" REX_FUNC(__imp__sub_823E3348);
extern "C" REX_FUNC(__imp__sub_82289278);
extern "C" REX_FUNC(__imp__sub_823FB6A0);

namespace {

uint32_t GuestAlloc(PPCContext& parent, uint8_t* base, uint32_t size, uint32_t flag) {
  tb2::CallFrame frame(parent);
  frame.ctx.r3.u64 = size;
  frame.ctx.r4.u64 = 25;
  frame.ctx.r5.u64 = 0;
  frame.ctx.r6.u64 = flag;
  __imp__sub_8240A5C0(frame.ctx, base);
  return frame.ctx.r3.u32;
}

void EnqueueLiveEvent(PPCContext& parent, uint8_t* base, uint32_t id) {
  tb2::CallFrame frame(parent);
  frame.ctx.r3.u64 = id;
  __imp__sub_823EA090(frame.ctx, base);
}

// The friend whose game the last search picked, for the result's name column.
std::string g_host_name;
// When to fill the friends panel again: set by a search and by the panel being
// set up.
std::chrono::steady_clock::time_point g_friends_refill{};

// The lobby is up (from a search until a room closes): its friends panel needs
// the Live user set, as the Game Room does.
bool g_in_lobby = false;

// The friends panel's tab: 0 Online, 1 Friends List (sub_8227C208).
uint32_t g_friends_tab = 1;

// One XSESSION_SEARCHRESULT (header + result + eight properties + the host's
// name) pointing at the host. Returns the header address, or 0.
constexpr uint32_t kNameChars = 20;  // as much as the game keeps, with the NUL
constexpr uint32_t kSearchResultSize = 0x08 + 0x5C + 8 * 0x18 + 2 * kNameChars;
uint32_t BuildSearchResult(PPCContext& parent, uint8_t* base, uint32_t ip_host_order) {
  constexpr uint32_t kHeaderSize = 0x08, kResultSize = 0x5C, kPropCount = 8, kPropSize = 0x18;
  constexpr uint32_t kTotal = kSearchResultSize;
  const uint32_t block = GuestAlloc(parent, base, kTotal, 1);
  if (!block) return 0;
  std::memset(GuestPtr(base, block), 0, kTotal);
  const uint32_t result = block + kHeaderSize;
  const uint32_t props = result + kResultSize;
  StoreGuestU32(base, block + 0x00, 1);  // one result
  StoreGuestU32(base, block + 0x04, result);

  const uint8_t ip[4] = {uint8_t(ip_host_order >> 24), uint8_t(ip_host_order >> 16),
                         uint8_t(ip_host_order >> 8), uint8_t(ip_host_order)};
  // XSESSION_INFO { XNKID, XNADDR, XNKEY }
  StoreGuestU64(base, result + 0x00, 0x4249473200000001ull);  // XNKID
  StoreGuestBytes(base, result + 0x08, ip, 4);                // XNADDR.ina
  StoreGuestBytes(base, result + 0x0C, ip, 4);                // XNADDR.inaOnline
  StoreGuestU16(base, result + 0x10, tb2::online::kSessionPort);
  const uint8_t mac[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x01};
  StoreGuestBytes(base, result + 0x12, mac, sizeof(mac));
  StoreGuestBytes(base, result + 0x18, ip, 4);                // SGADDR.ina
  StoreGuestU32(base, result + 0x1C, 0x12345678);             // SGADDR.security_parameter_index
  StoreGuestU64(base, result + 0x20, 0xB13EBABEBABEBABEull);  // SGADDR.xbox_id
  StoreGuestU8(base, result + 0x28, 1);                       // SGADDR.platform_type = Xbox 360
  const uint8_t key[16] = {0x42, 0x49, 0x47, 0x53, 0x32, 0x42, 0x49, 0x47,
                           0x53, 0x32, 0x42, 0x49, 0x47, 0x53, 0x32, 0x01};
  StoreGuestBytes(base, result + 0x2C, key, sizeof(key));     // XNKEY
  StoreGuestU32(base, result + 0x3C, 1);  // open public slots
  StoreGuestU32(base, result + 0x40, 0);  // open private slots
  StoreGuestU32(base, result + 0x44, 1);  // filled public slots
  StoreGuestU32(base, result + 0x48, 0);  // filled private slots
  StoreGuestU32(base, result + 0x4C, kPropCount);
  StoreGuestU32(base, result + 0x50, 0);
  StoreGuestU32(base, result + 0x54, props);
  StoreGuestU32(base, result + 0x58, 0);
  // The game wants at least eight properties: the ids its search filter asks
  // for (0x1000003e..0x10000044).
  for (uint32_t i = 0; i < kPropCount; ++i) {
    StoreGuestU32(base, props + i * kPropSize + 0x00, 0x1000003E + (i % 7));
    StoreGuestU32(base, props + i * kPropSize + 0x10, 0);
  }
  // The eighth is the host name the lobby row shows (XUSER_PROPERTY with a
  // UTF-16 string: size at +16, pointer at +20).
  const uint32_t prop = props + (kPropCount - 1) * kPropSize;
  const uint32_t wide = props + kPropCount * kPropSize;
  const uint32_t len = uint32_t(std::min<size_t>(g_host_name.size(), kNameChars - 1));
  for (uint32_t i = 0; i < len; ++i)
    StoreGuestU16(base, wide + 2 * i, uint8_t(g_host_name[i]));
  StoreGuestU32(base, prop + 0x00, 0x40008109);
  StoreGuestU8(base, prop + 0x08, 4);  // XUSER_DATA_TYPE_UNICODE
  StoreGuestU32(base, prop + 0x10, 2 * (len + 1));
  StoreGuestU32(base, prop + 0x14, wide);
  return block;
}

// The account our sign-in made (sub_823E9F18), kept through sign-out resets.
uint32_t g_fake_account = 0;

// The statically linked Live stack never finishes a sign-in (no service). The
// game itself creates the pending sign-in object (*kPendingSignin, 0x38
// bytes) that Live would fill in and then raise event 0x3C, which makes
// sub_823F5F88 build the account with the game's own constructor
// (sub_823E9F18). We fill a new pending object and raise the event.
void MaybeInjectAccount(PPCContext& parent, uint8_t* base) {
  static bool injected = false;
  if (LoadGuestU32(base, kLiveMode) != kLiveModeOnline) {
    injected = false;  // left Live mode: sign in again next time
    return;
  }
  if (injected || !LoadGuestU32(base, kAccountList) || !LoadGuestU32(base, kEventQueue)) return;
  const uint32_t pending = GuestAlloc(parent, base, 0x38, 1);
  if (!pending) {
    REXLOG_WARN("Online: sign-in allocation failed");
    return;
  }
  std::memset(GuestPtr(base, pending), 0, 0x38);
  char name[16] = {};
  {
    std::lock_guard lock(tb2::online::g_name_mutex);
    std::memcpy(name, tb2::online::g_name, sizeof(name));
  }
  StoreGuestU32(base, pending + 0x00, 0);  // user index
  // +0x08: the account's 16-byte player id, sent in the participant table and
  // shown as the gamertag; its first 8 bytes also serve as an id.
  std::memcpy(GuestPtr(base, pending + 0x08), name, 16);
  StoreGuestU32(base, pending + 0x18, 0);  // account type (Live)
  StoreGuestU64(base, pending + 0x1C, XuidFromName(name));
  StoreGuestU32(base, pending + 0x24, 0);  // user flags
  StoreGuestU32(base, pending + 0x28, 2);  // signed in to Live
  StoreGuestU32(base, pending + 0x2C, 0);  // guest number
  StoreGuestU32(base, pending + 0x30, 4);
  StoreGuestU8(base, pending + 0x34, 1);
  // The old pending object is left alone (the Live stack may still free it).
  StoreGuestU32(base, kPendingSignin, pending);
  EnqueueLiveEvent(parent, base, 0x3C);
  injected = true;
  REXLOG_INFO("Online: signed in to the stand-in Live as '{}'", name);
}

uint32_t g_stats_mgr = 0;  // stats manager with a request pending
uint32_t g_board_mgr = 0;  // the same, waiting for a leaderboard page
bool g_return_to_menu_pending = false;
// A match just ended: the return to the menu waits for this player, so the
// results stay up however fast the other one leaves.
bool g_show_results = false;
std::atomic<bool> g_link_up{false};  // g_in_match, for the render thread
bool g_skip_empty_table = false;
bool g_in_match = false;  // the lockstep link is up: the room takes nobody else

// True once this machine's player has pressed and released A, B or Start (not
// in the first second), or after a minute.
bool ResultsRead() {
  static std::chrono::steady_clock::time_point since{};
  static bool down = false;
  const auto now = std::chrono::steady_clock::now();
  if (since == std::chrono::steady_clock::time_point{}) since = now, down = false;
  constexpr rex::u16 kLeave = rex::hid::kPadA | rex::hid::kPadB | rex::hid::kPadStart;
  bool held = false;
  if (rex::hid::IInputSystem* input = tb2::Input()) {
    for (rex::u32 user = 0; user < 4; ++user)
      if (auto reading = input->GetState(user)) held |= (reading->state.buttons & kLeave) != 0;
  }
  bool done = now - since >= std::chrono::seconds(60);
  if (now - since >= std::chrono::seconds(1)) {
    if (held) down = true;
    done |= down && !held;
  }
  if (done) since = {};
  return done;
}

// True if ip (host order) is one of this machine's addresses (only those can
// be bound).
bool IsOwnIp(uint32_t ip) {
  if ((ip >> 24) == 127) return true;
  const auto fd = socket(AF_INET, SOCK_DGRAM, 0);
#ifdef _WIN32
  if (fd == INVALID_SOCKET) return false;
#else
  if (fd < 0) return false;
#endif
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(ip);
  const bool own = bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0;
#ifdef _WIN32
  closesocket(fd);
#else
  close(fd);
#endif
  return own;
}

}  // namespace

// --- Roster: the download server is gone, use the built-in roster ----------

// "Is the local roster up to date?" (Quick Match): yes, skip the download.
extern "C" REX_FUNC(__imp__sub_822DD5A0);
extern "C" REX_FUNC(sub_822DD5A0) {
  if (Active()) {
    ctx.r3.u64 = 1;
    return;
  }
  [[clang::musttail]] return __imp__sub_822DD5A0(ctx, base);
}

// Roster download start (roster object vtable+0x14): mark it in progress and
// queue an empty download response (event 0x35); the roster object then
// reports "download complete" (0x37) and keeps the built-in roster.
extern "C" REX_FUNC(__imp__sub_823F08F8);
extern "C" REX_FUNC(sub_823F08F8) {
  if (Active()) {
    if (const uint32_t obj = ctx.r3.u32) StoreGuestU8(base, obj + 0xC, 1);
    EnqueueLiveEvent(ctx, base, 0x35);
    return;
  }
  [[clang::musttail]] return __imp__sub_823F08F8(ctx, base);
}

// --- Sign-in -----------------------------------------------------------------

// The sign-in processor (only advances queue entries of type 0x3C).
extern "C" REX_FUNC(__imp__sub_823F5F88);
extern "C" REX_FUNC(sub_823F5F88) {
  if (Active()) {
    // The offline boot left the Live user index at 0 (the local profile);
    // with no session that makes sub_823F12B0 here read guest address 0.
    // Same rule as the sub_823E9EB0 hook: 4 until a session exists.
    if (!LoadGuestU32(base, kSession) && LoadGuestU32(base, kLiveUser) < 4)
      StoreGuestU32(base, kLiveUser, 4);
    MaybeInjectAccount(ctx, base);
  }
  [[clang::musttail]] return __imp__sub_823F5F88(ctx, base);
}

// The account constructor: remember our account.
extern "C" REX_FUNC(__imp__sub_823E9F18);
extern "C" REX_FUNC(sub_823E9F18) {
  __imp__sub_823E9F18(ctx, base);
  if (Active() && ctx.r3.u32) g_fake_account = ctx.r3.u32;
}

// sub_823F5DA0(user, reason) signs a user out and deletes the account; the
// online manager calls it as a "Live disconnected" reset. Keep ours.
extern "C" REX_FUNC(__imp__sub_823F5DA0);
extern "C" REX_FUNC(sub_823F5DA0) {
  if (Active() && g_fake_account) {
    tb2::CallFrame frame(ctx);
    frame.ctx.r3.u64 = ctx.r3.u32;
    __imp__sub_823E3348(frame.ctx, base);  // the user's account
    if (frame.ctx.r3.u32 == g_fake_account) return;
  }
  [[clang::musttail]] return __imp__sub_823F5DA0(ctx, base);
}

// Boot race: a sign-in message can arrive before the UI manager exists; the
// "Signing in" dialog code (sub_822A5328) then reads a null vtable.
extern "C" REX_FUNC(__imp__sub_822A5328);
extern "C" REX_FUNC(sub_822A5328) {
  const uint32_t mgr = LoadGuestU32(base, kUIManager);
  if (!mgr || !LoadGuestU32(base, mgr + 4)) {
    REXLOG_WARN("Online: sign-in dialog skipped, UI manager not ready yet");
    return;
  }
  [[clang::musttail]] return __imp__sub_822A5328(ctx, base);
}

// sub_822A5060(mgr, reason): a Live connection-lost event (sign out + "You
// must be connected to Xbox LIVE"). Before a session exists there is nothing
// to lose.
extern "C" REX_FUNC(__imp__sub_822A5060);
extern "C" REX_FUNC(sub_822A5060) {
  if (Active() && !LoadGuestU32(base, kSession)) {
    REXLOG_INFO("Online: Live-lost dialog skipped (reason {}, no session)", ctx.r4.s32);
    return;
  }
  [[clang::musttail]] return __imp__sub_822A5060(ctx, base);
}

// sub_823E9EB0(user) sets the Live user index. With user 0 set and no session
// the Live code looks the user up in a list our account isn't in and reads
// guest address 0: keep it at 4 ("no user") until a session exists
// (sub_82289560 below sets it then).
extern "C" REX_FUNC(__imp__sub_823E9EB0);
extern "C" REX_FUNC(sub_823E9EB0) {
  if (Active() && ctx.r3.s32 < 4 && !LoadGuestU32(base, kSession)) ctx.r3.u64 = 4;
  [[clang::musttail]] return __imp__sub_823E9EB0(ctx, base);
}

// --- Matchmaking ---------------------------------------------------------------

// Search decides: join the first friend who has a game open, else host.
namespace {
void PickRole() {
  std::string address;
  const tb2::openjam::Status status = tb2::openjam::Get();
  std::string host;
  if (const tb2::openjam::Game* game = tb2::openjam::PickGame(status)) {
    address = game->address;
    host = game->host;
  }
  if (address.empty()) address = tb2::openjam::Saved().join;
  uint32_t ip = 0;
  std::string error;
  const bool join = !address.empty() && tb2::online::ResolvePeer(address, ip, error);
  if (join) tb2::online::g_peer_ip.store(ip, std::memory_order_release);
  tb2::openjam::SetJoining(join ? host : std::string());
  // A friend's game from the server can also be reached through the relay.
  if (join && !host.empty())
    tb2::relay::Join(host, ip);
  else
    tb2::relay::StopJoining();
  tb2::relay::WatchHosting();
  g_host_name = host.empty() ? "HOST" : host;
  tb2::online::g_role.store(join ? Role::kJoin : Role::kHost, std::memory_order_release);
  REXLOG_INFO("Online: search as {}{}", join ? "joiner -> " : "host", join ? address : std::string());
}
}  // namespace

// sub_823F82D8 ends the search start: it issues the (dead) Live search. The
// host gets "No Game Rooms found" (it then creates one with X); the joiner
// gets one result, the host's address, processed by sub_823F81B0.
extern "C" REX_FUNC(__imp__sub_823F82D8);
extern "C" REX_FUNC(sub_823F82D8) {
  const uint32_t manager = ctx.r3.u32;
  // Search with the user unset again: with 0 and no session a second search crashed.
  if (g_in_lobby && !LoadGuestU32(base, kSession) && LoadGuestU32(base, kLiveUser) == 0)
    StoreGuestU32(base, kLiveUser, 4);
  g_in_lobby = false;
  __imp__sub_823F82D8(ctx, base);
  if (!manager || !Active()) return;
  PickRole();
  g_in_lobby = true;
  g_friends_refill = std::chrono::steady_clock::now() + std::chrono::seconds(2);
  const Role role = CurrentRole();
  if (role == Role::kHost) {
    // No session here: Create Game makes its own (a second one here used to
    // crash on a later Search).
    StoreGuestU32(base, manager + 0xA8, 0);  // search status
    return;
  }
  const uint32_t ip = tb2::online::g_peer_ip.load(std::memory_order_acquire);
  const uint32_t block = BuildSearchResult(ctx, base, ip);
  if (!block) {
    REXLOG_WARN("Online: search result allocation failed");
    return;
  }
  StoreGuestU32(base, manager + 0xE0, block);  // result list
  StoreGuestU32(base, manager + 0xDC, kSearchResultSize);
  StoreGuestU32(base, manager + 0xA8, 0);
  tb2::CallFrame frame(ctx);
  frame.ctx.r3.u64 = manager;
  __imp__sub_823F81B0(frame.ctx, base);
  REXLOG_INFO("Online: search result -> {}:{}", tb2::online::FormatIp(ip), tb2::online::kSessionPort);
}

// --- Sessions -----------------------------------------------------------------

// The OP session's constructor takes the session lock, its teardown releases
// it. A session still registered at construction is an orphan whose lock
// would stay held (host stuck on "Exiting match"): release it once.
extern "C" REX_FUNC(__imp__sub_823F43B0);
extern "C" REX_FUNC(sub_823F43B0) {
  if (Active()) {
    if (const uint32_t old = LoadGuestU32(base, kSession)) {
      REXLOG_INFO("Online: session 0x{:08X} replaced without teardown, releasing its lock", old);
      tb2::CallFrame frame(ctx);
      frame.ctx.r3.u64 = kSessionLock;
      __imp__sub_8240F610(frame.ctx, base);
    }
  }
  [[clang::musttail]] return __imp__sub_823F43B0(ctx, base);
}

// Session health check: it wants a Live account for the Live user index;
// ours is user 0.
extern "C" REX_FUNC(__imp__sub_823F9960);
extern "C" REX_FUNC(sub_823F9960) {
  if (!Active()) {
    [[clang::musttail]] return __imp__sub_823F9960(ctx, base);
  }
  const uint32_t saved_user = LoadGuestU32(base, kLiveUser);
  if (saved_user != 0) StoreGuestU32(base, kLiveUser, 0);
  __imp__sub_823F9960(ctx, base);
  if (saved_user != 0) StoreGuestU32(base, kLiveUser, saved_user);
}

// Per-player stats request (Game Room names): it bails out while the Live
// user index is 4. Use user 0 for the call, and pump the manager afterwards
// (sub_82289560: the Game Room never does).
extern "C" REX_FUNC(__imp__sub_823EE498);
extern "C" REX_FUNC(sub_823EE498) {
  if (!Active()) {
    [[clang::musttail]] return __imp__sub_823EE498(ctx, base);
  }
  const uint32_t mgr = ctx.r3.u32;
  const uint32_t saved_user = LoadGuestU32(base, kLiveUser);
  const bool fix = saved_user == 4;
  if (fix) StoreGuestU32(base, kLiveUser, 0);
  __imp__sub_823EE498(ctx, base);
  if ((ctx.r3.u32 & 0xFF) == 1) g_stats_mgr = mgr;
  if (fix) StoreGuestU32(base, kLiveUser, saved_user);
}

// The online menu's command handler (r4+4 = the command's id). STAT CARD asks
// sub_823E9E90 for the Live user's account and does nothing while the user index
// is 4: use user 0 for that call (and for LEADERBOARDS). Never for the other
// commands: with a Live user, the ROSTER DOWNLOADS screen (sub_823F0880) reads
// a Live object that does not exist and the game crashes.
extern "C" REX_FUNC(__imp__sub_8230CF78);
extern "C" REX_FUNC(__imp__sub_823FF9C8);
extern "C" REX_FUNC(sub_8230CF78) {
  if (!Active()) {
    [[clang::musttail]] return __imp__sub_8230CF78(ctx, base);
  }
  const uint32_t command = LoadGuestU32(base, ctx.r4.u32 + 4);
  // The game's own id of a command name.
  const auto id = [&](uint32_t name, uint32_t length) {
    tb2::CallFrame frame(ctx);
    frame.ctx.r3.u64 = name;
    frame.ctx.r4.u64 = length;
    __imp__sub_823FF9C8(frame.ctx, base);
    return frame.ctx.r3.u32;
  };
  const bool fix = LoadGuestU32(base, kLiveUser) == 4 &&
                   (command == id(0x8203EB84, 8) ||    // "Statcard"
                    command == id(0x82036E88, 12));  // "Leaderboards"
  if (fix) StoreGuestU32(base, kLiveUser, 0);
  __imp__sub_8230CF78(ctx, base);
  if (fix) StoreGuestU32(base, kLiveUser, 4);
}

// LEADERBOARDS. sub_823E78E0(stats, start) asks for a page of a table by rank
// (spec at stats+28, results buffer at +272, overlapped at +232, pending at
// +262, page size +8, start +20). The SDK has no rows to give, so before the
// update (sub_823FB6A0) reads the results, write them from what the OpenJam
// server keeps: our record and our friends'. Only exhibition (views 39 and 1:
// ranked and unranked) is played online.
extern "C" REX_FUNC(__imp__sub_823E78E0);
extern "C" REX_FUNC(sub_823E78E0) {
  const uint32_t mgr = ctx.r3.u32;
  __imp__sub_823E78E0(ctx, base);
  if (!Active() || !*GuestPtr(base, mgr + 262)) return;
  g_board_mgr = mgr;
  g_stats_mgr = mgr;  // pumped even if the screen does not
  REXLOG_INFO("Online: leaderboard view {} asked from row {}", LoadGuestU32(base, mgr + 28),
              LoadGuestU32(base, mgr + 20));
}

static void FillBoard(uint8_t* base, uint32_t mgr) {
  const uint32_t results = LoadGuestU32(base, mgr + 272);
  const uint32_t view = results ? LoadGuestU32(base, results + 4) : 0;
  if (!view) return;
  const uint32_t id = LoadGuestU32(base, view);
  if (id != 39 && id != 1) return;
  auto cards = tb2::openjam::Get().cards;
  cards.erase(std::remove_if(cards.begin(), cards.end(),
                             [](const tb2::openjam::Card& c) { return !c.games; }),
              cards.end());
  std::sort(cards.begin(), cards.end(),
            [](const tb2::openjam::Card& a, const tb2::openjam::Card& b) {
              if (a.skill != b.skill) return a.skill > b.skill;
              if (a.wins != b.wins) return a.wins > b.wins;
              if (a.losses != b.losses) return a.losses < b.losses;
              return a.name < b.name;
            });
  const uint32_t total = uint32_t(cards.size());
  const uint32_t start = LoadGuestU32(base, mgr + 20);
  const uint32_t page = LoadGuestU32(base, mgr + 8);
  const uint32_t rows = start < total ? std::min(page, total - start) : 0;
  const uint32_t columns = std::min(LoadGuestU32(base, mgr + 32), 64u);
  const uint32_t first_row = results + 8 + 16;  // one view
  uint32_t column = first_row + rows * 48;
  StoreGuestU32(base, view + 4, total);
  StoreGuestU32(base, view + 8, rows);
  StoreGuestU32(base, view + 12, rows ? first_row : 0);
  for (uint32_t i = 0; i < rows; ++i) {
    const auto& card = cards[start + i];
    const uint32_t row = first_row + i * 48;
    char name[16] = {};
    std::snprintf(name, sizeof(name), "%s", card.name.c_str());
    // The XUID is the Game Room name, so OPEN STAT CARD finds the same player.
    StoreGuestU64(base, row, XuidFromName(tb2::openjam::GameName(card.name).c_str()));
    StoreGuestU32(base, row + 8, start + i + 1);  // rank
    StoreGuestU32(base, row + 12, 0);
    StoreGuestU64(base, row + 16, card.skill);  // rating
    StoreGuestBytes(base, row + 0x18, name, sizeof(name));
    StoreGuestU32(base, row + 0x28, columns);
    StoreGuestU32(base, row + 0x2C, columns ? column : 0);
    for (uint32_t c = 0; c < columns; ++c, column += 24) {
      const uint8_t* spec = GuestPtr(base, mgr + 36 + c * 2);
      const uint16_t column_id = uint16_t(spec[0] << 8 | spec[1]);
      // 1 wins, 2 losses, 3 streak (negative: losing; sign extended).
      const uint64_t value = column_id == 1   ? card.wins
                             : column_id == 2 ? card.losses
                             : column_id == 3 ? uint64_t(int64_t(card.streak))
                                              : 0;
      StoreGuestU64(base, column, 0);
      StoreGuestU64(base, column + 8, 0);
      StoreGuestU16(base, column, column_id);
      StoreGuestU8(base, column + 8, 1);  // X_USER_DATA_TYPE_INT32
      StoreGuestU64(base, column + 16, value);
    }
  }
  REXLOG_INFO("Online: leaderboard view {}: {} of {} rows", id, rows, total);
}

extern "C" REX_FUNC(sub_823FB6A0) {
  const uint32_t mgr = ctx.r3.u32;
  // Done (not ERROR_IO_PENDING) and successful: fill before the game reads it.
  if (g_board_mgr && mgr == g_board_mgr && *GuestPtr(base, mgr + 262) &&
      LoadGuestU32(base, mgr + 232) == 0) {
    g_board_mgr = 0;
    FillBoard(base, mgr);
  }
  __imp__sub_823FB6A0(ctx, base);
}

// sub_823FA9F8(stats, slot) takes the answer of a one-player request (our own row,
// asked with each tab of the LEADERBOARDS). Its row reader also stores that
// answer's row count, 1, as the table's total (stats+16), and the screen then
// hides every row but the first. Only the pages (sub_823FB6A0) set a table's
// total; type 1 (stats+4) is the STAT CARD, not a table.
extern "C" REX_FUNC(__imp__sub_823FA9F8);
extern "C" REX_FUNC(sub_823FA9F8) {
  const uint32_t stats = ctx.r3.u32;
  const bool table = Active() && stats && LoadGuestU32(base, stats + 4) != 1;
  const uint32_t total = table ? LoadGuestU32(base, stats + 16) : 0;
  __imp__sub_823FA9F8(ctx, base);
  if (table) StoreGuestU32(base, stats + 16, total);
}

// The STAT CARD's row (view 40): sub_823EE958(stats, row, results, index) copies
// columns 1-20 and the rating into the game's row, all zero without Live. Fill
// the player's boxes with what the OpenJam server keeps.
extern "C" REX_FUNC(__imp__sub_823EE958);
extern "C" REX_FUNC(sub_823EE958) {
  const uint32_t row = ctx.r4.u32;
  const uint32_t results = ctx.r5.u32;
  const uint32_t index = ctx.r6.u32;
  __imp__sub_823EE958(ctx, base);
  if (!Active() || !row || !results) return;
  const uint32_t view = LoadGuestU32(base, results + 4);
  const uint32_t rows = view ? LoadGuestU32(base, view + 12) : 0;
  if (!rows) return;
  // The row's name is the account name as the Game Room shows it.
  const auto lower = [](std::string text) {
    for (char& c : text) c = char(std::tolower(static_cast<unsigned char>(c)));
    return text;
  };
  const char* raw = reinterpret_cast<const char*>(GuestPtr(base, rows + 48 * index + 0x18));
  std::string name;
  for (int c = 0; c < 15 && raw[c]; ++c) name += raw[c];
  name = lower(name);
  const auto status = tb2::openjam::Get();
  const tb2::openjam::Card* card = nullptr;
  for (const auto& entry : status.cards) {
    const std::string full = lower(entry.name);
    // From the table the row carries the account name (up to 15 characters).
    if (tb2::openjam::GameName(full) == name || full.substr(0, 15) == name) {
      card = &entry;
      break;
    }
    // The other player got a suffix if both names started the same.
    if (tb2::openjam::GameName(full, tb2::openjam::GameName(full)) == name) card = &entry;
  }
  if (!card) {
    REXLOG_INFO("Online: no stat card data for '{}'", name);
    return;
  }
  // Row offsets of the boxes on screen (column in the comment). Completed leaves
  // out the games quit or dropped; exhibition is all we play.
  const std::pair<uint32_t, unsigned> boxes[] = {
      {276, card->wins},    {284, card->losses},    // 18, 19: header
      {148, card->games},   {156, card->games - std::min(card->games, card->unfinished)},  // 14, 17
      {60, card->wins},     {68, card->losses},     // 6, 7: exhibition
      {196, card->runs},    {204, card->against},   // 16, 15: per game on screen
      {212, card->homeruns},                        // rating
      {84, card->skill},    {220, card->grand_slams},  // 9, 13
      {244, card->blasts},  {252, card->heats},        // 10, 11
      {260, card->slams},   {228, card->big_play}};    // 8, 12: total, shown per game
  for (const auto& [at, value] : boxes) StoreGuestU32(base, row + at, value);
  REXLOG_INFO("Online: stat card for '{}': {} games, {}-{}", name, card->games, card->wins,
              card->losses);
}

// The abandon rule (the server's): a match is on from the game's first stats
// write (games played + 1) until the final score. If the session closes in
// between, we tell the server who left: a connection message means it wasn't us.
namespace {
enum class Play { kNone, kOn, kDone };
std::atomic<Play> g_play{Play::kNone};
std::atomic<uint32_t> g_link_message{0};  // 80014 lost, 80031 the other left
void PlayStarted() {
  Play none = Play::kNone;
  if (!g_play.compare_exchange_strong(none, Play::kOn)) return;
  g_link_message = 0;
  REXLOG_INFO("Online: match under way");
  tb2::openjam::Send("tb2_inicio", "");
}
void SessionClosed() {
  if (g_play.exchange(Play::kNone) != Play::kOn) return;
  // The message comes a few seconds after the session closes.
  std::thread([] {
    std::this_thread::sleep_for(std::chrono::seconds(6));
    const uint32_t id = g_link_message.load();
    const char* how = id == 80031 ? "left" : id == 80014 ? "lost" : "quit";
    REXLOG_INFO("Online: match not finished ({})", how);
    tb2::openjam::Send("tb2_fin", "", how);
  }).detach();
}
}  // namespace

// XSessionWriteStats (r4 = player, r5 = views, r6 = XSESSION_VIEW_PROPERTIES):
// what the game reports about a match. Only logged for now.
extern "C" REX_FUNC(__imp__sub_823CE818);
extern "C" REX_FUNC(sub_823CE818) {
  if (Active()) {
    const uint32_t views = ctx.r6.u32;
    const uint32_t count = std::min(ctx.r5.u32, 8u);
    REXLOG_INFO("Online: stats for {:016X}: {} views", ctx.r4.u64, ctx.r5.u32);
    for (uint32_t v = 0; views && v < count; ++v) {
      const uint32_t view = views + 12 * v;
      if (g_in_match && LoadGuestU32(base, view) == 0x28) PlayStarted();
      const uint32_t n = std::min(LoadGuestU32(base, view + 4), 64u);
      const uint32_t props = LoadGuestU32(base, view + 8);
      REXLOG_INFO("Online: stats view {:08X}: {} properties", LoadGuestU32(base, view), n);
      for (uint32_t i = 0; props && i < n; ++i) {
        const uint32_t p = props + 24 * i;
        REXLOG_INFO("Online: stats   {:08X} type {} value {:08X} {:08X}", LoadGuestU32(base, p),
                    LoadGuestU32(base, p + 8) >> 24, LoadGuestU32(base, p + 16),
                    LoadGuestU32(base, p + 20));
      }
    }
  }
  [[clang::musttail]] return __imp__sub_823CE818(ctx, base);
}

// The final score screen being set up. The teams come from the game object's
// virtual call, as the screen itself gets them; runs are at team+6396.
extern "C" REX_FUNC(sub_82237040);  // a team's total of a per-match counter
extern "C" REX_FUNC(sub_82237090);  // the same, for the batting counters
extern "C" REX_FUNC(__imp__sub_82305330);
// The game's rank of a team (r3 = team+4's data) and the skill points a win is
// worth (r4 = the winner's rank, r5 = the loser's), as TEAM SETUP shows them.
extern "C" REX_FUNC(sub_82245C00);
extern "C" REX_FUNC(sub_82375998);
extern "C" REX_FUNC(sub_82305330) {
  const uint32_t root = Active() ? LoadGuestU32(base, 0x825E2574) : 0;
  if (const uint32_t game = root ? LoadGuestU32(base, root + 32) : 0) {
    const uint32_t method = LoadGuestU32(base, LoadGuestU32(base, game) + 80);
    int runs[2] = {-1, -1};
    bool local[2] = {false, false};  // a pad of this machine plays team i
    std::string batting[2];          // "|Name:AB:H:R:RBI:HR:SO" per team
    std::string extras[2];           // ";grandslams;blasts;heats;slams;bigplay" per team
    uint32_t ranks[2] = {0, 0};
    for (int i = 0; i < 2; ++i) {
      tb2::CallFrame frame(ctx);
      [&](PPCContext& ctx) {
        ctx.r3.u64 = game;
        ctx.r4.u64 = i;
        REX_CALL_INDIRECT_FUNC(method);
        if (const uint32_t team = ctx.r3.u32)
          runs[i] = int16_t(*GuestPtr(base, team + 6396) << 8 | *GuestPtr(base, team + 6397));
        else
          return;
        // The team's 18 per-match player records (304 bytes from team+848):
        // player at +0, batting counters from +52, pitching from +72 (bit
        // fields, still unnamed: logged raw to match against the screen).
        const uint32_t team = ctx.r3.u32;
        ctx.r3.u64 = LoadGuestU32(base, team + 4);
        sub_82245C00(ctx, base);
        ranks[i] = ctx.r3.u32;
        // The STAT CARD's other totals, added up by the game's own functions.
        const std::pair<void (*)(PPCContext&, uint8_t*), uint32_t> totals[] = {
            {sub_82237090, 6},    // grand slams
            {sub_82237040, 4},    // big blasts
            {sub_82237040, 2},    // big heats
            {sub_82237040, 12},   // big slams
            {sub_82237040, 14}};  // big play points
        for (const auto& [total, counter] : totals) {
          ctx.r3.u64 = team;
          ctx.r4.u64 = counter;
          total(ctx, base);
          extras[i] += ';' + std::to_string(ctx.r3.u32);
        }
        REXLOG_INFO("Online: team {} totals (gs;blasts;heats;slams;bigplay) {}", i, extras[i]);
        // The pads that play this team: the set at team+12088 has their count
        // at +28 and one every 8 bytes from +32. 0-7 are this machine's pads,
        // 8-15 the other player's (from the code; to be confirmed in a match).
        if (const uint32_t set = LoadGuestU32(base, team + 12088)) {
          const uint32_t count = LoadGuestU32(base, set + 28);
          std::string pads;
          for (uint32_t k = 0; k < count && k < 9; ++k) {
            const uint32_t pad = LoadGuestU32(base, set + 32 + 8 * k);
            if (pad < 8) local[i] = true;
            pads += ' ' + std::to_string(int32_t(pad));
          }
          REXLOG_INFO("Online: team {} pads ({}):{}", i, count, pads);
        }
        for (uint32_t n = 0; n < 18; ++n) {
          const uint32_t record = team + 848 + 304 * n;
          const uint32_t player = LoadGuestU32(base, record);
          if (!player) continue;
          std::string hex, info;
          for (uint32_t o = 52; o < 88; o += 4) {
            char w[10];
            std::snprintf(w, sizeof(w), " %08X", unsigned(LoadGuestU32(base, record + o)));
            hex += w;
          }
          for (uint32_t o = 0; o < 64; o += 4) {
            char w[10];
            std::snprintf(w, sizeof(w), " %08X", unsigned(LoadGuestU32(base, player + o)));
            info += w;
          }
          REXLOG_INFO("Online: box {} {}:{} | player{}", i, n, hex, info);
          // As the game's own getters read them.
          const uint32_t counts = LoadGuestU32(base, record + 60);
          const uint32_t ab = counts >> 22;
          if (!ab) continue;
          std::string name;  // first name at +16, last at +32
          for (const uint32_t at : {16u, 32u}) {
            const char* part = reinterpret_cast<const char*>(GuestPtr(base, player + at));
            if (!name.empty()) name += ' ';
            for (size_t c = 0; c < 15 && part[c] >= 32 && part[c] < 127; ++c)
              if (part[c] != '|' && part[c] != ':') name += part[c];
          }
          batting[i] += '|' + name + ':' + std::to_string(ab) + ':' +
                     std::to_string((counts >> 12) & 0x3FF) + ':' +
                     std::to_string((LoadGuestU32(base, record + 52) >> 6) & 0x1FF) + ':' +
                     std::to_string((counts & 0xFFF) >> 2) + ':' +
                     std::to_string((LoadGuestU32(base, record + 52) >> 15) & 0x1FF) + ':' +
                     std::to_string((LoadGuestU32(base, record + 64) >> 7) & 0x1FF);
        }
      }(frame.ctx);
    }
    // Last of each team's extras: what winning this match is worth to it.
    for (int i = 0; i < 2; ++i) {
      if (extras[i].empty()) continue;
      tb2::CallFrame frame(ctx);
      frame.ctx.r4.u64 = ranks[i];
      frame.ctx.r5.u64 = ranks[1 - i];
      sub_82375998(frame.ctx, base);
      extras[i] += ';' + std::to_string(frame.ctx.r3.u32);
      REXLOG_INFO("Online: team {} rank {}, skill points for winning {}", i, ranks[i], frame.ctx.r3.u32);
    }
    // Only one of the two teams must be ours; otherwise nothing is saved.
    const int own = local[0] == local[1] ? -1 : local[1] ? 1 : 0;
    REXLOG_INFO("Online: final score {} - {} (teams 0, 1; ours is {}, we are {})", runs[0],
                runs[1], own, CurrentRole() == Role::kHost ? "host" : "guest");
    if (runs[0] >= 0 && runs[1] >= 0) g_play = Play::kDone;
    if (g_in_match) g_show_results = true;
    if (g_in_match && own >= 0 && runs[0] >= 0 && runs[1] >= 0) {
      tb2::openjam::Send("tb2_resultado", "",
                         std::to_string(runs[own]) + ';' + std::to_string(runs[1 - own]) +
                             extras[own] + batting[own]);
    }
  }
  [[clang::musttail]] return __imp__sub_82305330(ctx, base);
}

// The online manager's per-frame update.
// The Game Room's player list (sub_823EC6A8 below fills it).
extern "C" REX_FUNC(sub_823F4118);
namespace {
uint32_t g_friends_service, g_friends_user;
std::string g_friends_shown;
std::string FriendsKey(const tb2::openjam::Status& status) {
  std::string key;
  for (const auto& f : status.friends) key += f.name + (f.online ? '+' : '-') + f.state + ';';
  for (const auto& p : status.players) key += p.name + '*' + p.state + ';';
  return key;
}
void InviteRow(std::string_view row_name) {
  const std::string_view name = row_name.substr(0, row_name.find('\0'));
  const auto lower = [](std::string_view s) {
    std::string out(s);
    for (char& c : out) c = char(std::tolower(static_cast<unsigned char>(c)));
    return out;
  };
  for (const auto& f : tb2::openjam::Get().friends) {
    if (lower(f.name.substr(0, 15)) != lower(name)) continue;
    if (!f.online) return tb2::SocialNotice(f.name + " is offline");
    tb2::openjam::Send("invitar", f.name);
    REXLOG_INFO("Online: invited {} from the player list", f.name);
    return;  // the notice comes with the server's answer
  }
  REXLOG_WARN("Online: no friend called '{}' in the list", name);
  tb2::SocialNotice(std::string(name) + " is not your friend yet");
}
void RefreshFriends(PPCContext& ctx, uint8_t* base) {
  if (!g_friends_service) return;
  const PPCContext saved = ctx;
  ctx.r3.u64 = g_friends_service;
  ctx.r4.u64 = g_friends_user;
  sub_823F4118(ctx, base);
  ctx = saved;
}
}  // namespace

extern "C" REX_FUNC(__imp__sub_82289560);
extern "C" REX_FUNC(sub_82289560) {
  if (!Active()) {
    [[clang::musttail]] return __imp__sub_82289560(ctx, base);
  }
  // The Game Room's lookups use the Live user's account; the real sign-in
  // sets the index, ours doesn't. User 0 while a session exists or in the lobby,
  // 4 after (the search sets 4 itself: with 0 it crashed the second time).
  static bool set_user = false;
  const bool session = LoadGuestU32(base, kSession) != 0;
  const uint32_t user = LoadGuestU32(base, kLiveUser);
  const bool want = session || g_in_lobby;
  if (want && user == 4) {
    StoreGuestU32(base, kLiveUser, 0);
    set_user = true;
  } else if (!want && set_user && user == 0) {
    StoreGuestU32(base, kLiveUser, 4);
    set_user = false;
  }
  __imp__sub_82289560(ctx, base);
  // OpenJam friends see the game while the host's Game Room waits for them.
  const bool room = LoadGuestU32(base, kSession) != 0;
  static bool had_room = false;
  if (room != had_room) {
    REXLOG_INFO("Online: session {} (match {})", room ? "open" : "closed", g_in_match);
    had_room = room;
    g_in_lobby = false;  // in a room, or back from one
  }
  if (!room) {
    SessionClosed();
    g_in_match = false;
    g_link_up = false;
  }
  tb2::openjam::SetRoomOpen(room && !g_in_match && CurrentRole() == Role::kHost);
  tb2::openjam::SetPlaying(!room ? "" : g_in_match ? "partida" : "sala");
  // Friends coming and going (checked now and then, out of matches), and once
  // after a search: the lobby's panel is empty otherwise.
  static unsigned frames;
  const bool refill = g_friends_refill != std::chrono::steady_clock::time_point{} &&
                      std::chrono::steady_clock::now() >= g_friends_refill;
  if (!g_in_match && g_friends_service &&
      (refill || (++frames % 120 == 0 &&
                  FriendsKey(tb2::openjam::Get()) != g_friends_shown))) {
    if (refill) REXLOG_INFO("Online: filling the friends panel again");
    g_friends_refill = {};
    RefreshFriends(ctx, base);
  }
  // The stats manager's update (vtable+0x28) while a request is pending.
  if (const uint32_t m = g_stats_mgr) {
    if (*GuestPtr(base, m + 0x104) || *GuestPtr(base, m + 0x105) || *GuestPtr(base, m + 0x106)) {
      tb2::CallFrame frame(ctx);
      frame.ctx.r3.u64 = m;
      sub_823FB6A0(frame.ctx, base);
    } else {
      g_stats_mgr = 0;
    }
  }
  if (g_return_to_menu_pending && (!g_show_results || ResultsRead())) {
    g_return_to_menu_pending = false;
    g_show_results = false;
    REXLOG_INFO("Online: left the Game Room, back to the menu");
    tb2::CallFrame frame(ctx);
    frame.ctx.r3.u64 = ctx.r3.u64;  // as in the fork (tested): r3 after the update
    __imp__sub_82289278(frame.ctx, base);
  }
}

// Dialog dismissed: the end of the leave handling (event 0x26). The game
// never pops the Game Room by itself with our account: queue its own
// return-to-menu call (sub_82289278).
extern "C" REX_FUNC(__imp__sub_824B0128);
extern "C" REX_FUNC(sub_824B0128) {
  if (Active() && ctx.r3.u32 == 0xDFC52393 && uint32_t(ctx.lr) == 0x822A4924) {
    REXLOG_INFO("Online: leave dialog dismissed (match {})", g_in_match);
    g_return_to_menu_pending = true;
  }
  [[clang::musttail]] return __imp__sub_824B0128(ctx, base);
}

// --- Game Room buttons that need Live data (all crashed: null player record) -

// X: "view player".
extern "C" REX_FUNC(__imp__sub_8230E458);
extern "C" REX_FUNC(sub_8230E458) {
  if (Active()) return;
  [[clang::musttail]] return __imp__sub_8230E458(ctx, base);
}
// Right stick: gamer card.
extern "C" REX_FUNC(__imp__sub_8230E0F8);
extern "C" REX_FUNC(sub_8230E0F8) {
  if (Active()) {
    ctx.r3.u64 = 1;
    return;
  }
  [[clang::musttail]] return __imp__sub_8230E0F8(ctx, base);
}
// --- Game Room player list: the OpenJam friends as the game's Live friends ------
//
// sub_823EC6A8 (the friends service) asks Live for a user's friends, which the
// SDK has none of. Right after it we fill the game's own buffer with
// X_ONLINE_FRIEND entries and let the game make the rows (sub_823EC780, which
// also drops the request).
extern "C" REX_FUNC(sub_823EC780);
extern "C" REX_FUNC(__imp__sub_823EC6A8);
extern "C" REX_FUNC(sub_823EC6A8) {
  const uint32_t service = ctx.r3.u32, user = ctx.r4.u32;
  __imp__sub_823EC6A8(ctx, base);
  if (!Active() || user >= 4) return;
  const uint32_t slot = service + 44 * user;
  const uint32_t buffer = LoadGuestU32(base, slot + 48);
  if (!buffer) return;
  tb2::openjam::Status status = tb2::openjam::Get();
  // What was shown, as RefreshFriends' check compares it: before reordering, or
  // an offline friend ahead of an online one refills the panel every 2 s.
  const std::string key = FriendsKey(status);
  std::stable_partition(status.friends.begin(), status.friends.end(),
                        [](const tb2::openjam::Friend& f) { return f.online; });
  // Online: everyone connected with this game, then any other friend connected.
  // Friends List: all the friends and nobody else.
  if (g_friends_tab == 0) {
    std::erase_if(status.friends, [&](const tb2::openjam::Friend& f) {
      return !f.online || std::any_of(status.players.begin(), status.players.end(),
                                      [&](const auto& p) { return p.name == f.name; });
    });
    status.friends.insert(status.friends.begin(), status.players.begin(), status.players.end());
  }
  const uint32_t count = uint32_t(std::min<size_t>(status.friends.size(), 100));
  std::memset(GuestPtr(base, buffer), 0, 100 * 0xC4);
  for (uint32_t i = 0; i < count; ++i) {
    const tb2::openjam::Friend& f = status.friends[i];
    const uint32_t entry = buffer + i * 0xC4;
    char tag[16] = {};
    std::memcpy(tag, f.name.data(), std::min(f.name.size(), sizeof(tag) - 1));
    StoreGuestU64(base, entry, XuidFromName(tag));
    std::memcpy(GuestPtr(base, entry + 8), tag, sizeof(tag));
    // XONLINE_FRIENDSTATE_FLAG_ONLINE and _PLAYING.
    StoreGuestU32(base, entry + 24, !f.online ? 0u : f.state.empty() ? 1u : 3u);
  }
  StoreGuestU32(base, slot + 44, count);
  REXLOG_INFO("Online: {} OpenJam friends in user {}'s list", count, user);
  const PPCContext saved = ctx;
  ctx.r3.u64 = service;
  ctx.r4.u64 = user;
  sub_823EC780(ctx, base);
  ctx = saved;
  g_friends_service = service;
  g_friends_user = user;
  g_friends_shown = key;
}

// A on a friend: the game opens a dialog of Xbox actions, which don't exist
// here. We send our invitation to play instead (event 17 is A, sub_82333EE0 the
// selected row; its name is at +16).
extern "C" REX_FUNC(sub_82333EE0);
extern "C" REX_FUNC(__imp__sub_82357030);
extern "C" REX_FUNC(sub_82357030) {
  if (!Active() || ctx.r4.u32 != 17) {
    [[clang::musttail]] return __imp__sub_82357030(ctx, base);
  }
  const PPCContext saved = ctx;
  sub_82333EE0(ctx, base);
  const uint32_t row = ctx.r3.u32;
  ctx = saved;
  if (row) InviteRow(std::string_view(reinterpret_cast<const char*>(GuestPtr(base, row + 16)), 15));
  ctx.r3.u64 = 1;
}

// The panel's tab (r3: 0 online, 1 friends). "Online" was 2K's server: the game
// keeps reading the friends source, and the fill above (sub_823EC6A8) leaves only
// the connected friends on that tab.
extern "C" REX_FUNC(__imp__sub_8227C208);
extern "C" REX_FUNC(sub_8227C208) {
  if (Active()) {
    g_friends_tab = ctx.r3.u32;
    ctx.r3.u64 = 1;
  }
  [[clang::musttail]] return __imp__sub_8227C208(ctx, base);
}

// Y: refresh. The game's asks 2K's dead server and crashes; ours asks for the
// friends again.
extern "C" REX_FUNC(__imp__sub_8230E048);
extern "C" REX_FUNC(sub_8230E048) {
  if (!Active()) {
    [[clang::musttail]] return __imp__sub_8230E048(ctx, base);
  }
  RefreshFriends(ctx, base);
  ctx.r3.u64 = 1;
}

// Slot picture: no gamer pictures; the fetch left a white square. Keep "?".
extern "C" REX_FUNC(__imp__sub_8230E510);
extern "C" REX_FUNC(sub_8230E510) {
  if (Active()) {
    ctx.r3.u64 = 0;
    return;
  }
  [[clang::musttail]] return __imp__sub_8230E510(ctx, base);
}

// Online, the game takes a left / right in the stadium screen only every 180
// ticks (3 s; the count is at +52 of its handler, r3; r4 = message), and drops
// the ones before. Down to 12 ticks. Both machines need it: the lockstep link
// runs the same menu on each.
extern "C" REX_FUNC(__imp__sub_8230FE98);
extern "C" REX_FUNC(sub_8230FE98) {
  const uint32_t handler = ctx.r3.u32, message = ctx.r4.u32;
  if (Active() && handler && (message == 43 || message == 44)) {
    const uint32_t ticks = LoadGuestU32(base, handler + 52);
    if (ticks >= 12 && ticks < 180) StoreGuestU32(base, handler + 52, 180);
  }
  [[clang::musttail]] return __imp__sub_8230FE98(ctx, base);
}

// The friends panel being set up (entering it, LT/RT between its tabs) empties
// its rows, and the game doesn't ask for the friends again: we do, just after.
extern "C" REX_FUNC(__imp__sub_822DB6E0);
extern "C" REX_FUNC(sub_822DB6E0) {
  __imp__sub_822DB6E0(ctx, base);
  if (Active())
    g_friends_refill = std::chrono::steady_clock::now() + std::chrono::milliseconds(250);
}

// --- Transport -------------------------------------------------------------------

// Connect (sockaddr builder; r4 = address, r5 = port): the joiner's Game
// Room connection goes to the host on our port.
extern "C" REX_FUNC(__imp__sub_82420E38);
extern "C" REX_FUNC(sub_82420E38) {
  if (CurrentRole() == Role::kJoin) {
    ctx.r4.u64 = tb2::online::g_peer_ip.load(std::memory_order_acquire);
    ctx.r5.u64 = tb2::online::kSessionPort;
    if (const uint16_t local = tb2::relay::JoinPort()) {  // relay.cpp finds the way
      ctx.r4.u64 = 0x7F000001;
      ctx.r5.u64 = local;
    }
  }
  [[clang::musttail]] return __imp__sub_82420E38(ctx, base);
}

// Bind + listen: the game session's port 1000 needs root on Linux; listen on
// ours. (The Live session layer's own listeners are left alone.)
extern "C" REX_FUNC(__imp__sub_82420F20);
extern "C" REX_FUNC(sub_82420F20) {
  if (Active() && ctx.r4.u16 == kGameSessionPort) {
    ctx.r4.u64 = tb2::online::kSessionPort;
    // Only the host listens. Create Game after a search that found a friend
    // (now gone, or passed over) is still hosting: friends must see it.
    if (CurrentRole() != Role::kHost) {
      tb2::openjam::SetJoining(std::string());
      tb2::online::g_role.store(Role::kHost, std::memory_order_release);
      REXLOG_INFO("Online: created a Game Room, hosting");
      tb2::relay::StopJoining();
    }
    tb2::relay::WatchHosting();
  }
  [[clang::musttail]] return __imp__sub_82420F20(ctx, base);
}

// Per-tick socket pump. Joiner: receiving opcode 5 would arm session+0x58 = 2,
// but its handler also joins a real Live XSession (crashes on the SDK's
// stand-in). Arm it directly once our participant table is sent (+0x58 ==
// 1), so the host's opcode 10 starts the match.
extern "C" REX_FUNC(__imp__sub_82420CB8);
extern "C" REX_FUNC(sub_82420CB8) {
  __imp__sub_82420CB8(ctx, base);
  if (!Active()) return;
  const uint32_t session = LoadGuestU32(base, kSession);
  const uint32_t transport = session ? LoadGuestU32(base, session + 0x60) : 0;
  if (session && transport && LoadGuestU32(base, session + 0x5C) == 2 &&
      LoadGuestU32(base, session + 0x58) == 1)
    StoreGuestU32(base, session + 0x58, 2);
}

// Wire packet dispatcher. An empty type 10 (host accept, payload 0) made the
// joiner parse a participant table from uninitialised stack: skip that parse.
extern "C" REX_FUNC(__imp__sub_823F3878);
extern "C" REX_FUNC(sub_823F3878) {
  if (g_skip_empty_table) {
    g_skip_empty_table = false;
    return;
  }
  [[clang::musttail]] return __imp__sub_823F3878(ctx, base);
}
extern "C" REX_FUNC(__imp__sub_823F7AA0);
extern "C" REX_FUNC(sub_823F7AA0) {
  if (Active()) {
    const uint32_t obj = ctx.r4.u32;
    const uint32_t data = obj ? LoadGuestU32(base, obj) : 0;
    g_skip_empty_table = data && LoadGuestU32(base, data) == 10 && *GuestPtr(base, data + 4) == 0;
  }
  __imp__sub_823F7AA0(ctx, base);
  g_skip_empty_table = false;
}

// The game's connect() wrapper (r4 = sockaddr_in, network byte order). With
// both players on one IP the lockstep link binds UDP 1795 (host) / 1796
// (joiner) but each side connects to its own port, i.e. to itself: when the
// target is this machine, connect to the other one. Two machines both use
// 1795 and are left alone.
extern "C" REX_FUNC(__imp__sub_823CDD10);
extern "C" REX_FUNC(sub_823CDD10) {
  TB2_TRACE_HOOKED(0x823CDD10);
  if (Active() && ctx.r4.u32) {
    uint8_t* p = GuestPtr(base, ctx.r4.u32 + 2);  // sin_port
    const uint16_t port = uint16_t(p[0] << 8 | p[1]);
    const uint32_t ip = LoadGuestU32(base, ctx.r4.u32 + 4);
    if (port == 1795 || port == 1796) {
      if (!g_in_match) {
        REXLOG_INFO("Online: match link started, port {}", port);
        g_play = Play::kNone;
      }
      g_in_match = true;
      g_link_up = true;
      tb2::openjam::SetRoomOpen(false);
      tb2::openjam::SetPlaying("partida");
    }
    uint32_t to_ip = ip;
    uint16_t to_port = port;
    const bool relayed =
        (port == 1795 || port == 1796) && tb2::relay::RouteLink(to_ip, to_port);
    if (relayed) {
      p[0] = uint8_t(to_port >> 8);
      p[1] = uint8_t(to_port);
      StoreGuestU32(base, ctx.r4.u32 + 4, to_ip);
      REXLOG_INFO("Online: lockstep link through the relay");
    } else if (to_ip != ip) {
      StoreGuestU32(base, ctx.r4.u32 + 4, to_ip);
    }
    if (!relayed && (port == 1795 || port == 1796) && (port == 1796 || IsOwnIp(to_ip))) {
      const uint16_t to = port == 1795 ? 1796 : 1795;
      p[0] = uint8_t(to >> 8);
      p[1] = uint8_t(to);
      REXLOG_INFO("Online: lockstep link on one machine, port {} -> {}", port, to);
    }
  }
  [[clang::musttail]] return __imp__sub_823CDD10(ctx, base);
}


namespace tb2::online {

bool MatchLinkUp() { return g_link_up.load(std::memory_order_relaxed); }

void LinkMessage(uint32_t id) {
  if (id == 80014 || id == 80031) g_link_message = id;
}

bool SignIn(PPCContext& ctx, uint8_t* base) {
  auto accounts = [&] {
    const uint32_t list = LoadGuestU32(base, kAccountList);
    return list ? LoadGuestU32(base, list + 8) : 0;
  };
  // The sign-in processor, as the main loop runs it (our hook injects the
  // account on the first call, builds it on a later one).
  for (int i = 0; i < 8 && !accounts(); ++i) {
    tb2::CallFrame frame(ctx);
    sub_823F5F88(frame.ctx, base);
  }
  const bool ok = accounts() != 0;
  REXLOG_INFO("Online: {} before the online menu", ok ? "signed in" : "not signed in yet");
  return ok;
}

}  // namespace tb2::online
