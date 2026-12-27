// The mod's menu in the game (F11). See link_menu.h.
#include "link_menu.h"

#include "d3d12_hooks.h"
#include "game_input.h"
#include "input_block.h"
#include "link_service.h"
#include "log.h"
#include "overlay.h"

#include "qrcodegen.hpp"

#include <windows.h>

#include <atomic>
#include <cfloat>
#include <cstdio>
#include <cstring>
#include <string>

#include "imgui.h"

namespace vrp {
namespace {

std::atomic<int> g_key{VK_F11};
bool g_open = false;
float g_scale = 1.0f;

// The fields of the menu (present thread only).
char g_pair_ip[40] = "", g_pair_port[8] = "", g_code[8] = "";
char g_conn_ip[40] = "", g_conn_port[8] = "";
std::string g_filled_pairing, g_filled_last;
uint32_t g_seen_result = 0;
bool g_refused = false; // the last button press was not taken (busy or wrong text)
bool g_just_opened = false;
bool g_debug = false; // the log on the screen (for this game only)
bool g_debug_menu = false; // the Debug part of the menu shows ([Menu] Debug=true)

// The field that has the nav cursor: digits typed go into it.
struct Focused {
    char* text = nullptr;
    size_t size = 0;
};
Focused g_focus, g_focus_now;
bool g_enter = false; // Enter was pressed this frame

// The QR code on the screen, made again when its text changes.
OverlayTexture g_qr;
std::string g_qr_made;
int g_qr_pixels = 0;

void free_qr()
{
    if (g_qr.id)
        overlay_free_texture(g_qr);
    g_qr = {};
    g_qr_made.clear();
}

void make_qr(const std::string& text)
{
    free_qr();
    g_qr_made = text;
    try {
        const qrcodegen::QrCode code = qrcodegen::QrCode::encodeText(text.c_str(), qrcodegen::QrCode::Ecc::MEDIUM);
        constexpr int kBorder = 4, kScale = 8; // 4 white modules around it, as the standard asks
        const int n = code.getSize(), side = (n + 2 * kBorder) * kScale;
        std::string pixels(size_t(side) * side * 4, char(0xFF));
        auto* out = reinterpret_cast<uint32_t*>(&pixels[0]);
        for (int y = 0; y < side; ++y)
            for (int x = 0; x < side; ++x) {
                const int mx = x / kScale - kBorder, my = y / kScale - kBorder;
                if (mx >= 0 && my >= 0 && mx < n && my < n && code.getModule(mx, my))
                    out[size_t(y) * side + x] = 0xFF000000u; // black, opaque
            }
        g_qr = overlay_make_texture(side, side, out);
        g_qr_pixels = side;
    } catch (...) {
        log_line("menu: cannot make the QR code");
    }
}

bool down(int vk) { return real_key_down(vk); }

bool game_has_focus()
{
    DWORD owner = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &owner);
    return owner == GetCurrentProcessId();
}

// Arrows go to ImGui, which moves the cursor between the items. Enter, digits, the
// period and Backspace are handled here (no Tab, no Esc, no typing mode).
void feed_keys(bool open)
{
    ImGuiIO& io = ImGui::GetIO();
    io.AddKeyEvent(ImGuiKey_UpArrow, open && down(VK_UP));
    io.AddKeyEvent(ImGuiKey_DownArrow, open && down(VK_DOWN));
    io.AddKeyEvent(ImGuiKey_LeftArrow, open && down(VK_LEFT));
    io.AddKeyEvent(ImGuiKey_RightArrow, open && down(VK_RIGHT));
    static bool was[256] = {};
    const auto edge = [&](int vk) {
        const bool now = open && down(vk);
        const bool pressed = now && !was[vk];
        was[vk] = now;
        return pressed;
    };
    g_enter = edge(VK_RETURN);
    edge(VK_BACK); // keeps `was` for Backspace; its repeat is below
    char* const text = g_focus.text;
    const size_t size = g_focus.size;
    const auto add = [&](char c) {
        const size_t n = std::strlen(text);
        if (n + 1 < size)
            text[n] = c, text[n + 1] = 0;
    };
    for (int d = 0; d < 10; ++d) {
        const bool top = edge('0' + d), pad = edge(VK_NUMPAD0 + d);
        if (text && (top || pad))
            add(char('0' + d));
    }
    const bool dot = edge(VK_OEM_PERIOD) | edge(VK_DECIMAL);
    if (text && dot)
        add('.');
    // Backspace: once, then again and again while held.
    static ULONGLONG back_next = 0;
    const ULONGLONG now = GetTickCount64();
    if (open && down(VK_BACK)) {
        if (!back_next || now >= back_next) {
            if (text && text[0])
                text[std::strlen(text) - 1] = 0;
            back_next = now + (back_next ? 60 : 400);
        }
    } else {
        back_next = 0;
    }
}

void split(const std::string& address, char* ip, size_t ip_size, char* port, size_t port_size)
{
    const size_t colon = address.rfind(':');
    if (colon == std::string::npos)
        return;
    std::snprintf(ip, ip_size, "%s", address.substr(0, colon).c_str());
    std::snprintf(port, port_size, "%s", address.substr(colon + 1).c_str());
}

void wrapped(const char* text, ImU32 color = 0)
{
    if (color)
        ImGui::PushStyleColor(ImGuiCol_Text, color);
    ImGui::TextWrapped("%s", text);
    if (color)
        ImGui::PopStyleColor();
}

constexpr ImU32 kGreen = IM_COL32(90, 220, 120, 255), kYellow = IM_COL32(250, 200, 70, 255),
                kRed = IM_COL32(255, 95, 95, 255), kDim = IM_COL32(185, 185, 195, 255),
                kPink = IM_COL32(255, 61, 139, 255);

void state_line(const LinkStatus& s)
{
    ImU32 color = kYellow;
    std::string title, hint;
    switch (s.state) {
    case LinkState::Off:
        color = kRed, title = "Off", hint = s.detail;
        break;
    case LinkState::Starting: title = "Starting adb..."; break;
    case LinkState::NoPhone:
        title = "Looking for your phone...";
        hint = "Turn on Wireless debugging (same Wi-Fi network as this PC), or plug in the USB cable "
               "with USB debugging on.";
        break;
    case LinkState::WifiNotPaired:
        title = "Your phone does not know this PC yet";
        hint = "Wireless debugging is on, but the phone must be paired once: see below.";
        break;
    case LinkState::Unauthorized:
        title = "Look at your phone";
        hint = "It asks \"Allow USB debugging?\": tick \"Always allow\" and tap \"Allow\".";
        break;
    case LinkState::NotReady:
        title = "Your phone is not ready";
        hint = "Unlock it. If this stays, plug the cable in again, or turn Wireless debugging off and on.";
        break;
    case LinkState::Several:
        color = kRed, title = "More than one Android device", hint = "Leave only one connected.";
        break;
    case LinkState::Connecting:
        title = s.wireless ? "Phone found on Wi-Fi: starting the video..."
                           : "Phone found on USB: starting the video...";
        break;
    case LinkState::Linked:
        color = kGreen;
        title = std::string("Linked") + (s.wireless ? " on Wi-Fi" : " on USB") +
                (s.phone[0] ? std::string(": ") + s.phone : std::string());
        hint = "In the game: take out the phone and hold T to see yours.";
        break;
    }
    const float r = ImGui::GetFontSize() * 0.28f;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddCircleFilled(
        ImVec2(at.x + r, at.y + ImGui::GetTextLineHeight() * 0.5f), r, color);
    ImGui::Dummy(ImVec2(r * 2.6f, ImGui::GetTextLineHeight()));
    ImGui::SameLine(0, 0);
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    ImGui::TextUnformatted(title.c_str());
    ImGui::PopStyleColor();
    if (!hint.empty())
        wrapped(hint.c_str(), kDim);
}

// A field: move to it with the arrows and type digits; Backspace deletes.
void field(const char* label, const char* id, char* text, size_t size, float width)
{
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(label);
    ImGui::SameLine();
    const bool focused = g_focus.text == text;
    const bool caret = focused && GetTickCount64() % 1000 < 550;
    const std::string shown = std::string(text) + (caret ? "_" : " ") + "###" + id;
    ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_FrameBg));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImGui::GetStyleColorVec4(ImGuiCol_FrameBgHovered));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImGui::GetStyleColorVec4(ImGuiCol_FrameBgActive));
    ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.0f, 0.5f));
    ImGui::Button(shown.c_str(), ImVec2(width, 0.0f));
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(3);
    if (ImGui::IsItemFocused())
        g_focus_now = {text, size};
}

