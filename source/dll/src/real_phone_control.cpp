// Ported from the ReShade add-on (real_phone.cpp): the switch, the buttons,
// the mouse on the real phone and the window hook. Logic unchanged; the cards
// for calls and messages come in a later step.
#include "real_phone_control.h"

#include "app_buttons.h"
#include "log.h"
#include "overlay.h"

#include <algorithm>
#include <functional>
#include <mutex>

#include "buttons.h"
#include "game_input.h"
#include "input_block.h"
#include "game_menu.h"
#include "link.h"
#include "phone_switch.h"

#include "imgui.h"
#include "label.h"
#include "places.h"
#include "ring.h"

#include <cmath>
#include <deque>
#include <vector>

namespace vrp {

std::atomic<uint32_t> g_pointer{0};

namespace {

constexpr uint32_t pack(int x, int y, bool pressed)
{
    return uint32_t(x) | uint32_t(y) << 12 | uint32_t(pressed) << 30 | 1u << 31;
}

std::string g_ini;
Link* g_link = nullptr;
PhoneSwitch g_switch; // present thread only
Buttons g_keys;
bool g_new_buttons = false; // the texts name the buttons: make them again

std::mutex g_send_lock;
std::atomic<bool> g_capture{false}; // the mouse goes to the real phone
std::atomic<bool> g_mouse_down{false};
std::atomic<int> g_px{kPictureW / 2}, g_py{kPictureH / 2};

void send(Input::Kind kind, int value = 0, int side = 0)
{
    std::lock_guard<std::mutex> lock(g_send_lock);
    // Nobody listens if no phone is linked: drop it.
    if (g_link && g_link->live())
        g_link->inputs.put({kind, g_px, g_py, value, side});
}

// Windows that had the focus while the player used the phone.
struct Window {
    HWND handle;
    WNDPROC original;
};
Window g_windows[4];
std::atomic<int> g_window_count{0};

// True: the message was for the phone, and the game does not get it.
bool phone_message(UINT message, WPARAM w)
{
    if (game_input::g_menu_open) {
        switch (message) {
        case WM_KEYDOWN:
        case WM_CHAR:
        case WM_DEADCHAR:
        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK:
        case WM_RBUTTONDOWN:
        case WM_RBUTTONDBLCLK:
        case WM_MBUTTONDOWN:
        case WM_MOUSEWHEEL: return true;
        case WM_SYSKEYDOWN: return w != VK_F4; // Alt+F4 still closes the game
        default: return false;
        }
    }
    if (!g_capture)
        return false;
    switch (message) {
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK: return g_mouse_down = true;
    case WM_LBUTTONUP: g_mouse_down = false; return false; // as the add-on: the game sees the release
    case WM_RBUTTONDOWN:
    case WM_RBUTTONDBLCLK: return send(Input::Back), true;
    case WM_MBUTTONDOWN:
    case WM_MBUTTONDBLCLK:
    case WM_XBUTTONDOWN:
    case WM_XBUTTONDBLCLK: return true;
    case WM_MOUSEWHEEL: return send(Input::Scroll, GET_WHEEL_DELTA_WPARAM(w) * 100 / WHEEL_DELTA), true;
    default: return false;
    }
}

LRESULT CALLBACK window_hook(HWND window, UINT message, WPARAM w, LPARAM l)
{
    if (phone_message(message, w))
        return 0;
    for (int i = 0; i < g_window_count; ++i)
        if (g_windows[i].handle == window)
            return CallWindowProcW(g_windows[i].original, window, message, w, l);
    return DefWindowProcW(window, message, w, l);
}

void watch_window(HWND window)
{
    const int n = g_window_count;
    for (int i = 0; i < n; ++i)
        if (g_windows[i].handle == window)
            return;
    if (!window || n == int(sizeof(g_windows) / sizeof(g_windows[0])))
        return;
    g_windows[n] = {window, reinterpret_cast<WNDPROC>(GetWindowLongPtrW(window, GWLP_WNDPROC))};
    g_window_count = n + 1;
    SetWindowLongPtrW(window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&window_hook));
}

// Moves the pointer with the mouse and sends touches. Present thread, once per frame.
void use_phone(bool capture, HWND window)
{
    static bool touching = false, captured = false;
    static float x = kPictureW / 2.0f, y = kPictureH / 2.0f;
    const int raw_x = game_input::g_mouse_x.exchange(0), raw_y = game_input::g_mouse_y.exchange(0);
    POINT at{};
    GetCursorPos(&at);
    if (!capture) {
        if (touching)
            send(Input::Up);
        if (captured)
            real_clip_cursor(nullptr); // the game puts its own box back
        touching = captured = false;
        g_mouse_down = false;
        g_pointer = 0;
        return;
    }
    // The cursor stays in the middle of the game's window, held in it, as the game does it:
    // its motion from the middle moves the pointer, and it never leaves the window.
    RECT box{};
    POINT middle = at;
    if (window && GetClientRect(window, &box)) {
        POINT corner{box.left, box.top}, far_corner{box.right, box.bottom};
        ClientToScreen(window, &corner);
        ClientToScreen(window, &far_corner);
        box = {corner.x, corner.y, far_corner.x, far_corner.y};
        middle = {(box.left + box.right) / 2, (box.top + box.bottom) / 2};
        real_clip_cursor(&box);
    }
    if (!captured)
        at = middle; // no jump at the start
    captured = true;

    // Raw motion when the game reads it (Windows gives it even at the screen's edge), else the cursor.
    const bool raw = GetTickCount64() - game_input::g_raw_seen < 250;
    x = std::clamp(x + (raw ? raw_x : at.x - middle.x) * 0.5f, 0.0f, kPictureW - 1.0f);
    y = std::clamp(y + (raw ? raw_y : at.y - middle.y) * 0.5f, 0.0f, kPictureH - 1.0f);
    if (at.x != middle.x || at.y != middle.y)
        real_set_cursor(middle.x, middle.y);
    const bool moved = int(x) != g_px || int(y) != g_py;
    g_px = int(x);
    g_py = int(y);

    const bool touch = g_mouse_down;
    if (touch != touching)
        send(touch ? Input::Down : Input::Up);
    else if (touch && moved)
        send(Input::Move);
    touching = touch;
    g_pointer = pack(g_px, g_py, touch);
}

// After the phone, the game gets the mouse when its buttons are up.
bool still_held()
{
    for (const int button : game_input::kMouseButtons)
        if (GetAsyncKeyState(button) & 0x8000)
            return true;
    return false;
}

// Reads the buttons at the start, and again when the ini was saved.
void update_buttons(uint64_t now)
{
    static uint64_t next = 0;
    static FILETIME saved{};
    if (now < next)
        return;
    next = now + 1000;
    WIN32_FILE_ATTRIBUTE_DATA file{};
    if (GetFileAttributesExA(g_ini.c_str(), GetFileExInfoStandard, &file) &&
        CompareFileTime(&file.ftLastWriteTime, &saved) == 0)
        return;
    g_new_buttons = true;
    for (const std::string& line : load_buttons(g_ini, g_keys))
        log_line("Vice-Versa.ini: unknown key in %s", line.c_str());
    log_line("keys: Phone '%s', Mouse '%s', Hide '%s'", g_keys.combo[kPhone].text.c_str(),
             g_keys.combo[kMouse].text.c_str(), g_keys.combo[kHide].text.c_str());
    if (!GetFileAttributesExA(g_ini.c_str(), GetFileExInfoStandard, &file))
        next = UINT64_MAX;
    saved = file.ftLastWriteTime;
}

// --- key hints (from the add-on) --------------------------------------------

std::string upper(std::string s)
{
    for (char& c : s)
        c = c >= 'a' && c <= 'z' ? char(c - 32) : c;
    return s;
}

// The key hint of an action: its buttons, then what they do. Empty: it has none.
std::string hint(Action a, const char* what, const char* before = "HOLD" GAP)
{
    const std::string& key = g_keys.combo[a].text;
    if (key.empty())
        return "";
    return GROUP + std::string(before) + BUTTON(upper(key)) + GAP + what;
}

// One part of the bottom row of a call.
std::string call_button(Action a, const char* icon, const char* what)
{
    const std::string& name = g_keys.combo[a].text;
    return name.empty() ? "" : GROUP BUTTON(upper(name)) + GAP + icon + GAP + what;
}

std::string call_row(const std::string& parts)
{
    return parts.empty() ? "" : GROUP "HOLD" GAP + parts.substr(1);
}

// --- calls and messages (from the add-on) -----------------------------------

// android.view.KeyEvent. While a phone rings, Android uses volume down to silence the ring only.
constexpr int kAnswer = 5, kHangUp = 6, kVolumeDown = 25;

bool g_open = false;
uint64_t g_label_until = 0; // the text shows a moment after "hide", also without the in-game phone

// What the card shows now. Present thread only.
struct Card {
    Alert::Kind kind = Alert::None;
    std::vector<std::string> lines;
    uint64_t until = 0; // 0: until the call changes
    uint32_t number = 0;
};
Card g_card;
bool g_in_call = false; // hang up works, also after the card is gone

void show_card(Alert::Kind kind, std::vector<std::string> lines, uint64_t until)
{
    if (g_card.kind == Alert::Ringing)
        stop_sound();
    g_card = {kind, std::move(lines), until, g_card.number + 1};
}

void update_alerts(uint64_t now, const std::function<bool(Action)>& pressed)
{
    static bool dismissed = false; // no more card and ring for this call
    std::string title;             // such as "Sam's Galaxy S23"
    if (g_link)
        title.assign(g_link->phone, strnlen(g_link->phone, sizeof g_link->phone));
    if (title.empty())
        title = "Your real phone";
    Alert a;
    // A message waits while the phone rings or another card shows.
    const auto busy = [&] { return g_card.kind != Alert::None && g_card.until > now; };
    static std::deque<Alert> messages;
    while (g_link && g_link->alerts.take(a)) {
        a.app[sizeof a.app - 1] = a.name[sizeof a.name - 1] = 0;
        const std::string name = a.name[0] ? a.name : "Unknown number", app = a.app;
        const std::string from = app.empty() || app == "Phone" ? title : app + ", " + title;
        // The log gets no names.
        log_line("alert: %s%s",
                 a.kind == Alert::Message   ? "message"
                 : a.kind == Alert::Ringing ? "ringing"
                 : a.kind == Alert::InCall  ? "in a call"
                                            : "call ended",
                 g_switch.hidden ? " (hidden)" : "");
        if (a.kind == Alert::Message) {
            if (!g_switch.hidden && messages.size() < 8)
                messages.push_back(a);
        } else if (a.kind == Alert::Ringing) {
            g_in_call = false;
            if (g_switch.hidden || dismissed)
                continue;
            show_card(Alert::Ringing,
                      {name + " is calling", from,
                       call_row(call_button(kAnswerCall, ICON_ANSWER, "ANSWER") +
                                call_button(kDeclineCall, ICON_HANG_UP, "DECLINE") +
                                call_button(kDismissCall, ICON_DISMISS, "DISMISS"))},
                      0);
            play_ring();
        } else if (a.kind == Alert::InCall) {
            g_in_call = true;
            dismissed = false;
            if (!g_switch.hidden)
                show_card(Alert::InCall,
                          {"In a call with " + name, from,
                           call_row(call_button(kDeclineCall, ICON_HANG_UP, "HANG UP") +
                                    call_button(kDismissCall, ICON_DISMISS, "DISMISS"))},
                          now + 8000);
        } else {
            g_in_call = dismissed = false;
            if (g_card.kind == Alert::Ringing || g_card.kind == Alert::InCall)
                show_card(Alert::None, {}, 0);
        }
    }
    if (g_switch.hidden) {
        messages.clear();
        if (g_card.kind != Alert::None)
            show_card(Alert::None, {}, 0);
    }
    if (g_card.until && now >= g_card.until)
        show_card(Alert::None, {}, 0);
    if (!messages.empty() && g_card.kind != Alert::Ringing && !busy()) {
        const Alert& m = messages.front();
        show_card(Alert::Message,
                  {m.name, std::string(m.app) + ", " + title, hint(kPhone, "", "OPEN YOUR PHONE AND HOLD" GAP)},
                  now + 6000);
        messages.pop_front();
        play_message();
    }

    static Hold dismiss; // silences the ring here and on the phone, and the caller waits on
    if (dismiss.update(now, g_card.kind == Alert::Ringing || g_card.kind == Alert::InCall, pressed(kDismissCall))) {
        dismissed = g_card.kind == Alert::Ringing;
        if (dismissed)
            send(Input::Key, kVolumeDown);
        show_card(Alert::None, {}, 0);
    }

    const bool ringing = g_card.kind == Alert::Ringing;
    static Hold answer, hang_up;
    if (answer.update(now, ringing, pressed(kAnswerCall)))
        send(Input::Key, kAnswer);
    if (hang_up.update(now, ringing || g_in_call, pressed(kDeclineCall)))
        send(Input::Key, kHangUp);
}

// --- the cards at the top right (from the add-on's on_overlay) ---------------

struct Shown {
    float scale = 0; // that it was made for
    float w = 0, h = 0, dot_x = 0, dot_y = 0, dot_r = 0;
    OverlayTexture texture;
};
enum Text { Off, Control, Watch, Hidden, NoLink, kTexts };
Shown g_shown[kTexts], g_shown_card;

void make_shown(Shown& s, const std::vector<std::string>& lines, float scale, bool warn)
{
    overlay_free_texture(s.texture);
    s.scale = scale;
    const Label label = make_label(lines, scale, warn);
    s.texture = overlay_make_texture(label.w, label.h, label.pixels.data());
    if (!s.texture.id) {
        static bool told = false;
        if (!told) {
            told = true;
            log_line("overlay: cannot make a card");
        }
    }
    s.w = float(label.w);
    s.h = float(label.h);
    s.dot_x = label.dot_x;
    s.dot_y = label.dot_y;
    s.dot_r = label.dot_r;
}

// A card on the screen: it comes in from the right, and moves up when an older card goes away.
struct Slot {
    CardSpot spot;
    float y = -1;
    uint64_t at = 0;

