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
constexpr int kAppVersion = 1;  // versionCode of the app that the link installs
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
    kNotice = 5,      // u32 uid, text header, text body
    kNoticeGone = 6,  // u32 uid
    // app -> PC
    kHello = 0x81,       // 4 bytes: protocol version
    kForeground = 0x82,  // 2 bytes: the app is in front (0/1), the player did it (0/1)
    kButton = 0x83,      // 1 byte: a button for the game's phone (MenuButton, in game_menu.h)
};
