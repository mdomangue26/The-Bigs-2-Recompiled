// Voice between players: microphone -> SERVER OPENJAM voice relay (separate UDP) -> speaker.
// Independent of the game and never touches its traffic.
#pragma once

#include <string>
#include <vector>

enum class Tb2VoiceMode { kOn, kMuted, kOff };  // mic open / listen only / nothing

// Another player you talk with (room or match). Empty name = old client.
struct Tb2VoiceTalker {
  std::string name;
  bool talking = false;  // their voice is arriving now
  bool muted = false;    // you muted them
};

struct Tb2VoiceStatus {
  bool peer = false;           // there is someone to talk to
  bool mic_open = false;       // the microphone is capturing
  bool mic_failed = false;     // no microphone, or it could not be opened
  bool talking = false;        // your voice is being sent
  bool remote_talking = false; // someone's voice is arriving
  std::vector<Tb2VoiceTalker> others;
  unsigned sent = 0, received = 0;  // voice packets
  std::string mic_name;
};

struct Tb2VoiceOptions {
  std::string server;
  int port = 3661;
  int gate = 150;  // minimum volume (0-32767) to send; 0 = always send
  std::string user;  // account name: with it the server knows which room you are in
};

void Tb2VoiceCoreStart(const Tb2VoiceOptions& options);
// active = there is a room or match: tell the server and, if someone is there, open the audio.
void Tb2VoiceCoreSet(bool active, Tb2VoiceMode mode);
Tb2VoiceStatus Tb2VoiceCoreStatus();
// Muted names in lower case ("" = clients without a name): their voice is dropped.
void Tb2VoiceCoreMute(const std::vector<std::string>& names);
void Tb2VoiceCoreStop();
