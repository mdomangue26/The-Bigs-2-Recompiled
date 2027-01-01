// thebigs2 - OpenJam accounts and friends: sign in, see which friends have a
// game open, and tell them about ours (POST /amigos on the OpenJam server).
// No SDK or game dependencies, so it can be tested on its own.
//
// The account is kept in openjam_online.ini (server=, port=, usuario=, clave=),
// the same file and keys the NBA JAM port uses. The server speaks plain HTTP,
// so the password travels and is stored unencrypted.

#pragma once

#include <filesystem>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace tb2::openjam {

struct Account {
  std::string server;
  int port = 36000;
  std::string user, password;
  std::string join;  // optional: a host's IP to join when no friend has a game (no account needed)
};

struct Game {
  std::string host;     // the friend's account name
  std::string address;  // where to connect
};

enum class State { kSignedOut, kSigningIn, kSignedIn };

struct Friend {
  std::string name;
  bool online = false;
  std::string state;     // "", "sala" (Game Room), "partida" (in a match)
  bool in_room = false;  // has a chat room we can join
};

struct Member {
  std::string name;
  bool leader = false;
  bool online = false;
};

struct ChatLine {
  unsigned seq = 0;
  std::string name;  // "*" = a notice from the server
  std::string text;
};

// The Bigs 2 online record the server keeps (ours and our friends').
struct Card {
  std::string name;  // account name
  unsigned games = 0, wins = 0, losses = 0, runs = 0, against = 0, homeruns = 0;
  unsigned skill = 0, grand_slams = 0, blasts = 0, heats = 0, slams = 0, big_play = 0;
  unsigned unfinished = 0;  // games quit or dropped
  int streak = 0;           // wins in a row, or losses if negative
};

struct Status {
  State state = State::kSignedOut;
  std::string name;   // our account name, once signed in
  std::string error;  // why the last request failed, or empty
  std::vector<Game> games;

  // Another device is using this account (one device at a time).
  bool elsewhere = false;
  bool elsewhere_in_match = false;  // it is in a match: it can't be taken now

  bool loaded = false;  // the last list request worked: what follows is current
  std::vector<Friend> friends;
  std::vector<Card> cards;
  std::map<std::string, int> pictures;  // chosen player picture of who is connected
  std::vector<Friend> players;  // everyone connected with this game (friend or not)
  std::vector<std::string> requests;       // want to be our friend
  std::vector<std::string> invites;        // invite us to play
  std::map<std::string, unsigned> invite_n;  // changes when invited again
  std::map<std::string, std::string> editions;  // which game an online friend has open
  std::vector<std::string> recent;         // played with us, not friends yet
  std::vector<std::string> blocked;
  std::string mate;    // friend paired with us for a game
  bool ready = false;  // both accepted
  bool invited_mate = false;  // we invited them (so we host)

  bool in_room = false;  // chat room
  int room_id = 0;
  std::string room_leader;
  bool room_private = false;
  bool room_access_known = false;
  std::vector<Member> members;
  std::vector<std::string> room_invites;
  std::vector<ChatLine> chat;  // last 40
  unsigned chat_seq = 0;

  std::string message;  // the server's answer to our last action
  unsigned message_seq = 0;
};

// Once, at startup.
void Init(std::filesystem::path ini_path);
// This machine's LAN address, for friends on the same network.
void SetLocalAddress(const std::string& address);

Account Saved();  // the account in the ini (empty fields if none)
void SignIn(const Account& account);
void SignOut();  // also forgets the saved password
void PlayHere();  // status.elsewhere: take the account from the other device
// The ONLINE prompt is open: refresh now, and sign in with the saved account.
void Watch(bool open);
// Our Game Room is open: friends can see it and join.
void SetRoomOpen(bool open);
// The game's session: "" none, "sala" Game Room, "partida" match. Friends see it, and voice uses it.
void SetPlaying(const std::string& state);
// The player picture we chose (0 = none), shown to the others.
void SetPicture(int id);
bool Playing();  // any session
bool InMatch();
// The server we are signed in to and our session token; false if signed out.
bool Session(std::string& server, std::string& token);
// The same, only while our Game Room or match is up.
bool HostSession(std::string& server, std::string& token);
// The friend whose game we are joining ("" = we host).
void SetJoining(const std::string& host);
Status Get();

// A social action: buscar (friend request), confirmar, rechazar, quitar, bloquear, desbloquear,
// invitar, aceptar, ignorar, cancelar, mensaje, sala_invitar, sala_aceptar, sala_rechazar,
// sala_unirse, sala_salir, sala_expulsar, sala_chat, sala_privada, sala_publica.
void Send(const std::string& action, const std::string& who, const std::string& text = {});
// Private messages received since the last call: (from, text).
std::vector<std::pair<std::string, std::string>> TakeDirect();
// The social window is open: ask the server more often.
// What the server said to our invitations, once each.
std::vector<std::string> TakeAnswers();
void SetFast(bool fast);

// The game Search should join: a friend we accepted, else the first friend hosting. Null =
// host. If we invited our mate, we host.
const Game* PickGame(const Status& status);

// The account name cut to the 8 characters the Game Room shows; different from
// taken (the host's), since the two players need different names.
std::string GameName(const std::string& account, const std::string& taken = {});

}  // namespace tb2::openjam
