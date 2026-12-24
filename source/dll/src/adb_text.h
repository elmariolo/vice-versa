// Reads the text that adb prints. No Windows calls, so that tests/unit.cpp can test it.
#pragma once
#include <string>
#include <vector>

// A device or a network chooses these texts, and they become a part of our adb commands,
// between quotation marks. "-" at the start would be an option of adb.
inline bool safe_text(const std::string &s) {
    return !s.empty() && s[0] != '-' &&
           s.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._:-[]() ") == std::string::npos;
}

inline std::vector<std::vector<std::string>> table(const std::string &text) {
    std::vector<std::vector<std::string>> rows(1, std::vector<std::string>(1));
    for (const char c : text) {
        if (c == '\n') rows.push_back({""});
        else if (c == '\t') rows.back().push_back("");
        else if (c != '\r') rows.back().back() += c;
    }
    return rows;
}

inline bool starts(const std::string &s, const char *with) { return s.rfind(with, 0) == 0; }

struct Found {
    std::string serial;   // empty: no phone is ready
    std::string problem;  // what the user can do
    bool wireless = false;
};

// No phone at all. The program then guides the player step by step (phone_link.cpp).
constexpr char kConnectGuide[] = "No phone found yet.";

// What the player types: an address such as 192.168.1.20:37099, and a pairing code of 6 digits.
inline std::string trimmed(const std::string &s) {
    const size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}
inline bool is_address(const std::string &s) {
    const size_t colon = s.rfind(':');
    if (colon == std::string::npos || colon == 0 || colon + 1 == s.size() || s.size() > 64 || !safe_text(s)) return false;
    for (size_t i = colon + 1; i < s.size(); ++i)
        if (s[i] < '0' || s[i] > '9') return false;
    return true;
}
inline bool is_code(const std::string &s) {
    if (s.size() != 6) return false;
    for (const char c : s)
        if (c < '0' || c > '9') return false;
    return true;
}
// The texts of "adb pair" and "adb connect".
inline bool pair_worked(const std::string &text) { return text.find("Successfully paired") != std::string::npos; }
inline bool connect_worked(const std::string &text) { return text.find("connected to") != std::string::npos; }

// The text of "adb devices". USB wins: a phone can be there by cable and by Wi-Fi.
inline Found find_phone(const std::string &devices) {
    std::vector<std::string> usb, wifi;
    Found found;
    found.problem = kConnectGuide;
    for (const auto &row : table(devices)) {
        // adb takes any program on local ports 5555 to 5585 for an emulator, and this is for real phones.
        if (row.size() < 2 || starts(row[0], "emulator-")) continue;
        if (starts(row[1], "device"))
            (row[0].find(':') == std::string::npos && row[0].find("._adb-tls") == std::string::npos ? usb : wifi).push_back(row[0]);
        else if (starts(row[1], "unauthorized"))
            found.problem = "Look at the phone: it asks \"Allow USB debugging?\". Unlock it, tick \"Always allow\" and tap \"Allow\".\n"
                            "No question on the phone? Unplug the cable and plug it in again.";
        else found.problem = "The phone is there, but not ready. Unlock it.\n"
                             "If this stays: unplug the cable and plug it in again, or turn Wireless debugging off and on.";
    }
    const auto &use = usb.empty() ? wifi : usb;
    if (use.size() > 1) found.problem = "More than one Android device is connected. Leave only one connected.";
    if (use.size() != 1) return found;
    if (!safe_text(use[0])) return found.problem = "This device has a strange serial number. It is not used.", found;
    return {use[0], "", usb.empty()};
}

// The text of "settings get global device_name". Empty: the phone has no name.
inline std::string phone_name(const std::string &text) {
    std::string name;
    for (const char c : text.substr(0, text.find_first_of("\r\n")))
        if (static_cast<unsigned char>(c) >= ' ' && c != 127) name += c;
    return name == "null" ? std::string() : name;
}

// The text of "adb mdns services": a phone has Wireless debugging on. If adb does not connect to it,
// the phone does not know this PC.
inline bool phone_on_wifi(const std::string &services) {
    for (const auto &row : table(services))
        if (row.size() >= 3 && starts(row[1], "_adb-tls-connect")) return true;
    return false;
}

// The text of "adb mdns services": the address of a phone that shows its pairing code now.
inline std::string find_pairing(const std::string &services) {
    for (const auto &row : table(services))
        if (row.size() >= 3 && starts(row[1], "_adb-tls-pairing") && safe_text(row[2])) return row[2];
    return {};
}