    void draw(const Shown& s, float width, float lines, uint64_t now, uint64_t until, uint32_t dot)
    {
        const float top =
            spot.hold(LONG64(now), (s.h + kCardGap * s.scale) / lines, kCardEdge * s.scale / lines) * lines;
        y = y < 0 ? top : y + (top - y) * (1 - std::exp(-float(std::min<uint64_t>(now - at, 100)) * 0.022f));
        at = now;
        const float in = std::min(1.0f, float(now - uint64_t(spot.since)) / 250), late = (1 - in) * (1 - in) * (1 - in);
        const float seen = until ? std::min(in, float(until > now ? until - now : 0) / 300) : in;
        const float left = std::floor(width - s.w - (kCardEdge - 36 * late) * s.scale), up = std::floor(y + 0.5f);
        ImDrawList* const list = ImGui::GetBackgroundDrawList();
        if (s.texture.id)
            list->AddImage(ImTextureID(s.texture.id), ImVec2(left, up), ImVec2(left + s.w, up + s.h), ImVec2(0, 0),
                           ImVec2(1, 1), IM_COL32(255, 255, 255, int(seen * 255)));
        if (dot)
            list->AddCircleFilled(ImVec2(left + s.dot_x, up + s.dot_y), s.dot_r, dot);
    }
    void leave()
    {
        spot.leave();
        y = -1;
    }
};

void draw_cards(float width, float height)
{
    static Slot status, alert;
    const uint64_t now = GetTickCount64();
    const bool label = g_open || now < g_label_until, card = g_card.kind != Alert::None;
    if (!label)
        status.leave();
    if (!card)
        alert.leave();
    if (!label && !card)
        return;
    const float lines = height / 1080, scale = lines * std::min(1.0f, width / lines / 1536);
    if (g_new_buttons)
        for (Shown& s : g_shown)
            s.scale = 0; // the texts name the buttons: make them again
    g_new_buttons = false;
    if (label) {
        const Text text = g_switch.hidden                                   ? Hidden
                          : g_switch.android && !(g_link && g_link->live()) ? NoLink
                          : g_switch.control                                ? Control
                          : g_switch.android                                ? Watch
                                                                            : Off;
        Shown& s = g_shown[text];
        if (s.scale != scale) {
            const std::string hide = hint(kHide, "HIDE", "");
            const std::vector<std::string> texts[kTexts] = {
                {"Vice-Versa", "", hint(kPhone, "YOUR PHONE") + hide},
                {"Vice-Versa", "The mouse moves on your phone", hint(kMouse, "MOUSE TO THE GAME") + hide},
                {"Vice-Versa", "The mouse moves in the game", hint(kMouse, "MOUSE TO THE PHONE") + hide},
                {"Vice-Versa is hidden", "No calls and no messages show", hint(kHide, "SHOW AGAIN", "")},
                {"No phone is linked", "Start the phone link program"}};
            make_shown(s, texts[text], scale, text == NoLink);
        }
        // Blinks while the real phone shows: pink if the mouse controls it, red if not.
        const uint32_t dot = now % 1000 >= 500    ? 0
                             : text == Control ? IM_COL32(255, 61, 139, 255)
                             : text == Watch   ? IM_COL32(255, 48, 48, 200)
                                               : 0;
        status.draw(s, width, lines, now, g_open ? 0 : g_label_until, dot);
    }
    if (card) {
        static uint32_t made = 0;
        if (made != g_card.number || g_shown_card.scale != scale)
            make_shown(g_shown_card, g_card.lines, scale, false);
        if (made != g_card.number && g_card.kind == Alert::Message)
            alert.leave(); // each message comes in as a new card
        made = g_card.number;
        alert.draw(g_shown_card, width, lines, now, g_card.until, 0);
    }
}

} // namespace

