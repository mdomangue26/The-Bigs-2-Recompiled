// thebigs2 - OpenJam accounts and friends (see openjam.h).

#include "openjam.h"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <netdb.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#endif

#include <atomic>
#include <chrono>
#include <cstdint>
#include <random>
#include <condition_variable>
#include <deque>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <mutex>
#include <system_error>
#include <thread>
#include <utility>

namespace tb2::openjam {
namespace {

constexpr const char* kEdition = "The Bigs 2";
std::atomic<int> g_picture{0};  // our chosen player picture

struct Job {
  std::string action, who, text;
};

// A final score the server hasn't answered for yet. It is kept on disk and sent
// until it does, even after a restart; the server ignores one it already has.
struct Result {
  std::string user, text;
  int64_t at = 0;  // when the match ended (seconds since 1970)
  std::chrono::steady_clock::time_point next{};
  int tries = 0;
};
constexpr int64_t kResultLife = 3 * 86400;  // the server remembers them for 30 days

struct Shared {
  std::mutex lock;
  std::condition_variable wake;
  std::filesystem::path ini;
  std::string local_address;
  Account account;
  Status status;
  std::string token;
  std::string device;  // tells this machine apart (openjam_device.txt beside the ini)
  bool take = false;   // the next sign-in takes the account from another device
  unsigned generation = 0;  // changes with the account: drops late replies
  bool want_sign_in = false;
  bool save_on_success = false;
  bool watching = false;
  bool kick = false;
  bool started = false;
  bool fast = false;
  std::deque<Job> queue;
  std::vector<Result> results;
  std::vector<std::pair<std::string, std::string>> direct;
  std::vector<std::string> answers;  // to show the player
  std::string playing, joining, invited;
};

// Never destroyed: the network thread outlives the end of main.
Shared& S() {
  static Shared* shared = new Shared;
  return *shared;
}

std::atomic<bool> g_room_open{false};

std::string Lower(std::string s) {
  for (char& c : s) c = c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
  return s;
}

std::string Trim(const std::string& s) {
  const char* ws = " \t\r\n\"'";
  const auto b = s.find_first_not_of(ws);
  if (b == std::string::npos) return {};
  return s.substr(b, s.find_last_not_of(ws) - b + 1);
}

Account Load(const std::filesystem::path& path) {
  Account a;
  std::ifstream ini(path);
  for (std::string line; std::getline(ini, line);) {
    const auto eq = line.find('=');
    if (eq == std::string::npos || line[0] == '#' || line[0] == ';') continue;
    const std::string k = Trim(line.substr(0, eq));
    // The password keeps its spaces and quotes.
    std::string v = line.substr(eq + 1);
    if (!v.empty() && v.back() == '\r') v.pop_back();
    if (k == "server") a.server = Trim(v);
    else if (k == "port") a.port = std::atoi(v.c_str());
    else if (k == "user" || k == "usuario") a.user = Trim(v);  // "usuario"/"clave": old files
    else if (k == "password" || k == "clave") a.password = v;
    else if (k == "join") a.join = Trim(v);
  }
  if (a.port <= 0 || a.port > 65535) a.port = 36000;
  return a;
}

void Save(const std::filesystem::path& path, const Account& a) {
  std::error_code ec;
  std::filesystem::create_directories(path.parent_path(), ec);
  std::ofstream ini(path, std::ios::trunc);
  ini << "server=" << a.server << "\nport=" << a.port << "\nuser=" << a.user
      << "\npassword=" << a.password << "\njoin=" << a.join << "\n";
}

std::filesystem::path ResultsPath(const std::filesystem::path& ini) {
  return ini.parent_path() / "tb2_results.txt";
}

// "user<TAB>time<TAB>text" lines. The caller holds the lock.
void SaveResults(const Shared& s) {
  const auto path = ResultsPath(s.ini);
  auto temp = path;
  temp += ".tmp";
  {
    std::ofstream file(temp, std::ios::trunc);
    for (const Result& r : s.results) file << r.user << '\t' << r.at << '\t' << r.text << '\n';
    if (!file) return;
  }
  std::error_code ec;
  std::filesystem::rename(temp, path, ec);
}

void LoadResults(Shared& s) {
  s.results.clear();
  std::ifstream file(ResultsPath(s.ini));
  const int64_t now = std::time(nullptr);
  for (std::string line; std::getline(file, line);) {
    const auto a = line.find('\t');
    const auto b = a == std::string::npos ? a : line.find('\t', a + 1);
    if (b == std::string::npos) continue;
    Result r;
    r.user = line.substr(0, a);
    r.at = std::atoll(line.c_str() + a + 1);
    r.text = line.substr(b + 1);
    if (now - r.at < kResultLife && !r.text.empty()) s.results.push_back(std::move(r));
  }
}

// POST /amigos. Returns the HTTP status (0 if the server can't be reached).
int Post(const Account& account, const std::string& body, std::string* out) {
  out->clear();
  addrinfo hints{};
  hints.ai_family = AF_INET;
  hints.ai_socktype = SOCK_STREAM;
  addrinfo* res = nullptr;
  if (getaddrinfo(account.server.c_str(), std::to_string(account.port).c_str(), &hints, &res) != 0 ||
      !res)
    return 0;
  const auto s = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
#ifdef _WIN32
  if (s == INVALID_SOCKET) {
    freeaddrinfo(res);
    return 0;
  }
  const DWORD timeout = 5000;
  const int send_flags = 0;
  auto close_socket = [&] { closesocket(s); };
#else
  if (s < 0) {
    freeaddrinfo(res);
    return 0;
  }
  timeval timeout{};
  timeout.tv_sec = 5;
  const int send_flags = MSG_NOSIGNAL;
  auto close_socket = [&] { close(s); };
#endif
  setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
  setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
  const bool connected = connect(s, res->ai_addr, static_cast<int>(res->ai_addrlen)) == 0;
  freeaddrinfo(res);
  if (!connected) {
    close_socket();
    return 0;
  }
  const std::string request = "POST /amigos HTTP/1.1\r\nHost: " + account.server +
                              "\r\nConnection: close\r\nContent-Type: application/json\r\n"
                              "Content-Length: " +
                              std::to_string(body.size()) + "\r\n\r\n" + body;
  for (size_t sent = 0; sent < request.size();) {
    const auto n = send(s, request.data() + sent, static_cast<int>(request.size() - sent), send_flags);
    if (n <= 0) {
      close_socket();
      return 0;
    }
    sent += static_cast<size_t>(n);
  }
  std::string raw;
  char buffer[4096];
  for (;;) {
    const auto n = recv(s, buffer, sizeof(buffer), 0);
    if (n <= 0 || raw.size() > (1u << 18)) break;
    raw.append(buffer, static_cast<size_t>(n));
  }
  close_socket();
  if (raw.compare(0, 5, "HTTP/") != 0) return 0;
  const auto space = raw.find(' ');
  if (const auto end = raw.find("\r\n\r\n"); end != std::string::npos) *out = raw.substr(end + 4);
  return space == std::string::npos ? 0 : std::atoi(raw.c_str() + space + 1);
}

std::string Quote(const std::string& s) {
  std::string out = "\"";
  for (char c : s) {
    if (c == '"' || c == '\\') out += '\\';
    out += static_cast<unsigned char>(c) < 0x20 ? ' ' : c;
  }
  return out + "\"";
}

// "letter<TAB>field<TAB>field" lines.
std::vector<std::vector<std::string>> Lines(const std::string& text) {
  std::vector<std::vector<std::string>> lines;
  std::vector<std::string> line(1);
  for (char c : text) {
    if (c == '\n') {
      lines.push_back(std::move(line));
      line.assign(1, {});
    } else if (c == '\t') {
      line.emplace_back();
    } else if (c != '\r') {
      line.back() += c;
    }
  }
  return lines;
}

// The same id every run. Never copy openjam_device.txt to another machine.
std::string DeviceId(const std::filesystem::path& ini) {
  const std::filesystem::path file = ini.parent_path() / "openjam_device.txt";
  std::string id;
  if (std::ifstream in(file); in) std::getline(in, id);
  id = Trim(id);
  if (id.size() == 16 && id.find_first_not_of("0123456789abcdef") == std::string::npos) return id;
  const auto seed = static_cast<uint64_t>(std::chrono::system_clock::now().time_since_epoch().count()) ^
                    static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count()) << 20 ^
                    reinterpret_cast<uintptr_t>(&id);
  std::mt19937_64 random(seed);
  char made[17];
  std::snprintf(made, sizeof(made), "%016llx", static_cast<unsigned long long>(random()));
  std::ofstream(file, std::ios::trunc) << made << "\n";
  return made;
}

// Another device has the account: stop, until the player decides. The caller holds the lock.
void Elsewhere(Shared& s, bool in_match) {
  s.token.clear();
  s.queue.clear();
  s.want_sign_in = false;
  s.take = false;
  s.status = {};
  s.status.elsewhere = true;
  s.status.elsewhere_in_match = in_match;
  s.status.error = "This account is in use on another device.";
}

// A list reply into the status. The caller holds the lock.
void Apply(Shared& s, const std::string& reply) {
  Status& old = s.status;
  Status fresh;
  fresh.state = old.state;
  fresh.name = old.name;
  fresh.loaded = true;
  fresh.message = old.message;
  fresh.message_seq = old.message_seq;
  std::vector<ChatLine> news;
  unsigned cs = 0;
  auto number = [](const std::string& t) {
    return static_cast<unsigned>(std::strtoul(t.c_str(), nullptr, 10));
  };
  for (const auto& f : Lines(reply)) {
    if (f.size() < 2) continue;
    const std::string& k = f[0];
    if (k == "A" && f.size() > 2) {
      fresh.friends.push_back(
          {f[1], f[2] == "1", f.size() > 3 ? f[3] : std::string(), f.size() > 4 && f[4] == "1"});
    } else if (k == "F" && f.size() > 2) {
      fresh.pictures[f[1]] = static_cast<int>(number(f[2]));
    } else if (k == "O" && f.size() > 1) {
      fresh.players.push_back({f[1], true, f.size() > 2 ? f[2] : std::string()});
    } else if (k == "TS" && f.size() > 7) {
      fresh.cards.push_back({f[1], number(f[2]), number(f[3]), number(f[4]), number(f[5]),
                             number(f[6]), number(f[7])});
      if (f.size() > 13) {
        Card& card = fresh.cards.back();
        card.skill = number(f[8]);
        card.grand_slams = number(f[9]);
        card.blasts = number(f[10]);
        card.heats = number(f[11]);
        card.slams = number(f[12]);
        card.big_play = number(f[13]);
        if (f.size() > 14) card.unfinished = number(f[14]);
        if (f.size() > 15) card.streak = std::atoi(f[15].c_str());
      }
    } else if (k == "H" && f.size() > 2) {
      fresh.games.push_back({f[1], f[2]});
    } else if (k == "Q" && f.size() > 2) {
      fresh.in_room = true;
      fresh.room_leader = f[1];
      fresh.room_id = std::atoi(f[2].c_str());
      fresh.room_access_known = f.size() > 3;
      fresh.room_private = f.size() > 3 && f[3] == "1";
    } else if (k == "N" && f.size() > 3) {
      fresh.members.push_back({f[1], f[2] == "1", f[3] == "1"});
    } else if (k == "QI") {
      fresh.room_invites.push_back(f[1]);
    } else if (k == "C" && f.size() > 3) {
      news.push_back({number(f[1]), f[2], f[3]});
    } else if (k == "CS") {
      cs = number(f[1]);
    } else if (k == "B") {
      fresh.blocked.push_back(f[1]);
    } else if (k == "E" && f.size() > 2) {
      fresh.editions[f[1]] = f[2];
    } else if (k == "D" && f.size() > 2) {
      s.direct.emplace_back(f[1], f[2]);
    } else if (k == "R") {
      fresh.recent.push_back(f[1]);
    } else if (k == "S") {
      fresh.requests.push_back(f[1]);
    } else if (k == "I") {
      fresh.invites.push_back(f[1]);
    } else if (k == "IN" && f.size() > 2) {
      fresh.invite_n[f[1]] = number(f[2]);
    } else if (k == "P" && f.size() > 2) {
      fresh.mate = f[1];
      fresh.ready = f[2] == "1";
    } else if (k == "M") {
      fresh.message = f[1];
      ++fresh.message_seq;
    }
  }
  fresh.invited_mate = !fresh.mate.empty() && Lower(fresh.mate) == Lower(s.invited);
  // The chat piles up while we stay in the same room. In another room, what came was asked for
  // with the old room's sequence number: ask again from the start.
  if (fresh.in_room && old.in_room && old.room_id == fresh.room_id) {
    fresh.chat = std::move(old.chat);
    for (auto& c : news) {
      if (c.seq > old.chat_seq) fresh.chat.push_back(std::move(c));
    }
    fresh.chat_seq = old.chat_seq > cs ? old.chat_seq : cs;
    if (fresh.chat.size() > 40) fresh.chat.erase(fresh.chat.begin(), fresh.chat.end() - 40);
  } else if (fresh.in_room) {
    s.kick = true;
  }
  old = std::move(fresh);
}

void Run() {
  Shared& s = S();
  bool advertised = false;
  std::chrono::milliseconds pause{0};
  for (;;) {
    Account account;
    std::string token, local_address, playing, joining;
    Job job{"lista", "", ""};
    unsigned generation, since = 0;
    std::string device;
    bool take = false;
    {
      std::unique_lock lock(s.lock);
      s.wake.wait_for(lock, pause, [&] { return s.kick || !s.queue.empty(); });
      s.kick = false;
      pause = std::chrono::seconds(5);
      if (s.token.empty() && !s.want_sign_in) {
        s.queue.clear();
        continue;
      }
      account = s.account;
      token = s.token;
      device = s.device;
      take = s.take;
      generation = s.generation;
      local_address = s.local_address;
      playing = s.playing;
      joining = s.joining;
      if (!token.empty() && !s.queue.empty()) {
        job = std::move(s.queue.front());
        s.queue.pop_front();
      }
      // A pending result of this account goes in place of a plain list request.
      if (!token.empty() && job.action == "lista") {
        const auto now = std::chrono::steady_clock::now();
        for (const Result& r : s.results) {
          if (r.next > now || Lower(r.user) != Lower(account.user)) continue;
          const int64_t age = std::time(nullptr) - r.at;
          job = {"tb2_resultado", std::to_string(age > 0 ? age : 0), r.text};
          break;
        }
      }
      if (s.status.in_room) since = s.status.chat_seq;
    }
    std::string reply;
    if (token.empty()) {
      const int code = Post(account,
                            "{\"accion\":\"entrar\",\"usuario\":" + Quote(account.user) +
                                ",\"clave\":" + Quote(account.password) + ",\"aparato\":" + Quote(device) +
                                (take ? ",\"tomar\":\"1\"" : "") + "}",
                            &reply);
      std::lock_guard lock(s.lock);
      if (generation != s.generation) continue;
      std::string name;
      for (const auto& f : Lines(reply)) {
        if (f.size() < 2) continue;
        if (f[0] == "T") s.token = f[1];
        if (f[0] == "U") name = f[1];
      }
      if (code == 200 && !s.token.empty()) {
        s.status.state = State::kSignedIn;
        s.status.name = name.empty() ? account.user : name;
        s.take = false;
        s.status.error.clear();
        s.want_sign_in = false;
        if (s.save_on_success) Save(s.ini, account);
        s.save_on_success = false;
        s.kick = true;  // list right away
      } else if (code == 401 || code == 429) {
        // Don't retry: the server limits sign-in attempts.
        s.status.state = State::kSignedOut;
        s.status.error = code == 401 ? "Wrong user name or password."
                                     : "Too many sign-in tries. Wait a few minutes.";
        s.want_sign_in = false;
      } else if (code == 409) {
        Elsewhere(s, reply.rfind("B\t1", 0) == 0);
      } else {
        s.status.error = "Can't reach the OpenJam server.";
      }
      continue;
    }
    const bool open = g_room_open.load();
    const bool own = job.action == "lista";
    if (own) job.action = open ? "tb2_crear" : advertised ? "tb2_cerrar" : "lista";
    const int code = Post(account,
                          "{\"accion\":" + Quote(job.action) + ",\"token\":" + Quote(token) +
                              ",\"quien\":" + Quote(job.who) + ",\"texto\":" + Quote(job.text) +
                              ",\"dir\":" + Quote(local_address) + ",\"juego\":" + Quote(playing) +
                              ",\"con\":" + Quote(joining) + ",\"edicion\":" + Quote(kEdition) + ",\"foto\":" + Quote(std::to_string(g_picture)) +
                              ",\"desde\":" + std::to_string(since) + "}",
                          &reply);
    std::lock_guard lock(s.lock);
    if (job.action == "tb2_resultado") {
      bool answered = false;  // saved, or refused for good
      if (code == 200) {
        for (const auto& f : Lines(reply)) {
          if (f.size() > 1 && f[0] == "M" &&
              (f[1] == "Result saved." || f[1] == "Result not saved."))
            answered = true;
        }
      }
      for (auto it = s.results.begin(); it != s.results.end(); ++it) {
        if (it->text != job.text || Lower(it->user) != Lower(account.user)) continue;
        if (answered) {
          s.results.erase(it);
          SaveResults(s);
        } else {  // try again in 5, 10, 20, 40, then every 60 seconds
          const int wait = it->tries < 4 ? 5 << it->tries : 60;
          ++it->tries;
          it->next = std::chrono::steady_clock::now() + std::chrono::seconds(wait);
        }
        break;
      }
    }
    if (generation != s.generation) continue;
    if (job.action == "invitar") {  // say what the server answered, not what we hoped
      std::string answer;
      if (code == 200) {
        for (const auto& f : Lines(reply))
          if (f.size() > 1 && f[0] == "M") answer = f[1];
      }
      if (answer.rfind("Invitation sent", 0) == 0)
        answer = "Invited " + job.who + ": ONLINE > QUICK MATCH > SEARCH, then X to host";
      else if (answer.empty())
        answer = "The invitation to " + job.who + " could not be sent.";
      s.answers.push_back(std::move(answer));
    }
    if (code == 401) {  // the server restarted: sign in again
      s.token.clear();
      s.want_sign_in = true;
      s.kick = true;
      continue;
    }
    if (code == 410) {  // another device took the account
      Elsewhere(s, false);
      continue;
    }
    if (code != 200) {
      s.status.error = "Can't reach the OpenJam server.";
      s.status.loaded = false;
      s.status.games.clear();
      continue;
    }
    if (own) advertised = open;
    Apply(s, reply);
    pause = std::chrono::milliseconds(s.fast ? 400 : 1000);
  }
}

// Caller holds the lock.
void Begin(Shared& s, const Account& account) {
  s.account = account;
  s.token.clear();
  s.queue.clear();
  ++s.generation;
  s.status = {};
  s.status.state = State::kSigningIn;
  s.want_sign_in = true;
  s.kick = true;
  if (!s.started) {
    s.started = true;
#ifdef _WIN32
    WSADATA data;
    WSAStartup(MAKEWORD(2, 2), &data);
#endif
    std::thread(Run).detach();
  }
}

}  // namespace

