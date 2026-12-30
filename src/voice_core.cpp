// Basic voice: 16 kHz mono, IMA ADPCM (64 kbit/s), one UDP packet every 20 ms.
// Packet: "OJV1", type, flags, sequence (LE). Type 0 = "I want voice" + account name, 2 = server reply
// (flag 1 = someone is there; then "number<TAB>name" for each), 1 = voice (predictor, index,
// 0, 160 bytes; the server sets byte 5: who is speaking). See the server's voice relay.
//
// Everything runs on its own thread: neither the game thread nor the drawing thread ever waits on network or audio.
// The microphone only opens if the server says someone is in your room or match.

#include "voice_core.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <fcntl.h>
#include <netdb.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <SDL3/SDL.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <thread>

namespace {

constexpr int kRate = 16000;
constexpr int kFrame = 320;  // 20 ms
constexpr int kHeader = 8;
constexpr int kVoiceBytes = kHeader + 4 + kFrame / 2;

constexpr int kStep[89] = {
    7,     8,     9,     10,    11,    12,    13,    14,    16,    17,    19,    21,    23,    25,    28,
    31,    34,    37,    41,    45,    50,    55,    60,    66,    73,    80,    88,    97,    107,   118,
    130,   143,   157,   173,   190,   209,   230,   253,   279,   307,   337,   371,   408,   449,   494,
    544,   598,   658,   724,   796,   876,   963,   1060,  1166,  1282,  1411,  1552,  1707,  1878,  2066,
    2272,  2499,  2749,  3024,  3327,  3660,  4026,  4428,  4871,  5358,  5894,  6484,  7132,  7845,  8630,
    9493,  10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};
constexpr int kShift[16] = {-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8};

struct Adpcm {
  int predictor = 0, index = 0;
  int Apply(int code) {
    const int step = kStep[index];
    int delta = step >> 3;
    if (code & 4) delta += step;
    if (code & 2) delta += step >> 1;
    if (code & 1) delta += step >> 2;
    predictor = std::clamp(predictor + (code & 8 ? -delta : delta), -32768, 32767);
    index = std::clamp(index + kShift[code], 0, 88);
    return predictor;
  }
  int Encode(int sample) {
    const int step = kStep[index];
    int diff = sample - predictor, code = 0;
    if (diff < 0) code = 8, diff = -diff;
    if (diff >= step) code |= 4, diff -= step;
    if (diff >= step >> 1) code |= 2, diff -= step >> 1;
    if (diff >= step >> 2) code |= 1;
    Apply(code);
    return code;
  }
};

struct Shared {
  std::mutex lock;
  Tb2VoiceStatus status;
  std::atomic<bool> active{false}, stop{false};
  std::vector<std::string> muted;  // lower case; under lock
  std::atomic<Tb2VoiceMode> mode{Tb2VoiceMode::kOn};
  std::thread thread;
};

// Never destroyed, like the friends list one.
Shared& S() {
  static Shared* shared = new Shared;
  return *shared;
}

#ifndef _WIN32  // Linux: same names as Winsock, over POSIX sockets
using SOCKET = int;
constexpr SOCKET INVALID_SOCKET = -1;
inline int closesocket(SOCKET s) { return ::close(s); }
#endif

SOCKET Connect(const Tb2VoiceOptions& options) {
  addrinfo hints{};
  hints.ai_family = AF_INET;
  hints.ai_socktype = SOCK_DGRAM;
  addrinfo* res = nullptr;
  if (getaddrinfo(options.server.c_str(), std::to_string(options.port).c_str(), &hints, &res) != 0 || !res) {
    return INVALID_SOCKET;
  }
  SOCKET s = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
  if (s != INVALID_SOCKET && connect(s, res->ai_addr, static_cast<int>(res->ai_addrlen)) != 0) {
    closesocket(s);
    s = INVALID_SOCKET;
  }
  freeaddrinfo(res);
  if (s != INVALID_SOCKET) {
#ifdef _WIN32
    u_long nonblocking = 1;
    ioctlsocket(s, FIONBIO, &nonblocking);
#else
    fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK);
#endif
  }
  return s;
}

void Header(uint8_t* p, uint8_t type, uint16_t seq) {
  std::memcpy(p, "OJV1", 4);
  p[4] = type;
  p[5] = 0;
  p[6] = static_cast<uint8_t>(seq);
  p[7] = static_cast<uint8_t>(seq >> 8);
}

// Each of the others has their own speaker and sequence number.
struct Remote {
  std::string name;
  SDL_AudioStream* speaker = nullptr;
  uint16_t last_seq = 0;
  bool have_last = false;
  std::chrono::steady_clock::time_point last_heard{};
};

std::string Lower(std::string s) {
  for (char& c : s) c = c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
  return s;
}

