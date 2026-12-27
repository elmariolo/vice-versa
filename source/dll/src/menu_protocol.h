// The protocol between the DLL (PC) and the Vice-Versa app (Android).
// Binary TCP. The app connects to 127.0.0.1:kMenuPort on the phone; "adb reverse" takes that
// connection to the DLL on the PC, over USB or Wi-Fi.
//
// Each message: type (1 byte), length of the body (4 bytes, big endian), body.
// The same numbers are in the app, in app/src/main/java/.../Protocol.java.
#pragma once
#include <cstdint>

constexpr int kMenuPort = 27290;
constexpr uint32_t kMenuProtocol = 1;
constexpr uint32_t kRingtoneProtocol = 2;  // apps from this protocol get the game's ringtones
constexpr uint32_t kOpenProtocol = 3;      // apps from this protocol open themselves (Display over other apps)
constexpr uint32_t kIconProtocol = 4;      // apps from this protocol get the game's pictures (kIcon)
constexpr int kAppVersion = 7;  // versionCode of the app that the link installs
constexpr char kAppPackage[] = "com.viceversa.app";
constexpr char kAppActivity[] = "com.viceversa.app/.MenuActivity";
constexpr char kAppService[] = "com.viceversa.app/.BridgeService";  // keeps the app connected in the background
constexpr char kAppFile[] = "Vice-Versa.apk";  // in mods\\Vice-Versa\\

enum MenuMessage : uint8_t {
    // PC -> app
    kFrame = 1,  // a picture of the game's phone menu, JPEG, 512x1024
    kState = 2,  // 2 bytes: the game's phone is out (0/1), it shows the real phone (0/1)
    kHide = 3,   // no body: the app goes to the background
    // Texts: u16 length + UTF-8. Numbers big endian.
    kCall = 4,        // u8 state (0 none, 1 ringing, 2 connected), text caller, text status
    kNotice = 5,      // u32 uid, text header, text body (protocol 4: u64 app icon, u64 contact picture)
    kNoticeGone = 6,  // u32 uid
    // The game's ringtones (apps of protocol 2): the list when the app connects, the files it
    // asks for, and which one a call rings with.
    kRingtoneList = 7,  // u16 count, then per ringtone: u32 cue, u32 FNV-1a of the file, u32 its size
    kRingtone = 8,      // u32 cue, u32 FNV-1a, then the Ogg Opus file
    kRingtonePlay = 9,  // u32 cue: the game made that ringtone's sound (a call rings with it next)
    kRingtonePreview = 10,
    kOpen = 11,
    kIcon = 12,  // u64 picture id, then its PNG (the game's app icons and contact pictures)  // no body: the app comes to the front by itself ("Display over other apps")  // u32 cue: a ringtone tried in the phone's Settings (0: it stopped)
    // app -> PC
    kHello = 0x81,       // 4 bytes: protocol version
    kForeground = 0x82,  // 2 bytes: the app is in front (0/1), the player did it (0/1)
    kButton = 0x83,      // 1 byte: a button for the game's phone (MenuButton, in game_menu.h)
    kRingtoneNeed = 0x84,  // u16 count, then the u32 cues of the ringtones the app does not have
};