void Init(std::filesystem::path ini_path) {
  Shared& s = S();
  std::lock_guard lock(s.lock);
  s.ini = std::move(ini_path);
  s.account = Load(s.ini);
  s.device = DeviceId(s.ini);
  std::error_code ec;
  if (!std::filesystem::exists(s.ini, ec)) Save(s.ini, s.account);  // empty, to fill in
  LoadResults(s);
}

void SetLocalAddress(const std::string& address) {
  Shared& s = S();
  std::lock_guard lock(s.lock);
  s.local_address = address;
}

Account Saved() {
  Shared& s = S();
  std::lock_guard lock(s.lock);
  return s.account;
}

void SignIn(const Account& account) {
  Shared& s = S();
  {
    std::lock_guard lock(s.lock);
    s.save_on_success = true;
    s.take = false;
    Begin(s, account);
  }
  s.wake.notify_all();
}

void PlayHere() {
  Shared& s = S();
  {
    std::lock_guard lock(s.lock);
    s.take = true;
    Begin(s, Account(s.account));
  }
  s.wake.notify_all();
}

void SignOut() {
  Shared& s = S();
  std::lock_guard lock(s.lock);
  s.account.password.clear();
  s.token.clear();
  ++s.generation;
  s.status = {};
  s.want_sign_in = false;
  Save(s.ini, s.account);
}