void real_phone_init(const std::string& ini) noexcept
{
    g_ini = ini;
    overlay_set_draw(&draw_cards);
    g_link = open_link();
    if (g_link)
        g_link->game = GetCurrentProcessId();
    else
        log_line("link: cannot open the shared memory (error %lu)", GetLastError());
}

Link* real_phone_link() noexcept
{
    return g_link;
}

PhoneFrame real_phone_frame(uint32_t frame, bool open, HWND game_window, GameMenu* menu) noexcept
{
    PhoneFrame out{};
    const HWND front = GetForegroundWindow();
    DWORD owner = 0;
    GetWindowThreadProcessId(front, &owner);
    const bool focus = owner == GetCurrentProcessId() && !game_input::g_menu_open;
    const auto pressed = [&](Action a) {
        return focus && g_keys.held(a, [](int k) { return (GetAsyncKeyState(k) & 0x8000) != 0; });
    };

    const PhoneSwitch before = g_switch;
    const uint64_t now = GetTickCount64();
    g_open = open;
    update_buttons(now);
    g_switch.update(now, open, pressed(kPhone), pressed(kMouse), pressed(kHide));
    // The phone menu app was closed (1) or opened (2) on the real phone: the game follows.
    if (menu) {
        const uint32_t request = menu->request.exchange(0);
        if (request && open && !g_switch.hidden) {
            g_switch.android = g_switch.control = request == 1;
            log_line("menu: the phone menu app asks for %s",
                     request == 1 ? "the real phone" : "the game's menu");
        }
    }
    out.fresh = g_switch.android && !before.android;
    out.android = g_switch.android;
    if (menu)
        menu->android = g_switch.android ? 1u : 0u;
    app_buttons_frame(menu, now, open && !g_switch.android && !g_switch.hidden);
    if (before.android != g_switch.android || before.hidden != g_switch.hidden ||
        before.control != g_switch.control)
        log_line("frame %u: %s%s%s", frame, g_switch.android ? "the real phone" : "the game's phone",
                 g_switch.control ? " with control" : "", g_switch.hidden ? " (hidden)" : "");

    // If the link ends or the window loses the focus, the game has the mouse back at once.
    const bool capture = g_switch.control && focus && g_link && g_link->live();
    static uint64_t released = 0;
    if (game_input::g_menu_open)
        watch_window(owner == GetCurrentProcessId() ? front : game_window);
    if (capture) {
        watch_window(focus ? front : game_window);
        released = now;
    }
    if (capture != g_capture)
        log_line("the mouse goes to the %s (button hook %d, raw mouse hook %d)",
                 capture ? "real phone" : "game", game_input::g_key.load() != nullptr,
                 game_input::g_raw.load() != nullptr);
    g_capture = capture;
    use_phone(capture, owner == GetCurrentProcessId() ? front : game_window);
    {
        static uint64_t report = 0;
        if (capture && now >= report) {
            if (report)
                input_block_report();
            report = now + 5000;
        } else if (!capture) {
            report = 0;
        }
    }
    if (game_input::g_block || capture)
        game_input::g_block = capture || (focus && now - released < 1500 && still_held());

    if (before.hidden != g_switch.hidden)
        g_label_until = now + 3000;
    update_alerts(now, pressed);

    static bool linked = false;
    const bool live = g_link && g_link->live();
    if (live != linked)
        log_line("phone link %s", live ? "works" : "is off");
    linked = live;
    return out;
}

} // namespace vrp