// A button: Enter on it presses it.
bool action(const char* label, bool busy)
{
    if (busy)
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * 0.5f);
    ImGui::Button(label);
    if (busy)
        ImGui::PopStyleVar();
    return !busy && g_enter && ImGui::IsItemFocused();
}

// The last lines of the log at the top left, over the game.
void draw_debug(float width, float height)
{
    static char lines[kRecentLines][256];
    const int n = log_recent(lines, kRecentLines);
    if (n <= 0)
        return;
    const float em = ImGui::GetFontSize();
    ImGui::SetNextWindowPos(ImVec2(em * 0.5f, em * 0.5f), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(width * 0.6f, 0.0f), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.6f);
    const ImGuiWindowFlags flags =
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav |
        ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoMove | ImGuiWindowFlags_AlwaysAutoResize;
    ImGui::Begin("##vice_versa_log", nullptr, flags);
    ImGui::SetWindowFontScale(0.75f);
    ImGui::PushTextWrapPos(width * 0.6f - em);
    for (int i = 0; i < n; ++i)
        ImGui::TextUnformatted(lines[i]);
    ImGui::PopTextWrapPos();
    ImGui::End();
    (void)height;
}

void draw_menu(float width, float height)
{
    const LinkStatus s = link_service_status();
    // A phone that shows its pairing code: its address goes in by itself.
    if (s.pairing[0] && g_filled_pairing != s.pairing) {
        g_filled_pairing = s.pairing;
        split(s.pairing, g_pair_ip, sizeof g_pair_ip, g_pair_port, sizeof g_pair_port);
    }
    if (s.last_phone[0] && g_filled_last != s.last_phone) {
        g_filled_last = s.last_phone;
        split(s.last_phone, g_conn_ip, sizeof g_conn_ip, g_conn_port, sizeof g_conn_port);
    }
    if (s.result_number != g_seen_result) {
        g_seen_result = s.result_number;
        g_refused = false;
        if (s.result > 0)
            g_code[0] = 0; // a code works once
    }
    g_focus_now = {};

    const float em = ImGui::GetFontSize();
    ImGui::SetNextWindowPos(ImVec2(width * 0.5f, height * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(em * 24.0f, 0.0f), ImGuiCond_Always);
    const bool first = g_just_opened;
    if (first)
        ImGui::SetNextWindowFocus();
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize |
                                   ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                   ImGuiWindowFlags_AlwaysAutoResize;
    ImGui::Begin("Vice-Versa  -  your Android phone", nullptr, flags);
    if (first)
        ImGui::SetNavCursorVisible(true);

    state_line(s);
    ImGui::Spacing();
    ImGui::Separator();

    ImGui::PushStyleColor(ImGuiCol_Text, kPink);
    ImGui::TextUnformatted("Pair on Wi-Fi (once)");
    ImGui::PopStyleColor();
    // With a QR code: the phone scans it, nothing to type.
    static bool qr_shown = false;
    const bool qr_changed = qr_shown != (s.qr_waiting && s.qr_text[0]);
    qr_shown = s.qr_waiting && s.qr_text[0];
    if (s.qr_waiting && s.qr_text[0]) {
        if (g_qr_made != s.qr_text)
            make_qr(s.qr_text);
        wrapped("On your phone: Developer options > Wireless debugging > \"Pair device with QR "
                "code\", and scan this. Phone and PC on the same network.", kDim);
        if (g_qr.id) {
            const float side = em * 9.0f;
            ImGui::SetCursorPosX((ImGui::GetWindowWidth() - side) * 0.5f);
            ImGui::Image(ImTextureID(g_qr.id), ImVec2(side, side));
        }
        wrapped("Waiting for your phone to scan it...", kYellow);
        if (qr_changed)
            ImGui::SetKeyboardFocusHere();
        if (action("Cancel the QR code", false))
            link_service_qr_cancel();
        if (first)
            ImGui::SetItemDefaultFocus();
    } else {
        if (!g_qr_made.empty())
            free_qr();
        if (qr_changed && !first)
            ImGui::SetKeyboardFocusHere();
        if (action("Pair with a QR code", s.busy))
            link_service_qr_start();
    }
    // While the QR code shows, it replaces the pairing with a code (a shorter menu).
    if (!s.qr_waiting) {
        ImGui::Spacing();
        wrapped("Or with a pairing code:", kDim);
        wrapped("1. On your phone: Developer options > Wireless debugging > "
                "\"Pair device with pairing code\".", kDim);
        wrapped("2. On the same network, the IP address and the port come in by themselves. "
                "If not, type them as the phone shows them.", kDim);
        wrapped("3. Type the 6-digit code and choose Pair.", kDim);
        if (s.pairing[0]) {
            ImGui::PushStyleColor(ImGuiCol_Text, kGreen);
            ImGui::Text("Your phone shows its code now (%s).", s.pairing);
            ImGui::PopStyleColor();
        }
        field("IP", "pair_ip", g_pair_ip, sizeof g_pair_ip, em * 8.0f);
        ImGui::SameLine();
        field("Port", "pair_port", g_pair_port, sizeof g_pair_port, em * 4.0f);
        field("Code", "code", g_code, sizeof g_code, em * 5.0f);
        if (first && !s.qr_waiting)
            ImGui::SetItemDefaultFocus(); // the code is what the player types most
        ImGui::SameLine();
        if (action("Pair", s.busy)) {
            const std::string address = std::string(g_pair_ip) + ":" + g_pair_port;
            g_refused = !link_service_pair(address, g_code);
        }
    }

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::PushStyleColor(ImGuiCol_Text, kPink);
    ImGui::TextUnformatted("Connect (already paired)");
    ImGui::PopStyleColor();
    wrapped("It usually connects by itself. If not: the IP address and port shown at the top of "
            "\"Wireless debugging\" (not the pairing ones).", kDim);
    field("IP", "conn_ip", g_conn_ip, sizeof g_conn_ip, em * 8.0f);
    ImGui::SameLine();
    field("Port", "conn_port", g_conn_port, sizeof g_conn_port, em * 4.0f);
    ImGui::SameLine();
    if (action("Connect", s.busy))
        g_refused = !link_service_connect(std::string(g_conn_ip) + ":" + g_conn_port);

    ImGui::Spacing();
    if (s.busy)
        wrapped("Working...", kYellow);
    else if (g_refused)
        wrapped("Something is missing: the IP address (like 192.168.1.20), the port (digits) and, "
                "to pair, the 6-digit code.", kRed);
    else if (s.result_text[0])
        wrapped(s.result_text, s.result > 0 ? kGreen : kRed);

    if (g_debug_menu) {
        ImGui::Separator();
        ImGui::PushStyleColor(ImGuiCol_Text, kPink);
        ImGui::TextUnformatted("Debug");
        ImGui::PopStyleColor();
        if (action(g_debug ? "Log on the screen: ON" : "Log on the screen: OFF", false)) {
            g_debug = !g_debug;
            log_line("debug: the log on the screen is %s", g_debug ? "on" : "off");
        }
    }

    ImGui::Separator();
    wrapped("Arrows: move   Digits: type   Backspace: delete   Enter: choose   F11: close", kDim);
    ImGui::End();
    g_focus = g_focus_now;
    g_just_opened = false;
}

} // namespace

