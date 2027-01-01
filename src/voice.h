// thebigs2 - voice chat: in a chat room and in an online game. Right stick click (R3)
// cycles microphone on -> listen only -> off. openjam_voz.ini (settings folder):
// voz=0 turns it off, micro=0 never opens the microphone, puerto=, umbral= (noise gate).

#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

struct ImGuiIO;

namespace tb2 {

void InitVoice(const std::filesystem::path& dir);
// Every frame, on the UI thread. pad: XInput-style buttons; room: chat room id or 0.
void VoiceDraw(ImGuiIO& io, uint16_t pad, int room);
void VoiceMuted(const std::vector<std::string>& names);
int VoiceState();  // -1 off in the ini, 0 mic on, 1 listen only, 2 off
bool VoiceTalking(const std::string& name);
void VoiceShutdown();

}  // namespace tb2