void Watch(bool open) {
  Shared& s = S();
  {
    std::lock_guard lock(s.lock);
    s.watching = open;
    if (!open) return;
    s.kick = true;
    if (s.status.state == State::kSignedOut && !s.account.server.empty() && !s.account.user.empty() &&
        !s.account.password.empty() && s.status.error.empty())
      Begin(s, s.account);
  }
  s.wake.notify_all();
}

void SetRoomOpen(bool open) {
  if (g_room_open.exchange(open) == open) return;
  Shared& s = S();
  {
    std::lock_guard lock(s.lock);
    s.kick = true;
  }
  s.wake.notify_all();
}

void SetPicture(int id) { g_picture = id > 0 ? id : 0; }

void SetPlaying(const std::string& state) {
  Shared& s = S();
  {
    std::lock_guard lock(s.lock);
    if (s.playing == state) return;
    s.playing = state;
    if (state.empty()) s.joining.clear();
    s.kick = true;
  }
  s.wake.notify_all();
}

bool Playing() {
  Shared& s = S();
  std::lock_guard lock(s.lock);
  return !s.playing.empty();
}

bool Session(std::string& server, std::string& token) {
  Shared& s = S();
  std::lock_guard lock(s.lock);
  server = s.account.server;
  token = s.token;
  return !token.empty();
}

