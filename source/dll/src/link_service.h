// The phone link inside the DLL (adb, scrcpy video, touches, calls, phone menu app).
#pragma once
#include <string>

namespace vrp {

// What the in-game menu shows about the link.
enum class LinkState : int {
    Off,          // the link does not run (see `detail`)
    Starting,     // adb starts
    NoPhone,      // no phone yet
    WifiNotPaired,// Wireless debugging is on, the phone does not know this PC
    Unauthorized, // the phone asks "Allow USB debugging?"
    NotReady,     // the phone is there, but locked or not ready
    Several,      // more than one Android device
    Connecting,   // a phone was found, the video starts
    Linked,       // the picture of the phone arrives
};

struct LinkStatus {
    LinkState state = LinkState::Off;
    bool wireless = false;
    char phone[64] = "";        // the phone's name, when linked
    char detail[200] = "";      // for Off: why
    char pairing[64] = "";      // a phone that shows its pairing code now (mDNS), "" if none
    char last_phone[64] = "";   // last-phone.txt
    bool busy = false;          // a pairing or connection runs
    int result = 0;             // 1 worked, -1 failed, 0 nothing yet
    char result_text[200] = ""; // what happened with the last pairing or connection
    uint32_t result_number = 0; // grows with every result
    bool qr_waiting = false;    // a QR code is shown: waiting for the phone to scan it
    char qr_text[96] = "";      // what the QR code holds (WIFI:T:ADB;S:...;P:...;;)
};

LinkStatus link_service_status() noexcept;
// Both run in the background; the result comes in the status. False: busy or wrong text.
bool link_service_pair(const std::string& address, const std::string& code) noexcept;
bool link_service_connect(const std::string& address) noexcept;
// Pairing with a QR code: makes a new name and password, and waits (2 minutes) for the
// phone that scanned it. The text for the QR code comes in the status (qr_text).
bool link_service_qr_start() noexcept;
void link_service_qr_cancel() noexcept;

// `folder` ends with a backslash: mods\Vice-Versa\ (adb, scrcpy server, app, last-phone.txt).
// False: the link was already started.
bool link_service_start(const std::string& folder) noexcept;

// The game closes: ends the link and every program the mod started (adb, its server).
void link_service_stop() noexcept;

// From DllMain while the process ends: kernel calls only, no locks.
void link_service_kill_now() noexcept;

} // namespace vrp