// List from the server's reply. Keeps the audio of those who stay and closes that of those who left.
void Roster(std::map<int, Remote>& others, const char* text, size_t size, bool peer) {
  std::map<int, Remote> next;
  const std::string list(text, size);
  for (size_t at = 0, end; (end = list.find('\n', at)) != std::string::npos; at = end + 1) {
    const std::string line = list.substr(at, end - at);
    const size_t tab = line.find('\t');
    if (tab == std::string::npos) continue;
    next[std::atoi(line.c_str())].name = line.substr(tab + 1);
  }
  if (next.empty() && peer) next[0];  // old server: only says someone is there
  for (auto& [slot, remote] : next) {
    const auto old = others.find(slot);
    if (old != others.end() && old->second.name == remote.name) {
      remote = old->second;
      old->second.speaker = nullptr;
    }
  }
  for (auto& [slot, remote] : others) {
    if (remote.speaker) SDL_DestroyAudioStream(remote.speaker);
  }
  others.swap(next);
}

void Run(Tb2VoiceOptions options) {
  using Clock = std::chrono::steady_clock;
  using std::chrono::milliseconds;
#ifdef _WIN32
  WSADATA data;
  WSAStartup(MAKEWORD(2, 2), &data);
#endif

  SOCKET sock = INVALID_SOCKET;
  SDL_AudioStream* mic = nullptr;
  std::map<int, Remote> others;
  bool audio_ready = false, mic_failed = false, speaker_failed = false;
  Adpcm encoder;
  uint16_t seq = 0;
  Clock::time_point last_hello{}, last_reply{}, last_voice{}, retry_at{};
  bool peer = false;
  unsigned sent = 0, received = 0;
  std::string mic_name;
  const SDL_AudioSpec spec{SDL_AUDIO_S16, 1, kRate};

  const auto close = [](SDL_AudioStream*& stream) {
    if (stream) SDL_DestroyAudioStream(stream);
    stream = nullptr;
  };

  while (!S().stop.load()) {
    const auto now = Clock::now();
    const bool active = S().active.load();
    const Tb2VoiceMode mode = S().mode.load();
    std::vector<std::string> muted;
    {
      std::lock_guard<std::mutex> guard(S().lock);
      muted = S().muted;
    }
    const auto is_muted = [&](const std::string& name) {
      return std::find(muted.begin(), muted.end(), Lower(name)) != muted.end();
    };

    if (!active || mode == Tb2VoiceMode::kOff) {
      close(mic);
      Roster(others, "", 0, false);
      if (sock != INVALID_SOCKET) closesocket(sock), sock = INVALID_SOCKET;
      peer = false;
      mic_failed = speaker_failed = false;
    } else if (sock == INVALID_SOCKET && now >= retry_at) {
      sock = Connect(options);
      retry_at = now + milliseconds(3000);
      last_hello = {};
    }

    if (sock != INVALID_SOCKET) {
      if (now - last_hello >= milliseconds(1000)) {
        uint8_t hello[kHeader + 32];
        Header(hello, 0, 0);
        const size_t name = (std::min<size_t>)(options.user.size(), 32);
        std::memcpy(hello + kHeader, options.user.data(), name);
        send(sock, reinterpret_cast<const char*>(hello), static_cast<int>(kHeader + name), 0);
        last_hello = now;
      }
      for (int burst = 0; burst < 50; ++burst) {
        uint8_t in[600];
        const int n = recv(sock, reinterpret_cast<char*>(in), sizeof(in), 0);
        if (n < kHeader || std::memcmp(in, "OJV1", 4) != 0) break;
        if (in[4] == 2) {
          peer = (in[5] & 1) != 0;
          last_reply = now;
          Roster(others, reinterpret_cast<const char*>(in) + kHeader, size_t(n - kHeader), peer);
        } else if (in[4] == 1 && n == kVoiceBytes && audio_ready) {
          const auto found = others.find(in[5]);
          if (found == others.end()) continue;  // not on the list yet
          Remote& from = found->second;
          const uint16_t got = static_cast<uint16_t>(in[6] | in[7] << 8);
          if (from.have_last && static_cast<int16_t>(got - from.last_seq) <= 0 &&
              now - from.last_heard < milliseconds(1000)) {
            continue;  // repeated or late
          }
          from.have_last = true;
          from.last_seq = got;
          from.last_heard = now;
          if (is_muted(from.name)) continue;
          SDL_AudioStream*& speaker = from.speaker;
          if (!speaker && !speaker_failed) {
            speaker = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
            if (speaker) SDL_ResumeAudioStreamDevice(speaker);
            else speaker_failed = true;
          }
          if (!speaker) continue;
          Adpcm decoder;
          decoder.predictor = static_cast<int16_t>(in[8] | in[9] << 8);
          decoder.index = std::min<int>(in[10], 88);
          int16_t pcm[kFrame];
          for (int i = 0; i < kFrame; ++i) {
            const uint8_t byte = in[12 + i / 2];
            pcm[i] = static_cast<int16_t>(decoder.Apply(i & 1 ? byte >> 4 : byte & 15));
          }
          const int queued = SDL_GetAudioStreamQueued(speaker);
          if (queued > kRate * 2 / 4) SDL_ClearAudioStream(speaker);  // more than 250 ms behind: catch up
          if (queued <= 0) {  // 40 ms cushion against network jitter
            const int16_t silence[kFrame * 2] = {};
            SDL_PutAudioStreamData(speaker, silence, sizeof(silence));
          }
          SDL_PutAudioStreamData(speaker, pcm, sizeof(pcm));
          ++received;
        }
      }
      if (now - last_reply > milliseconds(4000)) {
        peer = false;
        Roster(others, "", 0, false);
      }

      if (peer) {
        if (!audio_ready) audio_ready = SDL_InitSubSystem(SDL_INIT_AUDIO);
        if (audio_ready && !mic && !mic_failed && mode == Tb2VoiceMode::kOn) {
          mic = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_RECORDING, &spec, nullptr, nullptr);
          if (mic && SDL_ResumeAudioStreamDevice(mic)) {
            const char* name = SDL_GetAudioDeviceName(SDL_GetAudioStreamDevice(mic));
            mic_name = name ? name : "";
            encoder = {};
          } else {
            close(mic);
            mic_failed = true;
          }
        }
        if (mode == Tb2VoiceMode::kMuted) close(mic);
      } else {
        close(mic);
      }

      while (mic && SDL_GetAudioStreamAvailable(mic) >= kFrame * 2) {
        int16_t pcm[kFrame];
        if (SDL_GetAudioStreamData(mic, pcm, sizeof(pcm)) != sizeof(pcm)) break;
        double sum = 0;
        for (int16_t v : pcm) sum += double(v) * v;
        if (std::sqrt(sum / kFrame) >= options.gate) last_voice = now;
        if (now - last_voice > milliseconds(400)) continue;  // silence: not sent
        uint8_t out[kVoiceBytes] = {};
        Header(out, 1, ++seq);
        out[8] = static_cast<uint8_t>(encoder.predictor);
        out[9] = static_cast<uint8_t>(encoder.predictor >> 8);
        out[10] = static_cast<uint8_t>(encoder.index);
        for (int i = 0; i < kFrame; ++i) {
          out[12 + i / 2] |= static_cast<uint8_t>(encoder.Encode(pcm[i]) << (i & 1 ? 4 : 0));
        }
        if (send(sock, reinterpret_cast<const char*>(out), sizeof(out), 0) == sizeof(out)) ++sent;
      }
    }

    {
      std::lock_guard<std::mutex> guard(S().lock);
      Tb2VoiceStatus& st = S().status;
      st.peer = peer;
      st.mic_open = mic != nullptr;
      st.mic_failed = mic_failed;
      st.talking = mic && now - last_voice <= milliseconds(400);
      st.others.clear();
      st.remote_talking = false;
      for (const auto& [slot, remote] : others) {
        Tb2VoiceTalker t{remote.name, false, is_muted(remote.name)};
        t.talking = !t.muted && now - remote.last_heard <= milliseconds(300);
        st.remote_talking = st.remote_talking || t.talking;
        st.others.push_back(std::move(t));
      }
      st.sent = sent;
      st.received = received;
      st.mic_name = mic_name;
    }
    std::this_thread::sleep_for(milliseconds(active ? 5 : 200));
  }
  close(mic);
  Roster(others, "", 0, false);
  if (sock != INVALID_SOCKET) closesocket(sock);
  if (audio_ready) SDL_QuitSubSystem(SDL_INIT_AUDIO);
}

}  // namespace

void Tb2VoiceCoreStart(const Tb2VoiceOptions& options) {
  if (!S().thread.joinable() && !options.server.empty()) {
    S().stop = false;
    S().thread = std::thread(Run, options);
  }
}

void Tb2VoiceCoreSet(bool active, Tb2VoiceMode mode) {
  S().active = active;
  S().mode = mode;
}

void Tb2VoiceCoreMute(const std::vector<std::string>& names) {
  std::lock_guard<std::mutex> guard(S().lock);
  S().muted = names;
}

Tb2VoiceStatus Tb2VoiceCoreStatus() {
  std::lock_guard<std::mutex> guard(S().lock);
  return S().status;
}

void Tb2VoiceCoreStop() {
  S().stop = true;
  if (S().thread.joinable()) S().thread.join();
}