bool HostSession(std::string& server, std::string& token) {
  Shared& s = S();
  std::lock_guard lock(s.lock);
  server = s.account.server;
  token = s.token;
  return !token.empty() && (g_room_open || (!s.playing.empty() && s.joining.empty()));
}

bool InMatch() {
  Shared& s = S();
  std::lock_guard lock(s.lock);
  return s.playing == "partida";
}

void SetJoining(const std::string& host) {
  Shared& s = S();
  std::lock_guard lock(s.lock);
  s.joining = host;
}

void Send(const std::string& action, const std::string& who, const std::string& text) {
  Shared& s = S();
  {
    std::lock_guard lock(s.lock);
    if (action == "invitar") s.invited = who;
    if (action == "aceptar" || (action == "cancelar" && Lower(who) == Lower(s.invited))) s.invited.clear();
    if (action == "tb2_resultado") {
      if (s.account.user.empty()) return;
      s.results.push_back({s.account.user, text, std::time(nullptr)});
      SaveResults(s);
      s.kick = true;
    } else if (s.queue.size() < 8) {
      s.queue.push_back({action, who, text});
    }
  }
  s.wake.notify_all();
}

std::vector<std::pair<std::string, std::string>> TakeDirect() {
  Shared& s = S();
  std::lock_guard lock(s.lock);
  return std::exchange(s.direct, {});
}

std::vector<std::string> TakeAnswers() {
  Shared& s = S();
  std::lock_guard lock(s.lock);
  return std::exchange(s.answers, {});
}

void SetFast(bool fast) {
  Shared& s = S();
  std::lock_guard lock(s.lock);
  s.fast = fast;
}

const Game* PickGame(const Status& status) {
  if (!status.mate.empty()) {
    if (status.invited_mate) return nullptr;
    for (const Game& g : status.games)
      if (g.host == status.mate) return &g;
    return nullptr;
  }
  return status.games.empty() ? nullptr : &status.games.front();
}

Status Get() {
  Shared& s = S();
  std::lock_guard lock(s.lock);
  return s.status;
}

std::string GameName(const std::string& account, const std::string& taken) {
  std::string name = account.substr(0, 8);
  if (name == taken) name = name.substr(0, 7) + (name.size() > 7 && name[7] == '2' ? "3" : "2");
  return name;
}

}  // namespace tb2::openjam
