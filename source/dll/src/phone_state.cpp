#include "phone_state.h"
#include "ringtone_sound.h"

#include "log.h"
#include "safe_mem.h"
#include "text_labels.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <MinHook.h>

#include <cstddef>
#include <cstring>

namespace vrp {
namespace {

// ---------------------------------------------------------------------------
// 1.0.2.1 addresses (RVAs) and hashes. Source: VISE core/src/game_ui.cpp and
// docs/re-deep/phone-*.md.

constexpr uint32_t kRvaRegisterObject = 0x044CCEE0u;   // _REGISTER_OBJECT
constexpr uint32_t kRvaUnregisterObject = 0x044CE460u; // _DATABINDING_UNREGISTER_OBJECT
constexpr uint32_t kRvaNotifyField = 0x044CC9A0u;      // _EVENTS_UI_NOTIFY_FIELD_CHANGED
constexpr uint32_t kRvaPeekEvent = 0x044CCBA0u;        // generic UI event peek

// AUDIO::_AUDIO_SOUNDBANK_SOUND_* (VISE profiles/natives.1.0.2.1.json). The phone script
// plays its ringtone with these: CREATE(bank, cue hash, options) -> sound id, PLAY(id),
// STOP(id, 0), CLEANUP(id). Their bytes are not checked: MinHook reads the instructions.
constexpr uint32_t kRvaSoundCreate = 0x04BF1FC0u;
constexpr uint32_t kRvaSoundPlay = 0x04BF2140u;
constexpr uint32_t kRvaSoundStop = 0x04BF2340u;
constexpr uint32_t kRvaSoundCleanup = 0x04BF1F70u;
constexpr uint32_t kCueRing = 0xE078DA14u;         // phone_default_ring
constexpr uint32_t kCueNotification = 0x175D347Au; // notification

constexpr char kBytesRegister[] = "56 48 83 EC 30 83 79 10 00 48 89 CE 0F 88 89 00 00 00";
constexpr char kBytesUnregister[] = "56 48 83 EC 30 83 79 10 00 48 89 CE 78 7F";
constexpr char kBytesNotifyField[] = "56 57 48 83 EC 28 83 79 10 00 48 89 CE 78 28";
constexpr char kBytesPeek[] = "56 57 48 83 EC 28 83 79 10 00 48 89 CE 78 35";

// Registration names and class hashes (class hash at [object] + 0x18).
constexpr uint32_t kNameHome = 0x5AF9E133u;      // UiHomeScreenApp
constexpr uint32_t kClassHome = 0x910D6A0Fu;
constexpr uint32_t kNameContacts = 0xC863AC9Eu;  // UiContactsApp
// class 0x3EE8D224
constexpr uint32_t kNameCall = 0xDD4396C6u;      // UiCallScreen
constexpr uint32_t kClassCall = 0x15D17818u;
constexpr uint32_t kNameMessenger = 0xFACE6FBEu; // text messenger app
// class 0xCBA665B2
constexpr uint32_t kNameSocial = 0xAFA03EAFu;    // social app
// class 0x09D28E26
constexpr uint32_t kNamePhoneRender = 0xDBC891B6u; // UiCellphoneApplicationBase

// Home fields (offsets from object + 8).
constexpr uint64_t kHomeGrid = 0x28u;        // _homeScreenDynamicAppList
constexpr uint64_t kHomeGridAlt = 0x30u;     // seen on some AMD runners
constexpr uint64_t kHomeInputs = 0x40u;      // _enableInputs (u8)
constexpr uint64_t kHomeFocusedLabel = 0x44u;// _appHomeScreenFocusedAppLabel (u32)
constexpr uint64_t kHomeShowAppName = 0x90u; // _showAppName (u8)
constexpr uint64_t kHomeFocusedIndex = 0x9Cu;// _focusedIndex (u32)
constexpr uint64_t kHomeFieldsEnd = 0xA0u;

// Grid list layout.
constexpr uint64_t kListStorage = 0x8u;
constexpr uint64_t kListCount = 0x10u;
constexpr uint64_t kArrayLength = 0x8u;
constexpr uint64_t kArrayRoom = 0xCu;
constexpr uint64_t kArrayElements = 0x28u;
constexpr uint64_t kWrapperItem = 0x8u;
constexpr uint32_t kClassWrapper = 0x3300F2B0u;
constexpr uint32_t kClassTile = 0x5E564F80u;
constexpr uint32_t kGridMax = 64u;

// Call screen fields (offsets from object + 8).
constexpr uint64_t kCallCaller = 0x30u;  // _callerNameLabel (8-byte slot)
constexpr uint64_t kCallStatus = 0x38u;  // _callStatusLabel
constexpr uint64_t kCallIcon = 0x40u;    // _callIconTiledTextureId
constexpr uint64_t kCallBackground = 0x48u; // _backgroundTiledTextureId
constexpr uint64_t kCallOnCall = 0x50u;  // _isOnCall (u8)
constexpr uint64_t kCallFieldsEnd = 0x58u;

// Notifications (VISE docs/re-deep/phone-sms-notifs-1021.md). Offsets here
// are from the object start (class pointer included).
constexpr uint32_t kNameNotices = 0x82EA56E5u;   // UiNotificationsDataProvider
constexpr uint32_t kClassNotices = 0x16978FA7u;
constexpr uint32_t kClassCondensed = 0x4C7E4923u; // CondensedMessage
constexpr uint32_t kClassBody = 0xCC2E90B3u;      // notification body
constexpr uint32_t kClassMessengerBody = 0xF1D96BC4u; // messenger body (label at +0x10)
constexpr uint32_t kClassSmsBody = 0x903CFEBBu;   // SMS body seen in game (label at +0x14)
constexpr uint64_t kProvShowCaption = 0x0Eu;   // bool
constexpr uint64_t kProvCaptionText = 0x10u;   // u32
constexpr uint64_t kProvHasNotices = 0x22u;    // bool
constexpr uint64_t kProvList = 0x28u;          // _simpleNotificationDataList
constexpr uint64_t kProvEnd = 0x30u;
constexpr uint64_t kCondUid = 0x08u;           // u32
constexpr uint64_t kCondHeaderType = 0x10u;    // u32
constexpr uint64_t kCondHeaderText = 0x14u;    // u32 label
constexpr uint64_t kCondHeaderRef = 0x18u;     // text reference
constexpr uint64_t kCondUnread = 0x20u;        // bool
constexpr uint64_t kCondBodies = 0x28u;        // _dynamicContentList
constexpr uint64_t kCondAppIcon = 0x30u;       // u64
constexpr uint64_t kCondContactIcon = 0x38u;   // u64
constexpr uint64_t kBodyPrimaryText = 0x14u;   // u32 label
constexpr uint64_t kBodyPrimaryRef = 0x18u;    // text reference
constexpr uint64_t kMessengerBodyLabel = 0x10u;
constexpr uint32_t kMaxListItems = 32u;

// Cellphone event channel and record types.
constexpr uint32_t kChannelCellphone = 0xC44A10D7u;
constexpr uint32_t kEventFocus = 0x984750E7u;
constexpr uint32_t kEventFocusLost = 0xDA4D50F6u;
constexpr uint32_t kEventSelect = 0xB841988Cu;
constexpr uint32_t kParamLaunch = 0xE15DE0A1u;

// ---------------------------------------------------------------------------

using NativeFn = void (*)(void*, void*);
NativeFn g_orig_register = nullptr;
NativeFn g_orig_unregister = nullptr;
NativeFn g_orig_notify = nullptr;
NativeFn g_orig_peek = nullptr;
NativeFn g_orig_sound_create = nullptr;
NativeFn g_orig_sound_play = nullptr;
NativeFn g_orig_sound_stop = nullptr;
NativeFn g_orig_sound_cleanup = nullptr;

CRITICAL_SECTION g_cs;
bool g_cs_ready = false;

PhoneState g_state{};          // under g_cs

struct Tracked {
    uint64_t object;    // native object pointer (class pointer at +0); the GC can move it
    uint64_t class_ptr; // class descriptor pointer (does not move)
    uint32_t name;
    uint32_t klass;
};
constexpr uint32_t kMaxTracked = 256u;
Tracked g_tracked[kMaxTracked];
uint32_t g_tracked_count = 0u;

uint64_t g_home = 0u;        // home object + 8
uint64_t g_grid_offset = kHomeGrid;
uint64_t g_call = 0u;        // call screen object + 8 while a call is shown
uint64_t g_call_object = 0u; // last call screen seen (it stays registered)
uint32_t g_peeks = 0u;

struct LastEvent {
    uint64_t record;
    uint32_t type, index, hash;
    bool valid;
};
LastEvent g_last_event{};

struct Lock {
    Lock() noexcept { EnterCriticalSection(&g_cs); }
    ~Lock() noexcept { LeaveCriticalSection(&g_cs); }
};

const char* name_of(uint32_t name) noexcept
{
    switch (name) {
    case kNameHome: return "UiHomeScreenApp";
    case kNameContacts: return "UiContactsApp";
    case kNameCall: return "UiCallScreen";
    case kNameMessenger: return "WhatUp (messages)";
    case 0x09D92F7Eu: return "Weather";
    case kNameSocial: return "Social";
    case kNamePhoneRender: return "UiCellphoneApplicationBase";
    case kNameNotices: return "UiNotificationsDataProvider";
    default: return "?";
    }
}

void push_event(uint32_t kind, uint32_t a, uint32_t b = 0u, uint32_t c = 0u) noexcept
{
    Event& e = g_state.events[g_state.event_write % kMaxEvents];
    e.time_ms = GetTickCount64();
    e.kind = kind;
    e.a = a;
    e.b = b;
    e.c = c;
    ++g_state.event_write;
}

template <class T>
void set(T& field, T value) noexcept
{
    field = value;
}

bool cell_args(void* cell, uint64_t* args, uint32_t count) noexcept
{
    uint64_t array = 0u;
    if (!rd(reinterpret_cast<uint64_t>(cell), array) || array == 0u)
        return false;
    return safe_copy(args, reinterpret_cast<const void*>(array), count * sizeof(uint64_t));
}

bool class_hash_of(uint64_t object, uint32_t& out) noexcept
{
    uint64_t klass = 0u;
    return rd(object, klass) && klass != 0u && rd(klass + 0x18u, out);
}

// ---------------------------------------------------------------------------
// Tracked UI objects

void rebuild_screens() noexcept
{
    uint32_t n = 0u;
    for (uint32_t i = 0; i < g_tracked_count && n < kMaxScreens; ++i)
        g_state.screens[n++] = {g_tracked[i].name, g_tracked[i].klass};
    for (uint32_t i = n; i < kMaxScreens; ++i)
        g_state.screens[i] = {};
    set(g_state.screen_count, n);
}

void track(uint64_t object, uint32_t name, uint32_t klass) noexcept
{
    uint64_t class_ptr = 0u;
    rd(object, class_ptr);
    for (uint32_t i = 0; i < g_tracked_count; ++i) {
        if (g_tracked[i].object == object) {
            if (g_tracked[i].name != name || g_tracked[i].klass != klass) {
                g_tracked[i].name = name;
                g_tracked[i].klass = klass;
                g_tracked[i].class_ptr = class_ptr;
                rebuild_screens();
            }
            return;
        }
    }
    if (g_tracked_count < kMaxTracked) {
        g_tracked[g_tracked_count++] = {object, class_ptr, name, klass};
        rebuild_screens();
    }
}

bool untrack(uint64_t object, Tracked& removed) noexcept
{
    int found = -1;
    for (uint32_t i = 0; i < g_tracked_count && found < 0; ++i) {
        if (g_tracked[i].object == object)
            found = static_cast<int>(i);
    }
    if (found < 0) {
        // Moved since we last saw it: match by class, if only one has it.
        uint64_t class_ptr = 0u;
        if (rd(object, class_ptr) && class_ptr) {
            int matches = 0;
            for (uint32_t i = 0; i < g_tracked_count; ++i) {
                if (g_tracked[i].class_ptr == class_ptr) {
                    found = static_cast<int>(i);
                    ++matches;
                }
            }
            if (matches != 1)
                found = -1;
        }
    }
    if (found < 0)
        return false;
    removed = g_tracked[found];
    g_tracked[found] = g_tracked[--g_tracked_count];
    rebuild_screens();
    return true;
}

// ---------------------------------------------------------------------------
// Home screen

// The home's tiles as they were the last time it closed: an app opened while the
// home went unseen is still known by them.
AppTile g_last_apps[kMaxApps]{};
uint32_t g_last_app_count = 0u;
bool g_assumed_open = false;    // the phone is out by its input, with no home seen
uint64_t g_last_peek_ms = 0u;   // the phone's last input event (peek)
constexpr uint64_t kAssumedOpenFor = 1500u; // ms with no input: an assumed phone is away

void clear_apps() noexcept
{
    if (g_state.app_count) {
        g_last_app_count = g_state.app_count < kMaxApps ? g_state.app_count : kMaxApps;
        for (uint32_t i = 0; i < kMaxApps; ++i)
            g_last_apps[i] = g_state.apps[i];
    }
    for (uint32_t i = 0; i < kMaxApps; ++i)
        g_state.apps[i] = {};
    set(g_state.app_count, 0u);
    set(g_state.apps_with_dot, 0u);
}

bool grid_valid(uint64_t field, uint64_t& storage, uint32_t& count) noexcept
{
    uint64_t list = 0u, klass = 0u;
    uint32_t length = 0u, room = 0u, kind = 0u;
    uint64_t first = 0u;
    if (!rd(field, list) || list == 0u || (list & 7u) != 0u ||
        !rd(list + kListStorage, storage) || storage == 0u || (storage & 7u) != 0u ||
        !rd(list + kListCount, count) || !rd(storage + kArrayLength, length) ||
        !rd(storage + kArrayRoom, room) || count > length || length > room || room > kGridMax)
        return false;
    if (count == 0u)
        return true;
    // The first element must be a grid wrapper.
    return rd(storage + kArrayElements, first) && first != 0u && rd(first, klass) && klass &&
           rd(klass + 0x18u, kind) && kind == kClassWrapper;
}

void read_grid() noexcept
{
    uint64_t storage = 0u;
    uint32_t count = 0u;
    if (!grid_valid(g_home + g_grid_offset, storage, count)) {
        const uint64_t other = (g_grid_offset == kHomeGrid) ? kHomeGridAlt : kHomeGrid;
        if (!grid_valid(g_home + other, storage, count))
            return;
        g_grid_offset = other;
        log_line("phone: app grid found at home+0x%llX", static_cast<unsigned long long>(other));
    }

    AppTile tiles[kMaxApps]{};
    uint32_t n = 0u, dots = 0u;
    for (uint32_t i = 0; i < count && n < kMaxApps; ++i) {
        uint64_t wrapper = 0u, item = 0u;
        uint32_t kind = 0u;
        if (!rd(storage + kArrayElements + i * 8u, wrapper) || !wrapper ||
            !rd(wrapper + kWrapperItem, item) || !item || !class_hash_of(item, kind) ||
            kind != kClassTile)
            return; // half-built grid: try again later
        const uint64_t f = item + 8u;
        AppTile& t = tiles[n++];
        if (!rd(f + 0x0u, t.app_id) || !rd(f + 0x4u, t.label_hash) || !rd(f + 0x8u, t.icon_key) ||
            !rd(f + 0x10u, t.dot) || !rd(f + 0x11u, t.enabled) || !rd(f + 0x12u, t.pulse))
            return;
        if (t.dot)
            ++dots;
    }

    // During a call the home object shows another list of tiles without
    // names; keep the real home grid instead of replacing it.
    bool any_label = n == 0u;
    for (uint32_t i = 0; i < n; ++i)
        any_label = any_label || tiles[i].label_hash != 0u;
    if (!any_label)
        return;

    // Events for apps that changed since the last read of this grid.
    for (uint32_t i = 0; i < n; ++i) {
        for (uint32_t j = 0; j < g_state.app_count; ++j) {
            const AppTile& old = g_state.apps[j];
            if (old.app_id != tiles[i].app_id)
                continue;
            if (old.dot != tiles[i].dot)
                push_event(kEvNotificationDot, tiles[i].app_id, tiles[i].dot);
            if (old.enabled != tiles[i].enabled)
                push_event(kEvAppEnabled, tiles[i].app_id, tiles[i].enabled);
            break;
        }
    }
    if (n != g_state.app_count || std::memcmp(tiles, g_state.apps, sizeof(tiles)) != 0) {
        std::memcpy(g_state.apps, tiles, sizeof(tiles));
        g_state.app_count = n;
        g_state.apps_with_dot = dots;
    }
}

void read_home() noexcept
{
    if (!g_home)
        return;
    uint8_t inputs = 0u, show = 0u;
    uint32_t label = 0u, index = 0u;
    if (rd(g_home + kHomeInputs, inputs) && inputs <= 1u &&
        inputs != static_cast<uint8_t>(g_state.inputs_enabled)) {
        g_state.inputs_enabled = inputs;
        push_event(kEvInputs, inputs);
    }
    if (rd(g_home + kHomeShowAppName, show) && show <= 1u)
        set(g_state.show_app_name, static_cast<uint32_t>(show));
    if (rd(g_home + kHomeFocusedIndex, index))
        set(g_state.focused_index, index);
    if (rd(g_home + kHomeFocusedLabel, label) && label != g_state.focused_label_hash) {
        g_state.focused_label_hash = label;
        text_label_words(label, g_state.focused_label, kTextMax);
    }
    read_grid();
}

bool is_home_tile(uint32_t app_id, uint32_t* label = nullptr) noexcept
{
    if (app_id == 0u)
        return false;
    for (uint32_t i = 0; i < g_state.app_count && i < kMaxApps; ++i) {
        if (g_state.apps[i].app_id == app_id) {
            if (label)
                *label = g_state.apps[i].label_hash;
            return true;
        }
    }
    if (g_home)
        return false;
    for (uint32_t i = 0; i < g_last_app_count; ++i) {
        if (g_last_apps[i].app_id == app_id) {
            if (label)
                *label = g_last_apps[i].label_hash;
            return true;
        }
    }
    return false;
}

// The phone's input shows its home or an app while the home went unseen: it is out.
void assume_open(const char* why) noexcept
{
    if (g_home || g_state.phone_open)
        return;
    g_assumed_open = true;
    set(g_state.phone_open, 1u);
    push_event(kEvPhoneOpened, 0u);
    log_line("phone: opened (assumed: %s; its home was not seen)", why);
}

void preview(uint32_t cue, int32_t id) noexcept; // a ringtone tried in Settings

void leave_app() noexcept
{
    if (g_state.current_app_id == 0u)
        return;
    push_event(kEvAppClosed, g_state.current_app_id);
    log_line("phone: app closed 0x%08X '%s'", g_state.current_app_id, g_state.current_app_label);
    if (g_state.preview_cue)
        preview(0u, -1);
    g_state.current_app_id = 0u;
    g_state.current_app_label_hash = 0u;
    g_state.focused_text_hash = 0u;
    g_state.focused_text[0] = '\0';
    g_state.current_app_label[0] = '\0';
}

void enter_app(uint32_t app_id) noexcept
{
    uint32_t label = 0u;
    if (!is_home_tile(app_id, &label) || app_id == g_state.current_app_id)
        return;
    leave_app();
    g_state.current_app_id = app_id;
    g_state.current_app_label_hash = label;
    text_label_words(label, g_state.current_app_label, kTextMax);
    push_event(kEvAppOpened, app_id);
    log_line("phone: app opened 0x%08X '%s'", app_id, g_state.current_app_label);
}

void call_closed() noexcept;
void read_call_fields_only(uint64_t screen) noexcept;

void home_closed() noexcept
{
    g_home = 0u;
    g_assumed_open = false;
    set(g_state.phone_open, 0u);
    set(g_state.inputs_enabled, 0u);
    set(g_state.focused_label_hash, 0u);
    set(g_state.focused_app_id, 0u);
    set(g_state.home_focus_app_id, 0u);
    g_state.focused_label[0] = '\0';
    leave_app();
    clear_apps();
    // The call screen stays registered after the phone goes away, so a call
    // shown on the phone ends with it (provisional until a hang-up event is known).
    if (g_call)
        call_closed();
    push_event(kEvPhoneClosed, 0u);
    log_line("phone: closed");
}

// ---------------------------------------------------------------------------
// Call screen

uint64_t g_status_raw_seen = 0u;
uint32_t g_announced_caller = 0u;
uint64_t g_announced_icon = 0u;
uint64_t g_connected_ms = 0u;
constexpr uint64_t kPlaceholderIcon = 0x54632661C87478B8ull; // set before the real one
uint8_t g_call_on_call_seen = 0xFFu;

bool plausible_pointer(uint64_t p) noexcept
{
    return p >= 0x10000u && (p >> 47) == 0u && (p & 7u) == 0u;
}

// UI text reference (seen in UiCallScreen _callerNameLabel/_callStatusLabel):
// ref is a 0x20-byte box whose +0x18 points at a text value. In the value,
// the qword at +0x28 holds a 32-bit payload in its low half and a kind tag in
// its top byte; kind 4 = text label hash. Other kinds (for example the call
// timer, which is built from a format) are reported but not decoded yet.
constexpr uint32_t kTextKindLabel = 4u;

bool read_text_value(uint64_t ref, uint32_t& kind, uint32_t& payload) noexcept
{
    uint64_t value = 0u, word = 0u;
    if (!plausible_pointer(ref) || !rd(ref + 0x18u, value) || !plausible_pointer(value) ||
        !rd(value + 0x28u, word))
        return false;
    kind = static_cast<uint32_t>(word >> 56);
    payload = static_cast<uint32_t>(word);
    return true;
}

void dump_bytes(const char* what, uint64_t at, std::size_t size) noexcept
{
    uint8_t bytes[96]{};
    if (size > sizeof(bytes))
        size = sizeof(bytes);
    if (!safe_copy(bytes, reinterpret_cast<const void*>(at), size)) {
        log_line("dump: %s 0x%016llX not readable", what, static_cast<unsigned long long>(at));
        return;
    }
    for (std::size_t row = 0; row < size; row += 32u) {
        char hex[32 * 3 + 1]{};
        char text[33]{};
        for (std::size_t i = 0; i < 32u && row + i < size; ++i) {
            static const char digits[] = "0123456789ABCDEF";
            const uint8_t b = bytes[row + i];
            hex[i * 3] = digits[b >> 4];
            hex[i * 3 + 1] = digits[b & 15];
            hex[i * 3 + 2] = ' ';
            text[i] = (b >= 32 && b < 127) ? static_cast<char>(b) : '.';
        }
        log_line("dump: %s +0x%02zX: %s| %s", what, row, hex, text);
    }
}

// Dumps a text reference and what its pointers lead to, to learn the layout.
void dump_reference(const char* what, uint64_t ref) noexcept
{
    dump_bytes(what, ref, 96u);
    for (uint32_t off = 0x18u; off <= 0x28u; off += 8u) {
        uint64_t inner = 0u;
        if (!rd(ref + off, inner) || !plausible_pointer(inner))
            continue;
        char name[48];
        wsprintfA(name, "%s [+0x%X]", what, off);
        dump_bytes(name, inner, 96u);
    }
}

void read_call() noexcept
{
    if (!g_call)
        return;
    uint64_t caller = 0u, status = 0u, icon = 0u, background = 0u;
    uint8_t on_call = 0u;
    if (!rd(g_call + kCallCaller, caller) || !rd(g_call + kCallStatus, status) ||
        !rd(g_call + kCallIcon, icon) || !rd(g_call + kCallBackground, background) ||
        !rd(g_call + kCallOnCall, on_call))
        return;

    // When a call is answered the game clears every field for a moment and
    // fills them again: keep the caller through that, only follow _isOnCall.
    const bool cleared = caller == 0u && status == 0u && icon == 0u && background == 0u;

    // A label slot holds a 32-bit hash; a value with upper bits set is a
    // script heap reference instead (no hash to look up).
    const uint32_t caller_hash = (caller >> 32) == 0u ? static_cast<uint32_t>(caller) : 0u;
    const uint32_t status_hash = (status >> 32) == 0u ? static_cast<uint32_t>(status) : 0u;

    if (caller != g_state.caller_raw || status != g_status_raw_seen ||
        icon != g_state.caller_icon || on_call != g_call_on_call_seen) {
        log_line("call: fields caller=0x%016llX status=0x%016llX icon=0x%016llX "
                 "background=0x%016llX on_call=%u",
                 static_cast<unsigned long long>(caller), static_cast<unsigned long long>(status),
                 static_cast<unsigned long long>(icon), static_cast<unsigned long long>(background),
                 on_call);
        g_status_raw_seen = status;
        g_call_on_call_seen = on_call;
    }
    if (!cleared) {
    set(g_state.caller_raw, caller);
    set(g_state.call_background, background);
    // Resolve the caller and status: a plain label hash, or a text reference
    // that holds one.
    auto resolve = [](uint64_t raw, uint32_t plain_hash, uint32_t& hash_out, const char* what) {
        hash_out = plain_hash;
        if (plain_hash == 0u && raw != 0u) {
            uint32_t kind = 0u, payload = 0u;
            if (read_text_value(raw, kind, payload)) {
                if (kind == kTextKindLabel)
                    hash_out = payload;
                static uint32_t told_kinds[2] = {0xFFFFFFFFu, 0xFFFFFFFFu};
                uint32_t& told = told_kinds[what[0] == 'c' ? 0 : 1];
                if (told != kind) {
                    told = kind;
                    log_line("call: %s text kind %u payload 0x%08X%s", what, kind, payload,
                             kind == kTextKindLabel ? " (label hash)" : " (not decoded yet)");
                }
            }
        }
    };
    uint32_t caller_label = 0u, status_label = 0u;
    resolve(caller, caller_hash, caller_label, "caller");
    resolve(status, status_hash, status_label, "status");
    if (caller_label != g_state.caller_hash) {
        g_state.caller_hash = caller_label;
        g_state.caller[0] = '\0';
        if (caller_label)
            text_label_words(caller_label, g_state.caller, kTextMax);
    }
    if (status_label != g_state.status_hash) {
        g_state.status_hash = status_label;
        g_state.status[0] = '\0';
        if (status_label)
            text_label_words(status_label, g_state.status, kTextMax);
    }
    // Announce the caller once both the name and the final icon are known
    // (the game sets a placeholder icon first).
    if (icon != g_state.caller_icon) {
        g_state.caller_icon = icon;
    }
    if (g_state.caller_hash != 0u &&
        (g_state.caller_hash != g_announced_caller || icon != g_announced_icon) &&
        icon != kPlaceholderIcon) {
        g_announced_caller = g_state.caller_hash;
        g_announced_icon = icon;
        push_event(kEvCallCaller, g_state.caller_hash, static_cast<uint32_t>(icon),
                   static_cast<uint32_t>(icon >> 32));
    }
    }
    static char logged_caller[kTextMax], logged_status[kTextMax];
    if (std::strcmp(logged_caller, g_state.caller) != 0 ||
        std::strcmp(logged_status, g_state.status) != 0) {
        std::memcpy(logged_caller, g_state.caller, kTextMax);
        std::memcpy(logged_status, g_state.status, kTextMax);
        log_line("call: text caller='%s' status='%s'", g_state.caller, g_state.status);
    }

    const uint32_t state = on_call ? kCallConnected : kCallRinging;
    if (state == kCallConnected && g_connected_ms != 0u)
        set(g_state.call_seconds, static_cast<uint32_t>((GetTickCount64() - g_connected_ms) / 1000u));
    if (state != g_state.call_state) {
        g_state.call_state = state;
        g_connected_ms = state == kCallConnected ? GetTickCount64() : 0u;
        g_state.call_seconds = 0u;
        push_event(state == kCallConnected ? kEvCallConnected : kEvCallRinging,
                   g_state.caller_hash, g_state.status_hash);
        log_line("call: %s caller=0x%08X '%s' status=0x%08X '%s' icon=0x%016llX",
                 state == kCallConnected ? "connected" : "ringing", g_state.caller_hash,
                 g_state.caller,
                 g_state.status_hash, g_state.status, static_cast<unsigned long long>(icon));
    }
}

void read_call_fields_only(uint64_t screen) noexcept
{
    uint64_t caller = 0u, status = 0u, icon = 0u;
    uint8_t on_call = 0u;
    if (rd(screen + kCallCaller, caller) && rd(screen + kCallStatus, status) &&
        rd(screen + kCallIcon, icon) && rd(screen + kCallOnCall, on_call))
        log_line("call: idle screen changed caller=0x%016llX status=0x%016llX icon=0x%016llX "
                 "on_call=%u",
                 static_cast<unsigned long long>(caller), static_cast<unsigned long long>(status),
                 static_cast<unsigned long long>(icon), on_call);
}

void call_closed() noexcept
{
    g_call = 0u;
    set(g_state.call_screen_open, 0u);
    g_announced_caller = 0u;
    g_announced_icon = 0u;
    g_connected_ms = 0u;
    g_state.call_seconds = 0u;
    if (g_state.call_state != kCallNone) {
        g_state.call_state = kCallNone;
        push_event(kEvCallEnded, g_state.caller_hash);
        log_line("call: ended caller=0x%08X '%s'", g_state.caller_hash, g_state.caller);
    }
    // The last caller stays readable until the next call.
}

// ---------------------------------------------------------------------------
// Notifications

uint64_t g_notices = 0u;        // UiNotificationsDataProvider object
uint64_t g_last_notice_scan = 0u;

// Objects held by a UI list (wrapper +0x08 -> object). Stops at a bad entry.
uint32_t read_list_objects(uint64_t list, uint64_t* out, uint32_t max) noexcept
{
    uint64_t storage = 0u;
    uint32_t count = 0u, length = 0u, room = 0u;
    if (!plausible_pointer(list) || !rd(list + kListStorage, storage) ||
        !plausible_pointer(storage) || !rd(list + kListCount, count) ||
        !rd(storage + kArrayLength, length) || !rd(storage + kArrayRoom, room) ||
        count > length || length > room || room > 4096u)
        return 0u;
    uint32_t n = 0u;
    for (uint32_t i = 0; i < count && n < max; ++i) {
        uint64_t wrapper = 0u, object = 0u;
        uint32_t kind = 0u;
        if (!rd(storage + kArrayElements + i * 8u, wrapper) || !plausible_pointer(wrapper) ||
            !class_hash_of(wrapper, kind) || kind != kClassWrapper ||
            !rd(wrapper + kWrapperItem, object) || !plausible_pointer(object))
            break;
        out[n++] = object;
    }
    return n;
}

// Turns a text reference into words: label references are looked up; other
// kinds are dumped once each so their layout can be learned.
void reference_words(uint64_t ref, const char* what, uint32_t& hash, char* out, std::size_t cap)
    noexcept
{
    hash = 0u;
    out[0] = '\0';
    uint32_t kind = 0u, payload = 0u;
    if (!ref || !read_text_value(ref, kind, payload))
        return;
    if (kind == kTextKindLabel) {
        hash = payload;
        text_label_words(payload, out, cap);
        return;
    }
    static uint32_t dumped_kinds[8]{};
    static uint32_t dumped = 0u;
    bool seen = false;
    for (uint32_t i = 0; i < dumped; ++i)
        seen = seen || dumped_kinds[i] == kind + 1u;
    if (!seen && dumped < 8u) {
        dumped_kinds[dumped++] = kind + 1u;
        log_line("notice: %s text kind %u payload 0x%08X (not decoded yet), dump follows", what,
                 kind, payload);
        dump_reference(what, ref);
    }
}

void read_notice(uint64_t cond, Notice& n) noexcept
{
    n = {};
    uint8_t unread = 0u;
    rd(cond + kCondUid, n.uid);
    rd(cond + kCondHeaderType, n.header_type);
    rd(cond + kCondUnread, unread);
    n.unread = unread ? 1u : 0u;
    rd(cond + kCondAppIcon, n.app_icon);
    rd(cond + kCondContactIcon, n.contact_icon);

    uint32_t header = 0u;
    uint64_t header_ref = 0u;
    rd(cond + kCondHeaderText, header);
    rd(cond + kCondHeaderRef, header_ref);
    if (header != 0u) {
        n.header_hash = header;
        text_label_words(header, n.header, sizeof(n.header));
    } else {
        reference_words(header_ref, "header", n.header_hash, n.header, sizeof(n.header));
    }

    uint64_t list = 0u;
    uint64_t bodies[kMaxListItems]{};
    rd(cond + kCondBodies, list);
    const uint32_t count = read_list_objects(list, bodies, kMaxListItems);
    n.body_count = count;
    if (count == 0u)
        return;
    const uint64_t body = bodies[count - 1u]; // newest last (to check in game)
    uint32_t kind = 0u;
    class_hash_of(body, kind);
    if (kind == kClassMessengerBody) {
        uint32_t label = 0u;
        if (rd(body + kMessengerBodyLabel, label) && label) {
            n.body_hash = label;
            text_label_words(label, n.body, sizeof(n.body));
        }
    } else {
        uint32_t label = 0u;
        uint64_t ref = 0u;
        rd(body + kBodyPrimaryText, label);
        rd(body + kBodyPrimaryRef, ref);
        if (label) {
            n.body_hash = label;
            text_label_words(label, n.body, sizeof(n.body));
        } else {
            reference_words(ref, "body", n.body_hash, n.body, sizeof(n.body));
        }
    }
    static bool told_class[2]{};
    const int which = kind == kClassMessengerBody ? 1 : 0;
    if (!told_class[which]) {
        told_class[which] = true;
        log_line("notice: body class 0x%08X (%s)", kind,
                 kind == kClassBody            ? "notification body"
                 : kind == kClassSmsBody       ? "SMS body"
                 : kind == kClassMessengerBody ? "messenger body"
                                               : "unknown");
    }
}

void scan_notices(bool force) noexcept
{
    if (!g_notices)
        return;
    const uint64_t now = GetTickCount64();
    if (!force && now - g_last_notice_scan < 50u)
        return;
    g_last_notice_scan = now;

    uint8_t has = 0u, show_caption = 0u;
    uint32_t caption = 0u;
    if (rd(g_notices + kProvHasNotices, has)) {
        set(g_state.has_notifications, has ? 1u : 0u);
    }
    if (rd(g_notices + kProvShowCaption, show_caption))
        set(g_state.show_caption, show_caption ? 1u : 0u);
    if (rd(g_notices + kProvCaptionText, caption) && caption != g_state.caption_hash) {
        g_state.caption_hash = caption;
        text_label_words(caption, g_state.caption, kTextMax);
        if (caption)
            log_line("notice: caption 0x%08X '%s'", caption, g_state.caption);
    }

    uint64_t list = 0u;
    uint64_t conds[kMaxListItems]{};
    if (!rd(g_notices + kProvList, list))
        return;
    const uint32_t count = read_list_objects(list, conds, kMaxListItems);
    static uint32_t logged_count = 0u;
    if (count != logged_count) {
        logged_count = count;
        log_line("notice: list now holds %u item(s)", count);
    }

    Notice fresh[kMaxNotices]{};
    uint32_t n = 0u;
    for (uint32_t i = 0; i < count && n < kMaxNotices; ++i) {
        uint32_t kind = 0u;
        if (!class_hash_of(conds[i], kind) || kind != kClassCondensed) {
            static bool told = false;
            if (!told) {
                told = true;
                log_line("notice: list item class 0x%08X is not CondensedMessage", kind);
            }
            continue;
        }
        read_notice(conds[i], fresh[n++]);
    }

    // Events: new notices, changed bodies, notices that went away.
    for (uint32_t i = 0; i < n; ++i) {
        const Notice* old = nullptr;
        for (uint32_t j = 0; j < g_state.notice_count; ++j) {
            if (g_state.notices[j].uid == fresh[i].uid)
                old = &g_state.notices[j];
        }
        if (!old) {
            push_event(kEvNotification, fresh[i].uid, fresh[i].header_hash, fresh[i].header_type);
            log_line("notice: new uid=0x%08X type=0x%08X header=0x%08X '%s' unread=%u bodies=%u "
                     "body=0x%08X '%s' app_icon=0x%016llX contact_icon=0x%016llX",
                     fresh[i].uid, fresh[i].header_type, fresh[i].header_hash, fresh[i].header,
                     fresh[i].unread, fresh[i].body_count, fresh[i].body_hash, fresh[i].body,
                     static_cast<unsigned long long>(fresh[i].app_icon),
                     static_cast<unsigned long long>(fresh[i].contact_icon));
        } else if (old->body_count != fresh[i].body_count || old->body_hash != fresh[i].body_hash ||
                   std::strcmp(old->body, fresh[i].body) != 0) {
            push_event(kEvNotificationBody, fresh[i].uid, fresh[i].body_count, fresh[i].body_hash);
            log_line("notice: update uid=0x%08X bodies=%u body=0x%08X '%s'", fresh[i].uid,
                     fresh[i].body_count, fresh[i].body_hash, fresh[i].body);
        }
    }
    for (uint32_t j = 0; j < g_state.notice_count; ++j) {
        bool still = false;
        for (uint32_t i = 0; i < n; ++i)
            still = still || fresh[i].uid == g_state.notices[j].uid;
        if (!still) {
            push_event(kEvNotificationGone, g_state.notices[j].uid);
            log_line("notice: gone uid=0x%08X", g_state.notices[j].uid);
        }
    }
    if (n != g_state.notice_count || std::memcmp(fresh, g_state.notices, sizeof(fresh)) != 0) {
        std::memcpy(g_state.notices, fresh, sizeof(fresh));
        g_state.notice_count = n;
    }
}

// ---------------------------------------------------------------------------
// Moving objects: the script heap is compacted, so an object can change
// address after it registers. A field notify gives the field's current
// address; walking back to the class pointer gives the object's new start.

void relocate(Tracked& t, uint64_t now_at) noexcept
{
    const uint64_t was = t.object;
    if (was == now_at)
        return;
    t.object = now_at;
    static uint32_t logged = 0u;
    if (logged < 40u) {
        ++logged;
        log_line("move: 0x%08X (%s) moved 0x%016llX -> 0x%016llX", t.name, name_of(t.name),
                 static_cast<unsigned long long>(was), static_cast<unsigned long long>(now_at));
    }
    if (g_home && was + 8u == g_home)
        g_home = now_at + 8u;
    if (g_call && was + 8u == g_call)
        g_call = now_at + 8u;
    if (g_call_object && was + 8u == g_call_object)
        g_call_object = now_at + 8u;
    if (g_notices && was == g_notices)
        g_notices = now_at;
}

// Looks like a class descriptor: class hash at +0x18, small local type at +0x1C
// (VISE: descriptors hold the class hash at +0x18 and local type at +0x1C).
bool looks_like_class(uint64_t q) noexcept
{
    uint32_t hash = 0u, local = 0u;
    return plausible_pointer(q) && rd(q + 0x18u, hash) && hash != 0u && rd(q + 0x1Cu, local) &&
           local != 0u && local < 0x10000u;
}

// Fields recently found to belong to no tracked object (skip the walk).
struct NoOwner {
    uint64_t base;
    uint64_t ms;
};
NoOwner g_no_owner[64];
uint32_t g_no_owner_next = 0u;

// Finds the tracked object that holds `field` and updates its address if it
// moved. Walks back to the nearest object header within 0x200 bytes.
void follow_field_owner(uint64_t field) noexcept
{
    // Fast path: inside an object at its known address.
    for (uint32_t i = 0; i < g_tracked_count; ++i) {
        const Tracked& t = g_tracked[i];
        if (field >= t.object && field < t.object + 0x200u) {
            uint64_t class_ptr = 0u;
            if (rd(t.object, class_ptr) && class_ptr == t.class_ptr)
                return;
        }
    }
    const uint64_t now = GetTickCount64();
    const uint64_t key = field & ~0xFFull;
    for (const auto& n : g_no_owner) {
        if (n.base == key && now - n.ms < 2000u)
            return;
    }
    const uint64_t base = field & ~7ull;
    for (uint64_t back = 0; back <= 0x200u; back += 8u) {
        uint64_t q = 0u;
        if (base < back || !rd(base - back, q) || q == 0u)
            continue;
        int match = -1, count = 0;
        for (uint32_t i = 0; i < g_tracked_count; ++i) {
            if (g_tracked[i].class_ptr == q) {
                ++count;
                match = static_cast<int>(i);
            }
        }
        if (match < 0) {
            if (looks_like_class(q))
                break; // the owner is an object we do not track
            continue;
        }
        if (count > 1) {
            // Several objects of this class: prefer one whose old address no
            // longer holds its class (that is the one that moved).
            match = -1;
            for (uint32_t i = 0; i < g_tracked_count; ++i) {
                uint64_t still = 0u;
                if (g_tracked[i].class_ptr == q &&
                    (!rd(g_tracked[i].object, still) || still != q)) {
                    match = static_cast<int>(i);
                    break;
                }
            }
            if (match < 0)
                break; // all still in place: this is another instance
        }
        relocate(g_tracked[match], base - back);
        return;
    }
    g_no_owner[g_no_owner_next] = {key, now};
    g_no_owner_next = (g_no_owner_next + 1u) % 64u;
}

// ---------------------------------------------------------------------------
// Hook bodies (run on the game's script thread, under the fault guard)

struct RegisterCall {
    uint32_t name;
    uint64_t object;
};

void on_register(void* user)
{
    const auto& call = *static_cast<RegisterCall*>(user);
    uint32_t klass = 0u;
    if (call.object == 0u || !class_hash_of(call.object, klass))
        return;
    track(call.object, call.name, klass);

    if (call.name == kNameNotices && klass == kClassNotices) {
        g_notices = call.object;
        set(g_state.notices_provider, 1u);
        log_line("notice: notifications provider registered");
        scan_notices(true);
    } else if (call.name == kNameHome && klass == kClassHome) {
        const uint64_t home = call.object + 8u;
        if (g_assumed_open) {
            g_assumed_open = false;
            log_line("phone: its home is seen now (it was assumed out)");
        }
        if (home != g_home) {
            g_home = home;
            g_state.phone_open = 1u;
            g_state.inputs_enabled = 0u;
            g_state.focused_label_hash = 0u;
            g_state.focused_label[0] = '\0';
            clear_apps();
            push_event(kEvPhoneOpened, call.name);
            log_line("phone: opened (home registered)");
        }
        read_home();
    } else if (call.name == kNameCall && klass == kClassCall) {
        if (g_state.call_state == kCallNone) {
            g_state.caller_hash = 0u;
            g_state.caller[0] = '\0';
            g_state.status_hash = 0u;
            g_state.status[0] = '\0';
            g_state.caller_raw = 0u;
            g_state.caller_icon = 0u;
        }
        g_call = call.object + 8u;
        g_call_object = g_call;
        set(g_state.call_screen_open, 1u);
        push_event(kEvScreenOpened, call.name, klass);
        read_call();
    } else if (call.name == kNameContacts || call.name == kNameMessenger ||
               call.name == kNameSocial || call.name == kNamePhoneRender) {
        // Loaded app screens. They stay registered after the app closes, so
        // they say nothing about what is on screen; only the event is kept.
        push_event(kEvScreenOpened, call.name, klass);
    }
}

void on_unregister(void* user)
{
    const uint64_t object = *static_cast<uint64_t*>(user);
    Tracked removed{};
    const bool known = untrack(object, removed);
    if (known) {
        // Use the name: the object may have moved since we stored it.
        if (removed.name == kNameNotices)
            g_notices = object;
        else if (removed.name == kNameHome && g_home)
            g_home = object + 8u;
        else if (removed.name == kNameCall && g_call)
            g_call = object + 8u;
    }
    if (g_notices && object == g_notices) {
        g_notices = 0u;
        set(g_state.notices_provider, 0u);
        log_line("notice: notifications provider unregistered");
    } else if (g_home && object == g_home - 8u) {
        home_closed();
    } else if (g_call && object == g_call - 8u) {
        call_closed();
        push_event(kEvScreenClosed, kNameCall);
    } else if (known && (removed.name == kNameContacts || removed.name == kNameMessenger ||
                         removed.name == kNameSocial || removed.name == kNamePhoneRender)) {
        push_event(kEvScreenClosed, removed.name);
    }
}

void on_field(void* user)
{
    const uint64_t field = *static_cast<uint64_t*>(user);
    follow_field_owner(field);
    if (g_call && field >= g_call && field < g_call + kCallFieldsEnd)
        read_call();
    else if (!g_call && g_call_object && field >= g_call_object &&
             field < g_call_object + kCallFieldsEnd)
        read_call_fields_only(g_call_object); // diagnostics: a call after the screen was reused
    else if (g_home && field >= g_home && field < g_home + kHomeFieldsEnd)
        read_home();
    scan_notices(g_notices && field >= g_notices && field < g_notices + kProvEnd);
}

struct PeekCall {
    uint64_t record;
    uint64_t result; // pointer to the result slot
};

void on_peek(void* user)
{
    const auto& call = *static_cast<PeekCall*>(user);
    uint64_t has_event = 0u;
    if (!rd(call.result, has_event))
        return;
    ++g_peeks;
    g_last_peek_ms = GetTickCount64();
    if (g_home && (g_peeks % 8u) == 0u)
        read_home(); // notification dots and app availability
    scan_notices(false);
    if (has_event != 1u) {
        g_last_event.valid = false; // queue empty: the next record is new
        return;
    }
    uint32_t record[6]{};
    if (!safe_copy(record, reinterpret_cast<const void*>(call.record), sizeof(record))) {
        return;
    }
    const uint32_t type = record[0], index = record[1], hash = record[2];
    // The script can peek the same record more than once before it pops it.
    if (g_last_event.valid && g_last_event.record == call.record && g_last_event.type == type &&
        g_last_event.index == index && g_last_event.hash == hash) {
        return;
    }
    g_last_event = {call.record, type, index, hash, true};

    if (type == kEventFocus) {
        set(g_state.focused_app_id, hash);
        push_event(kEvFocus, index, hash);
        // Inside apps the focused row's hash is often the label of its text
        // (WhatUp message bodies, conversation and contact rows).
        if (hash != 0u && !is_home_tile(hash) && hash != g_state.focused_text_hash) {
            char words[kTextMax]{};
            if (text_label_words(hash, words, sizeof(words)) && words[0]) {
                g_state.focused_text_hash = hash;
                std::memcpy(g_state.focused_text, words, kTextMax);
                push_event(kEvFocusText, hash, g_state.current_app_id);
                log_line("phone: focused text 0x%08X '%s' (app 0x%08X)", hash, words,
                         g_state.current_app_id);
            }
        }
        // Focus on a home tile means the home grid is showing again.
        if (is_home_tile(hash)) {
            assume_open("a home tile is focused");
            set(g_state.home_focus_app_id, hash);
            leave_app();
        }
    } else if (type == kEventFocusLost) {
        push_event(kEvFocusLost, index, hash);
    } else if (type == kEventSelect) {
        push_event(kEvSelect, index, hash);
        if (hash == kParamLaunch && is_home_tile(g_state.home_focus_app_id)) {
            assume_open("an app is opened");
            enter_app(g_state.home_focus_app_id);
        }
    } else if (type != 0u) {
        push_event(kEvOtherUiEvent, type, index, hash);
    }

}

void report_fault(const char* what) noexcept;

// Takes the state lock outside the fault guard, so a fault cannot leave it held.
void guarded(void (*fn)(void*), void* user, const char* what) noexcept
{
    EnterCriticalSection(&g_cs);
    const bool ok = safe_call(fn, user);
    LeaveCriticalSection(&g_cs);
    if (!ok)
        report_fault(what);
}

void report_fault(const char* what) noexcept
{
    static volatile LONG reported = 0;
    if (InterlockedExchange(&reported, 1) == 0)
        log_line("phone: a hook faulted in %s; that read was skipped", what);
}

// ---------------------------------------------------------------------------
// Detours

void det_register(void* cell, void* rdx)
{
    uint64_t args[2]{};
    const bool got = cell_args(cell, args, 2u);
    g_orig_register(cell, rdx);
    if (!got)
        return;
    RegisterCall call{static_cast<uint32_t>(args[0]), args[1]};
    guarded(on_register, &call, "register");
}

void det_unregister(void* cell, void* rdx)
{
    uint64_t args[1]{};
    const bool got = cell_args(cell, args, 1u);
    g_orig_unregister(cell, rdx);
    if (!got || args[0] == 0u)
        return;
    guarded(on_unregister, &args[0], "unregister");
}

void det_notify(void* cell, void* rdx)
{
    uint64_t args[1]{};
    const bool got = cell_args(cell, args, 1u);
    g_orig_notify(cell, rdx);
    if (!got || args[0] == 0u)
        return;
    guarded(on_field, &args[0], "field notify");
}

void det_peek(void* cell, void* rdx)
{
    // The result slot can overlap the arguments: read them first.
    uint64_t args[2]{};
    uint64_t result = 0u;
    const bool got = cell_args(cell, args, 2u) &&
                     static_cast<uint32_t>(args[0]) == kChannelCellphone && args[1] != 0u &&
                     rd(reinterpret_cast<uint64_t>(cell) + 8u, result) && result != 0u;
    g_orig_peek(cell, rdx);
    if (!got)
        return;
    PeekCall call{args[1], result};
    guarded(on_peek, &call, "event peek");
}

// --- the game's sounds: when its ringtone plays --------------------------------------------

struct SoundOf {
    int32_t id;
    uint32_t cue;
};
SoundOf g_sounds[64]{};  // sound id -> cue, for the sounds made since the start
uint32_t g_sound_next = 0u;
int32_t g_ring_sound = -1; // the ringtone that plays now
int32_t g_preview_sound = -1; // the ringtone tried in Settings that plays now
constexpr uint32_t kAppSettings = 0xA4FEB6F7u; // the phone's Settings
// The sound bank the player's phone script makes its ringtones in (an NPC's phone is another
// script, with another bank). 4 in every game seen; a ringtone tried in Settings confirms it.
uint32_t g_phone_bank = 4u;

// Caller holds the lock.
void preview(uint32_t cue, int32_t id) noexcept
{
    if (g_state.preview_cue == cue && g_preview_sound == id)
        return;
    g_preview_sound = cue ? id : -1;
    set(g_state.preview_cue, cue);
    set(g_state.preview_count, g_state.preview_count + 1u);
    if (cue)
        log_line("settings: the ringtone 0x%08X is tried (sound %d)", cue, id);
    else
        log_line("settings: the ringtone tried stops");
}

uint32_t cue_of(int32_t id) noexcept
{
    for (const SoundOf& s : g_sounds)
        if (s.cue && s.id == id)
            return s.cue;
    return 0u;
}

void ringtone(bool on, int32_t id) noexcept
{
    Lock lock;
    g_ring_sound = on ? id : -1;
    if (g_state.ringtone == (on ? 1u : 0u))
        return;
    set(g_state.ringtone, on ? 1u : 0u);
    push_event(kEvRingtone, on ? 1u : 0u);
    log_line("call: the game's ringtone %s (sound %d)", on ? "starts" : "stops", id);
}

void det_sound_create(void* cell, void* rdx)
{
    uint64_t args[2]{};
    const bool got = cell_args(cell, args, 2u);
    uint64_t result = 0u;
    const bool has_result = rd(reinterpret_cast<uint64_t>(cell) + 8u, result) && result != 0u;
    g_orig_sound_create(cell, rdx);
    if (!got || !has_result)
        return;
    uint64_t made = 0u;
    if (!rd(result, made))
        return;
    const int32_t id = static_cast<int32_t>(made);
    const uint32_t cue = static_cast<uint32_t>(args[1]);
    if (id < 0 || !cue)
        return;
    {
        Lock lock;
        g_sounds[g_sound_next++ % 64u] = {id, cue};
    }
    static uint32_t told[32]{};
    static uint32_t told_count = 0u;
    bool seen = false;
    for (uint32_t i = 0; i < told_count; ++i)
        seen = seen || told[i] == cue;
    if (!seen && told_count < 32u) {
        told[told_count++] = cue;
        log_line("sound: the game made sound %d for cue 0x%08X of bank 0x%08X%s", id, cue,
                 static_cast<uint32_t>(args[0]),
                 cue == kCueRing ? " (phone_default_ring)" : cue == kCueNotification ? " (notification)" : "");
    }
    // One of the game's ringtones: the app gets its sound (the call itself comes from its screen).
    // In the phone's Settings it is only tried: the real phone plays it, with no call.
    if (ringtone_known(cue)) {
        Lock lock;
        const uint32_t bank = static_cast<uint32_t>(args[0]);
        if (g_state.current_app_id == kAppSettings) {
            if (bank != g_phone_bank) {
                log_line("settings: the phone makes its ringtones in bank %u (it was %u)", bank, g_phone_bank);
                g_phone_bank = bank;
            }
            preview(cue, id);
            return;
        }
        // In the phone's bank it is the player's phone: the real phone rings now, with the game.
        // Another phone's ringtone (an NPC's) tells the app nothing.
        if (bank == g_phone_bank) {
            set(g_state.ring_cue, cue);
            set(g_state.ring_cue_count, g_state.ring_cue_count + 1u);
            log_line("call: the player's phone rings with 0x%08X (sound %d, bank %u)", cue, id, bank);
            ringtone(true, id);
        } else {
            log_line("call: the ringtone 0x%08X sounds in bank %u, not the phone's (%u): another phone",
                     cue, bank, g_phone_bank);
        }
    }
}

void det_sound_play(void* cell, void* rdx)
{
    uint64_t args[1]{};
    const bool got = cell_args(cell, args, 1u);
    g_orig_sound_play(cell, rdx);
    if (got && cue_of(static_cast<int32_t>(args[0])) == kCueRing) {
        ringtone(true, static_cast<int32_t>(args[0]));
    }
}

void det_sound_stop(void* cell, void* rdx)
{
    uint64_t args[1]{};
    const bool got = cell_args(cell, args, 1u);
    g_orig_sound_stop(cell, rdx);
    if (!got)
        return;
    if (static_cast<int32_t>(args[0]) == g_ring_sound)
        ringtone(false, g_ring_sound);
    Lock lock;
    if (g_preview_sound >= 0 && static_cast<int32_t>(args[0]) == g_preview_sound)
        preview(0u, -1);
}

void det_sound_cleanup(void* cell, void* rdx)
{
    uint64_t args[1]{};
    const bool got = cell_args(cell, args, 1u);
    g_orig_sound_cleanup(cell, rdx);
    if (!got)
        return;
    const int32_t id = static_cast<int32_t>(args[0]);
    if (id == g_ring_sound)
        ringtone(false, id);
    Lock lock;
    if (g_preview_sound >= 0 && id == g_preview_sound)
        preview(0u, -1);
    for (SoundOf& s : g_sounds)
        if (s.cue && s.id == id)
            s = {};
}

bool hook(uint64_t base, uint32_t rva, void* detour, NativeFn* original, const char* name) noexcept
{
    void* const target = reinterpret_cast<void*>(base + rva);
    const MH_STATUS created = MH_CreateHook(target, detour, reinterpret_cast<void**>(original));
    if (created != MH_OK) {
        log_line("hooks: %s create failed (%s)", name, MH_StatusToString(created));
        return false;
    }
    return true;
}

} // namespace

bool phone_state_start(const GameImage& image) noexcept
{
    if (!g_cs_ready) {
        InitializeCriticalSection(&g_cs);
        g_cs_ready = true;
    }
    g_state = {};
    g_state.magic = kStateMagic;
    g_state.version = kStateVersion;
    g_state.size = sizeof(PhoneState);

    const uint64_t base = image.base;
    struct Check {
        uint32_t rva;
        const char* bytes;
        const char* name;
    } checks[] = {
        {kRvaRegisterObject, kBytesRegister, "_REGISTER_OBJECT"},
        {kRvaUnregisterObject, kBytesUnregister, "_DATABINDING_UNREGISTER_OBJECT"},
        {kRvaNotifyField, kBytesNotifyField, "_EVENTS_UI_NOTIFY_FIELD_CHANGED"},
        {kRvaPeekEvent, kBytesPeek, "UI event peek"},
    };
    // A function that another mod (VISE) hooked starts with a jump: our hook goes on top of
    // its hook, and both work.
    const auto hooked_start = [](uint64_t at) {
        uint8_t b[2]{};
        if (!safe_copy(b, reinterpret_cast<const void*>(at), sizeof b))
            return false;
        return b[0] == 0xE9 || (b[0] == 0xFF && b[1] == 0x25) ||
               ((b[0] == 0x48 || b[0] == 0x49) && (b[1] == 0xB8 || b[1] == 0xBB));
    };
    static bool reported[4]{}, told_hooked[4]{};
    for (std::size_t i = 0; i < 4u; ++i) {
        const auto& check = checks[i];
        if (!bytes_match(base + check.rva, check.bytes) && hooked_start(base + check.rva)) {
            if (!told_hooked[i]) {
                told_hooked[i] = true;
                log_line("hooks: %s at +0x%08X is hooked by another mod (VISE?): Vice-Versa hooks it too",
                         check.name, check.rva);
            }
            continue;
        }
        if (!bytes_match(base + check.rva, check.bytes)) {
            if (reported[i])
                return false;
            reported[i] = true;
            uint8_t seen[8]{};
            safe_copy(seen, reinterpret_cast<const void*>(base + check.rva), sizeof(seen));
            log_line("hooks: %s bytes differ at +0x%08X (%02X %02X %02X %02X %02X ...); "
                     "another mod may hook it, or this is not 1.0.2.1",
                     check.name, check.rva, seen[0], seen[1], seen[2], seen[3], seen[4]);
            return false;
        }
    }

    const MH_STATUS init = MH_Initialize();
    if (init != MH_OK && init != MH_ERROR_ALREADY_INITIALIZED) {
        log_line("hooks: MinHook init failed (%s)", MH_StatusToString(init));
        return false;
    }
    if (!hook(base, kRvaRegisterObject, reinterpret_cast<void*>(&det_register), &g_orig_register,
              "_REGISTER_OBJECT") ||
        !hook(base, kRvaUnregisterObject, reinterpret_cast<void*>(&det_unregister),
              &g_orig_unregister, "_DATABINDING_UNREGISTER_OBJECT") ||
        !hook(base, kRvaNotifyField, reinterpret_cast<void*>(&det_notify), &g_orig_notify,
              "_EVENTS_UI_NOTIFY_FIELD_CHANGED") ||
        !hook(base, kRvaPeekEvent, reinterpret_cast<void*>(&det_peek), &g_orig_peek,
              "UI event peek")) {
        MH_RemoveHook(MH_ALL_HOOKS);
        return false;
    }
    // The sound hooks are a plus: without them a call is seen once its screen is up.
    {
        struct SoundHook {
            uint32_t rva;
            void* detour;
            NativeFn* original;
            const char* name;
        } sounds[] = {
            {kRvaSoundCreate, reinterpret_cast<void*>(&det_sound_create), &g_orig_sound_create, "_AUDIO_SOUNDBANK_SOUND_CREATE"},
            {kRvaSoundPlay, reinterpret_cast<void*>(&det_sound_play), &g_orig_sound_play, "_AUDIO_SOUNDBANK_SOUND_PLAY"},
            {kRvaSoundStop, reinterpret_cast<void*>(&det_sound_stop), &g_orig_sound_stop, "_AUDIO_SOUNDBANK_SOUND_STOP"},
            {kRvaSoundCleanup, reinterpret_cast<void*>(&det_sound_cleanup), &g_orig_sound_cleanup, "_AUDIO_SOUNDBANK_SOUND_CLEANUP"},
        };
        bool all = true;
        for (const SoundHook& h : sounds) {
            uint8_t seen[8]{};
            safe_copy(seen, reinterpret_cast<const void*>(base + h.rva), sizeof(seen));
            if (!hook(base, h.rva, h.detour, h.original, h.name)) {
                all = false;
                continue;
            }
            log_line("hooks: %s at +0x%08X (%02X %02X %02X %02X %02X %02X)", h.name, h.rva, seen[0], seen[1],
                     seen[2], seen[3], seen[4], seen[5]);
        }
        if (!all)
            log_line("hooks: not every sound hook went in: calls are seen once their screen is up");
    }
    const MH_STATUS enabled = MH_EnableHook(MH_ALL_HOOKS);
    if (enabled != MH_OK) {
        log_line("hooks: enable failed (%s)", MH_StatusToString(enabled));
        MH_RemoveHook(MH_ALL_HOOKS);
        return false;
    }
    {
        Lock lock;
        g_state.hooks_ok = 1u;
    }
    log_line("hooks: phone hooks installed");
    return true;
}

void phone_state_set_labels_ready(bool ready) noexcept
{
    if (!g_cs_ready)
        return;
    Lock lock;
    set(g_state.labels_ok, ready ? 1u : 0u);
}

void phone_state_snapshot(PhoneState& out) noexcept
{
    if (!g_cs_ready) {
        out = {};
        return;
    }
    Lock lock;
    // An assumed phone has no home to close it: it is away when its input stops.
    if (g_assumed_open && !g_home && GetTickCount64() - g_last_peek_ms > kAssumedOpenFor) {
        g_assumed_open = false;
        leave_app();
        set(g_state.phone_open, 0u);
        set(g_state.home_focus_app_id, 0u);
        push_event(kEvPhoneClosed, 0u);
        log_line("phone: closed (assumed: no input for %llu ms)",
                 static_cast<unsigned long long>(kAssumedOpenFor));
    }
    out = g_state;
}

} // namespace vrp