void link_menu_style(float scale) noexcept
{
    g_scale = scale > 0.5f ? scale : 0.5f;
    ImGuiStyle& style = ImGui::GetStyle();
    ImGui::StyleColorsDark(&style);
    style.WindowRounding = 10.0f;
    style.FrameRounding = 6.0f;
    style.WindowPadding = ImVec2(20.0f, 16.0f);
    style.FramePadding = ImVec2(10.0f, 5.0f);
    style.ItemSpacing = ImVec2(10.0f, 9.0f);
    style.WindowBorderSize = 0.0f;
    style.Colors[ImGuiCol_WindowBg] = ImVec4(0.07f, 0.07f, 0.09f, 0.95f);
    style.Colors[ImGuiCol_TitleBg] = style.Colors[ImGuiCol_TitleBgActive] = ImVec4(0.55f, 0.10f, 0.32f, 1.0f);
    style.Colors[ImGuiCol_Button] = ImVec4(0.75f, 0.17f, 0.45f, 1.0f);
    style.Colors[ImGuiCol_ButtonHovered] = ImVec4(0.90f, 0.24f, 0.55f, 1.0f);
    style.Colors[ImGuiCol_ButtonActive] = ImVec4(1.0f, 0.30f, 0.60f, 1.0f);
    style.Colors[ImGuiCol_NavCursor] = ImVec4(1.0f, 0.75f, 0.88f, 1.0f);
    style.ScaleAllSizes(g_scale);
}

void link_menu_set_debug_menu(bool on) noexcept
{
    g_debug_menu = on;
}

void link_menu_set_key(int vk) noexcept
{
    if (vk > 0 && vk < 256)
        g_key = vk;
}

void link_menu_draw(float width, float height) noexcept
{
    static bool key_was = false;
    const bool focus = game_has_focus();
    const bool key = focus && down(g_key);
    const bool open_before = g_open;
    if (key && !key_was)
        g_open = !g_open; // only this key opens and closes the menu
    key_was = key;
    if (g_open != open_before) {
        log_line("menu: %s", g_open ? "opened (F11)" : "closed");
        if (g_open) {
            ImGui::GetIO().AddMousePosEvent(-FLT_MAX, -FLT_MAX); // keyboard only
            g_just_opened = true;
        }
        g_focus = {};
        if (!g_open) {
            link_service_qr_cancel(); // nobody can scan it now
            free_qr();
        }
    }
    game_input::g_menu_open = g_open;
    feed_keys(g_open && focus);
    if (g_debug)
        draw_debug(width, height);
    if (g_open)
        draw_menu(width, height);
}

} // namespace vrp
