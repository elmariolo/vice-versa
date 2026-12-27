// The state of the game's phone, as the phone hooks read it (phone_state.cpp).
#pragma once
#include <cstdint>

namespace vrp {

inline constexpr uint32_t kStateMagic = 0x53505256u; // "VRPS"
inline constexpr uint32_t kStateVersion = 7u;

inline constexpr uint32_t kMaxApps = 32u;
inline constexpr uint32_t kMaxScreens = 32u;
inline constexpr uint32_t kMaxEvents = 64u;
inline constexpr uint32_t kTextMax = 128u;
inline constexpr uint32_t kMaxNotices = 8u;

enum CallState : uint32_t {
    kCallNone = 0,
    kCallRinging = 1,   // call screen up, _isOnCall == 0 (incoming ring or outgoing "calling")
    kCallConnected = 2, // _isOnCall == 1
};

enum EventKind : uint32_t {
    kEvPhoneOpened = 1,     // a = home object registered
    kEvPhoneClosed = 2,
    kEvScreenOpened = 3,    // a = registration name hash, b = class hash
    kEvScreenClosed = 4,    // a = registration name hash
    kEvFocus = 5,           // a = index, b = app/row hash
    kEvFocusLost = 6,       // a = index, b = hash
    kEvSelect = 7,          // a = index, b = parameter (0xE15DE0A1 launch, 0xDE4D21CB back, row hash...)
    kEvCallRinging = 8,     // a = caller label hash (low 32 bits), b = status label hash
    kEvCallConnected = 9,   // a = caller label hash
    kEvCallEnded = 10,      // a = caller label hash
    kEvNotificationDot = 11,// a = app id, b = 1 shown / 0 hidden
    kEvInputs = 12,         // a = 1 enabled / 0 disabled
    kEvOtherUiEvent = 13,   // a = type, b = index, c = hash
    kEvAppEnabled = 14,     // a = app id, b = 1 enabled / 0 greyed out
    kEvAppOpened = 15,      // a = app id (launched from the home grid)
    kEvAppClosed = 16,      // a = app id (focus is back on the home grid)
    kEvCallCaller = 17,     // a = caller label hash, b/c = caller icon key low/high
    kEvNotification = 18,   // a = notice uid, b = header label hash, c = header type
    kEvNotificationGone = 19, // a = notice uid
    kEvNotificationBody = 20, // a = notice uid, b = body count, c = newest body label hash
    kEvFocusText = 21,      // a = focused hash that is a text label (message, contact...), b = app id
    kEvRingtone = 22,       // a = 1: the game's ringtone starts, 0: it stops
};

struct AppTile {
    uint32_t app_id;        // _cellphoneAppId
    uint32_t label_hash;    // app name label
    uint64_t icon_key;      // _appTiledTextureId
    uint8_t enabled;        // _isAppEnabled (0 = greyed out, "not available")
    uint8_t dot;            // _notificationVisible (red dot)
    uint8_t pulse;          // _triggerPulseAnimation
    uint8_t reserved;
    uint32_t reserved2;
};

struct Screen {
    uint32_t name_hash;     // _REGISTER_OBJECT name (e.g. 0xDD4396C6 UiCallScreen)
    uint32_t class_hash;    // class type hash at class+0x18
};

// One on-screen notification (UiNotificationsDataProvider list entry,
// a CondensedMessage with its body list). SMS/WhatUp and other alerts.
struct Notice {
    uint32_t uid;           // _uId
    uint32_t header_type;   // _headerType
    uint32_t header_hash;   // _headerText, or the label inside _headerLocalisedText
    uint32_t unread;        // _hasUnreadMessages
    uint64_t app_icon;      // _appTiledTextureId
    uint64_t contact_icon;  // _contactTiledTextureId
    uint32_t body_count;
    uint32_t body_hash;     // newest body's label hash (0 if it is literal text)
    char header[64];        // sender / app name
    char body[160];         // newest body text
};

struct Event {
    uint64_t time_ms;       // GetTickCount64()
    uint32_t kind;          // EventKind
    uint32_t a, b, c;
};

struct PhoneState {
    uint32_t magic;
    uint32_t version;
    uint32_t size;          // sizeof(PhoneState)

    uint32_t hooks_ok;      // 1 when the game hooks are installed
    uint32_t labels_ok;     // 1 when label hashes can be turned into words

    // Phone home (UiHomeScreenApp)
    uint32_t phone_open;        // 1 while the home object is registered
    uint32_t inputs_enabled;    // home _enableInputs
    uint32_t show_app_name;     // home _showAppName
    uint32_t focused_index;     // home _focusedIndex (raw)
    uint32_t focused_label_hash;// home _appHomeScreenFocusedAppLabel
    uint32_t focused_app_id;    // last focus event's hash on the cellphone channel
    char focused_label[kTextMax];
    uint32_t app_count;
    uint32_t apps_with_dot;
    AppTile apps[kMaxApps];

    // App open on the phone (0 = home grid). The game keeps app screens
    // registered after they close, so this comes from launch/back events.
    uint32_t current_app_id;        // tile _cellphoneAppId
    uint32_t current_app_label_hash;
    char current_app_label[kTextMax];
    uint32_t home_focus_app_id;     // last focused tile on the home grid
    uint32_t focused_text_hash;     // focused row whose hash is a text label (0 if not)
    char focused_text[kTextMax];    // its words (a WhatUp message, a contact name...)
    uint32_t call_screen_open;      // UiCallScreen registered
    uint32_t screen_count;      // every registered UI object we track, phone or not
    Screen screens[kMaxScreens];

    // Call screen (UiCallScreen)
    uint32_t call_state;        // CallState
    uint32_t caller_hash;       // _callerNameLabel low 32 bits (0 if the slot holds a reference)
    uint64_t caller_raw;        // _callerNameLabel raw 8-byte slot
    uint32_t status_hash;       // _callStatusLabel
    uint64_t caller_icon;       // _callIconTiledTextureId
    uint64_t call_background;   // _backgroundTiledTextureId
    char caller[kTextMax];
    char status[kTextMax];

    // Notifications shown by the game (phone open or put away)
    uint32_t notices_provider;  // 1 when UiNotificationsDataProvider is registered
    uint32_t has_notifications; // provider _hasNotifications
    uint32_t show_caption;      // provider _showCaption
    uint32_t caption_hash;      // provider _captionText
    char caption[kTextMax];
    uint32_t notice_count;
    uint32_t ringtone;          // 1 while the game plays its ringtone (a call rings, also before its screen)
    Notice notices[kMaxNotices];

    // Event ring: events[(event_write - 1) % kMaxEvents] is the newest.
    uint32_t event_write;       // total events written
    uint32_t call_seconds;      // seconds since the call connected (0 when not connected)
    Event events[kMaxEvents];

    // The game made the sound of one of its ringtones (ringtone_sound.cpp knows them).
    uint32_t ring_cue;          // its cue
    uint32_t ring_cue_count;    // how many times, to see a new one

    // A ringtone tried in the phone's Settings: it plays on the real phone, with no call.
    uint32_t preview_cue;       // its cue (0 when none plays)
    uint32_t preview_count;     // how many times one started or stopped, to see a change
};

} // namespace vrp
